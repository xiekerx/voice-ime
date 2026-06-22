// voice_ime.cpp - V2: TSF lifecycle, SendInput text output
// Global singleton worker thread handles audio/VAD/ASR.
// Text is output via SendInput(KEYEVENTF_UNICODE) — no TSF edit sessions.
#include "voice_ime.h"
#include "asr.h"
#include "audio.h"
#include "config.h"
#include "log.h"
#include "sv.h"
#include <thread>
#include <mutex>
#include <memory>
#include <vector>
#include <cstdio>
#include <cstdint>
#include <windows.h>
#include <shlobj.h>
#include <time.h>
#include <sstream>
#include <iomanip>

// ── Global Worker State (one per DLL, shared across all TSF instances) ──

static std::unique_ptr<AudioCapture> g_audio;
static std::unique_ptr<AsrEngine>     g_asr;
static std::unique_ptr<std::thread>   g_workerThread;
std::atomic<bool>              g_workerActive{false};  // extern, used by dllmain
static int g_vadThreshold = 200;
static int g_silenceMs = 1500;
static std::unique_ptr<SpeakerVerifier> g_verifier;
static bool g_speakerEnroll = false;
static std::mutex                     g_startMutex;
static HANDLE                         g_workerMutex = nullptr;  // system-wide singleton

// ── Send Unicode Text via WM_CHAR (bypasses input queue, no VK_PACKET delay) ──

static void SendText(const std::wstring& text) {
    if (text.empty()) return;
    HWND hWnd = GetForegroundWindow();
    if (!hWnd) hWnd = GetFocus();
    if (!hWnd) {
        Log("SEND", "SendText: no target window");
        return;
    }
    DWORD tid = GetWindowThreadProcessId(hWnd, nullptr);
    DWORD myTid = GetCurrentThreadId();
    bool attached = false;
    if (tid != myTid) {
        attached = (AttachThreadInput(myTid, tid, TRUE) != 0);
    }
    HWND hFocus = GetFocus();
    if (!hFocus) hFocus = hWnd;
    int posted = 0;
    for (wchar_t ch : text) {
        if (PostMessageW(hFocus, WM_CHAR, (WPARAM)ch, 0)) posted++;
    }
    if (attached) {
        AttachThreadInput(myTid, tid, FALSE);
    }
    Log("SEND", "SendText: %d/%zu chars to hWnd=0x%X", posted, text.size(), hFocus);
}

// ── Save recording as WAV ──

static std::string g_wavDir; // set once at startup

static void InitWavDir() {
    WCHAR path[MAX_PATH];
    HMODULE hMod = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
        GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        (LPCWSTR)&InitWavDir, &hMod);
    GetModuleFileNameW(hMod, path, MAX_PATH);
    std::wstring ws(path);
    auto pos = ws.rfind(L'\\');
    if (pos != std::wstring::npos) ws = ws.substr(0, pos);

    SYSTEMTIME st;
    GetLocalTime(&st);
    WCHAR sub[MAX_PATH];
    _snwprintf_s(sub, MAX_PATH, _TRUNCATE,
        L"\\voice_logs\\continuous\\%04d-%02d-%02d",
        st.wYear, st.wMonth, st.wDay);
    ws += sub;

    // Create directory
    SHCreateDirectoryExW(nullptr, ws.c_str(), nullptr);

    int len = WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), -1, nullptr, 0, nullptr, nullptr);
    g_wavDir.resize(len - 1);
    WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), -1, &g_wavDir[0], len, nullptr, nullptr);
    Log("WAV", "Dir: %s", g_wavDir.c_str());
}

static std::string SaveWav(const std::vector<int16_t>& audio) {
    if (g_wavDir.empty()) InitWavDir();

    // Filename: HHMMSS.wav
    SYSTEMTIME st;
    GetLocalTime(&st);
    char fname[64];
    snprintf(fname, sizeof(fname), "%s\\%02d%02d%02d.wav",
        g_wavDir.c_str(), st.wHour, st.wMinute, st.wSecond);

    // Check if exists, append NN if so
    std::string path(fname);
    int suffix = 1;
    std::string base = path.substr(0, path.size() - 4);
    while (GetFileAttributesA(path.c_str()) != INVALID_FILE_ATTRIBUTES) {
        path = base + "_" + std::to_string(suffix++) + ".wav";
    }

    // Write WAV
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) { Log("WAV", "Save: cannot create %s", path.c_str()); return ""; }

    uint32_t dataSize = (uint32_t)(audio.size() * sizeof(int16_t));
    uint32_t fileSize = 36 + dataSize;

    // RIFF header
    fwrite("RIFF", 1, 4, f);
    fwrite(&fileSize, 4, 1, f);
    fwrite("WAVE", 1, 4, f);

    // fmt chunk
    fwrite("fmt ", 1, 4, f);
    uint32_t fmtSize = 16;
    uint16_t audioFmt = 1; // PCM
    uint16_t numCh = 1;
    uint32_t sampleRate = 16000;
    uint32_t byteRate = 16000 * 2;
    uint16_t blockAlign = 2;
    uint16_t bitsPerSample = 16;
    fwrite(&fmtSize, 4, 1, f);
    fwrite(&audioFmt, 2, 1, f);
    fwrite(&numCh, 2, 1, f);
    fwrite(&sampleRate, 4, 1, f);
    fwrite(&byteRate, 4, 1, f);
    fwrite(&blockAlign, 2, 1, f);
    fwrite(&bitsPerSample, 2, 1, f);

    // data chunk
    fwrite("data", 1, 4, f);
    fwrite(&dataSize, 4, 1, f);
    fwrite(audio.data(), 1, dataSize, f);
    fclose(f);

    Log("WAV", "Saved: %s (%zu samples)", path.c_str(), audio.size());
    return path;
}

// ── Voice Worker Thread ──

static void VoiceWorker() {
    Log("WORKER", "Voice worker started");
    std::vector<int16_t> buffer;
    int loopCount = 0;
    bool inSession = false;
    ULONGLONG lastVoice = 0;

    while (g_workerActive) {
        // Guard against g_audio being reset by StopWorker on another thread
        AudioCapture* audioPtr = g_audio.get();
        if (!audioPtr) { Sleep(50); continue; }
        auto chunk = audioPtr->Read(16000 * 2);
        if (chunk.empty()) { Sleep(50); continue; }

        float rms = 0;
        for (int16_t s : chunk) rms += (float)s * s;
        rms = sqrtf(rms / chunk.size());

        loopCount++;
        if (loopCount % 20 == 0) {
            ULONGLONG gap = inSession ? (GetTickCount64() - lastVoice) : 0;
            Log("WORKER", "rms=%.1f loops=%d buf=%zu gap=%llums", rms, loopCount, buffer.size(), gap);
        }

        // VAD from config: g_vadThreshold to start, rms>50 resets timer
        if (!inSession) {
            if (rms > g_vadThreshold) {
                inSession = true;
                Log("WORKER", "voice START rms=%.1f", rms);
                lastVoice = GetTickCount64();
                buffer.insert(buffer.end(), chunk.begin(), chunk.end());
            }
        } else {
            buffer.insert(buffer.end(), chunk.begin(), chunk.end());
            if (rms > 50) {
                lastVoice = GetTickCount64();
            } else if (GetTickCount64() - lastVoice > (ULONGLONG)g_silenceMs) {
                float dur = (float)buffer.size() / 16000.0f;
                Log("WORKER", "session END dur=%.2fs samples=%zu", dur, buffer.size());
                if (dur > 0.5f) {
                    // ── Speaker verification FIRST, then ASR ──
                    if (g_verifier) {
                        if (g_speakerEnroll) {
                            g_verifier->Enroll(buffer);
                            g_speakerEnroll = false;
                            Log("WORKER", "Speaker enrolled!");
                        } else if (!g_verifier->Verify(buffer)) {
                            Log("WORKER", "Speaker rejected, discarding");
                            buffer.clear();
                            inSession = false;
                            continue;
                        }
                    }
                    Log("WORKER", "calling ASR...");
                    std::wstring text;
                    if (g_asr) {
                        text = g_asr->Recognize(buffer);
                    } else {
                        Log("WORKER", "ASR not initialized, skipping");
                    }
                    Log("WORKER", "ASR result: %zu chars", text.size());
                    if (!text.empty()) {
                        SendText(text);
                    }
                    auto wavPath = SaveWav(buffer);
                    if (!wavPath.empty() && !text.empty()) {
                        std::string logPath = g_wavDir + ".md";
                        static std::mutex logMutex;
                        std::lock_guard<std::mutex> lock(logMutex);

                        // Write UTF-8 BOM on first append
                        bool needBom = (GetFileAttributesA(logPath.c_str()) == INVALID_FILE_ATTRIBUTES);
                        FILE* t = fopen(logPath.c_str(), "a");
                        if (t) {
                            if (needBom) {
                                unsigned char bom[] = {0xEF, 0xBB, 0xBF};
                                fwrite(bom, 1, 3, t);
                            }
                            SYSTEMTIME st2;
                            GetLocalTime(&st2);
                            char ts[32];
                            snprintf(ts, sizeof(ts), "[%02d:%02d:%02d]", st2.wHour, st2.wMinute, st2.wSecond);
                            // Get active window title (Unicode → UTF-8)
                            WCHAR wndTitle[256] = L"";
                            HWND hF = GetForegroundWindow();
                            if (hF) GetWindowTextW(hF, wndTitle, 256);
                            int wlen = WideCharToMultiByte(CP_UTF8, 0, wndTitle, -1,
                                nullptr, 0, nullptr, nullptr);
                            std::string u8wnd(wlen - 1, '\0');
                            WideCharToMultiByte(CP_UTF8, 0, wndTitle, -1,
                                &u8wnd[0], wlen, nullptr, nullptr);
                            // ASR text (Unicode → UTF-8)
                            int len = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1,
                                nullptr, 0, nullptr, nullptr);
                            std::string u8text(len - 1, '\0');
                            WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1,
                                &u8text[0], len, nullptr, nullptr);
                            fprintf(t, "%s %s | %s | %s\n", ts, wavPath.c_str(), u8text.c_str(), u8wnd.c_str());
                            fclose(t);
                        }
                    }
                }
                buffer.clear();
                inSession = false;
            }
        }
    }
    Log("WORKER", "Voice worker exiting");
}

// ── Start / Stop Global Worker ──

static void StartWorker() {
    std::lock_guard<std::mutex> lock(g_startMutex);
    // Prevent duplicate workers within same DLL instance
    if (g_workerActive.exchange(true)) {
        Log("WORKER", "StartWorker: already running");
        return;
    }
    // System-wide mutex: only one process captures audio at a time
    // Local\ doesn't require admin; survives process crash via WAIT_ABANDONED
    g_workerMutex = CreateMutexW(nullptr, FALSE, L"Local\\VoiceIME_Worker_Mutex");
    if (!g_workerMutex) {
        Log("WORKER", "StartWorker: CreateMutex FAILED (err=%d)", GetLastError());
        g_workerActive = false;
        return;
    }
    DWORD waitResult = WaitForSingleObject(g_workerMutex, 0);
    if (waitResult != WAIT_OBJECT_0 && waitResult != WAIT_ABANDONED) {
        Log("WORKER", "StartWorker: another process active, skip");
        CloseHandle(g_workerMutex);
        g_workerMutex = nullptr;
        g_workerActive = false;
        return;
    }
    if (waitResult == WAIT_ABANDONED) {
        Log("WORKER", "StartWorker: previous mutex abandoned, taking over");
    }
    // Load config from DLL directory
    VoiceConfig cfg;
    WCHAR path[MAX_PATH];
    HMODULE hMod = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
        GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        (LPCWSTR)&StartWorker, &hMod);
    GetModuleFileNameW(hMod, path, MAX_PATH);
    std::wstring ws(path);
    auto pos = ws.rfind(L'\\');
    std::string cfgPath;
    if (pos != std::wstring::npos) {
        ws = ws.substr(0, pos + 1);
        int len = WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), -1, nullptr, 0, nullptr, nullptr);
        cfgPath.resize(len - 1);
        WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), -1, &cfgPath[0], len, nullptr, nullptr);
    }
    cfgPath += "voice_config.json";
    cfg.Load(cfgPath);
    g_vadThreshold = cfg.vad_threshold;
    g_silenceMs = cfg.silence_ms;
    g_speakerEnroll = cfg.speaker_enroll;
    Log("WORKER", "StartWorker: threshold=%d silence=%dms enroll=%d", 
        g_vadThreshold, g_silenceMs, g_speakerEnroll);

    // Init speaker verifier if model is configured
    if (!cfg.speaker_model.empty()) {
        // Resolve model path relative to DLL directory
        size_t slashPos = cfgPath.rfind('\\');
        std::string baseDir = (slashPos != std::string::npos) ? cfgPath.substr(0, slashPos + 1) : "";
        std::string spkPath = baseDir + cfg.speaker_model;
        std::string vpPath = (slashPos != std::string::npos) ? cfgPath.substr(0, slashPos) + "\\voiceprint.dat" : "voiceprint.dat";
        g_verifier = std::make_unique<SpeakerVerifier>();
        if (!g_verifier->Init(spkPath, cfg.speaker_threshold, vpPath)) {
            Log("WORKER", "StartWorker: speaker verifier init FAILED, disabling");
            g_verifier.reset();
        }
    }
    if (!g_asr) g_asr = std::make_unique<AsrEngine>();
    g_asr->Init();
    if (!g_audio) g_audio = std::make_unique<AudioCapture>();
    if (!g_audio->Start()) {
        Log("WORKER", "StartWorker: audio start FAILED");
        g_audio.reset();
        g_workerActive = false;
        return;
    }
    g_workerThread = std::make_unique<std::thread>(VoiceWorker);
    Log("WORKER", "StartWorker: running");
}

static void StopWorker() {
    std::lock_guard<std::mutex> lock(g_startMutex);
    Log("WORKER", "StopWorker: stopping...");
    g_workerActive = false;
    if (g_workerThread && g_workerThread->joinable()) {
        g_workerThread->join();
        g_workerThread.reset();
    }
    if (g_audio) {
        g_audio->Stop();
        g_audio.reset();  // release so next StartWorker creates fresh
    }
    if (g_asr) {
        g_asr.reset();
    }
    if (g_verifier) {
        g_verifier.reset();
    }
    if (g_workerMutex) {
        ReleaseMutex(g_workerMutex);
        CloseHandle(g_workerMutex);
        g_workerMutex = nullptr;
    }
    Log("WORKER", "StopWorker: stopped");
}

// ── Global lock count (used by dllmain) ──
extern LONG g_cRefDll;

// ── CVoiceIME Implementation ──

CVoiceIME::CVoiceIME()  { InterlockedIncrement(&g_cRefDll); Log("IME", "ctor"); }
CVoiceIME::~CVoiceIME() { Log("IME", "dtor"); StopWorker(); InterlockedDecrement(&g_cRefDll); }

STDMETHODIMP CVoiceIME::QueryInterface(REFIID riid, void** ppv) {
    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfTextInputProcessor) ||
        IsEqualIID(riid, IID_ITfTextInputProcessorEx)) {
        *ppv = static_cast<ITfTextInputProcessorEx*>(this);
    } else if (IsEqualIID(riid, IID_ITfThreadMgrEventSink)) {
        *ppv = static_cast<ITfThreadMgrEventSink*>(this);
    } else { *ppv = nullptr; return E_NOINTERFACE; }
    AddRef();
    return S_OK;
}

STDMETHODIMP_(ULONG) CVoiceIME::AddRef()  { return InterlockedIncrement(&m_ref); }
STDMETHODIMP_(ULONG) CVoiceIME::Release() {
    LONG r = InterlockedDecrement(&m_ref);
    if (r == 0) delete this;
    return r;
}

STDMETHODIMP CVoiceIME::Activate(ITfThreadMgr* pThreadMgr, TfClientId tfClientId) {
    return ActivateEx(pThreadMgr, tfClientId, 0);
}

STDMETHODIMP CVoiceIME::ActivateEx(ITfThreadMgr* pThreadMgr, TfClientId tfClientId, DWORD) {
    Log("IME", "ActivateEx: cid=0x%X", tfClientId);
    m_pThreadMgr = pThreadMgr;
    m_pThreadMgr->AddRef();
    m_tfClientId = tfClientId;

    // Register event sink for OnSetFocus
    ITfSource* pSource = nullptr;
    if (SUCCEEDED(m_pThreadMgr->QueryInterface(IID_ITfSource, (void**)&pSource))) {
        pSource->AdviseSink(IID_ITfThreadMgrEventSink,
            static_cast<ITfThreadMgrEventSink*>(this), &m_dwCookie);
        pSource->Release();
    }

    StartWorker();
    Log("IME", "ActivateEx DONE");
    return S_OK;
}

STDMETHODIMP CVoiceIME::Deactivate() {
    Log("IME", "Deactivate");
    if (m_pThreadMgr) {
        ITfSource* pSource = nullptr;
        if (SUCCEEDED(m_pThreadMgr->QueryInterface(IID_ITfSource, (void**)&pSource))) {
            pSource->UnadviseSink(m_dwCookie);
            pSource->Release();
        }
        m_pThreadMgr->Release();
        m_pThreadMgr = nullptr;
    }
    StopWorker();
    return S_OK;
}

// ── ThreadMgrEventSink ──

STDMETHODIMP CVoiceIME::OnInitDocumentMgr(ITfDocumentMgr*)   { return S_OK; }
STDMETHODIMP CVoiceIME::OnUninitDocumentMgr(ITfDocumentMgr*) { return S_OK; }

STDMETHODIMP CVoiceIME::OnSetFocus(ITfDocumentMgr* pDocMgr, ITfDocumentMgr* pPrev) {
    Log("IME", "OnSetFocus: doc=%p prev=%p active=%d", pDocMgr, pPrev, g_workerActive.load());
    return S_OK;
}

STDMETHODIMP CVoiceIME::OnPushContext(ITfContext*)  { return S_OK; }
STDMETHODIMP CVoiceIME::OnPopContext(ITfContext*)   { return S_OK; }
