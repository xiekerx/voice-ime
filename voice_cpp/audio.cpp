// audio.cpp - WASAPI Capture (native format, manual conversion)
#include "audio.h"
#include "log.h"
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <mutex>
#include <atomic>
#include <algorithm>
#include <thread>
#include <vector>

#pragma comment(lib, "ole32.lib")

// Global: only one WASAPI capture at a time (shared mode restriction)
static std::atomic<bool> g_audioActive{false};

static const CLSID CLSID_MMDeviceEnumerator = __uuidof(MMDeviceEnumerator);
static const IID IID_IMMDeviceEnumerator = __uuidof(IMMDeviceEnumerator);
static const IID IID_IAudioClient = __uuidof(IAudioClient);
static const IID IID_IAudioCaptureClient = __uuidof(IAudioCaptureClient);

// KSDATAFORMAT_SUBTYPE_IEEE_FLOAT: {00000003-0000-0010-8000-00aa00389b71}
static const GUID SUBTYPE_IEEE_FLOAT =
    {0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};

struct WasapiCapturer {
    IMMDeviceEnumerator* enumerator = nullptr;
    IMMDevice* device = nullptr;
    IAudioClient* client = nullptr;
    IAudioCaptureClient* capture = nullptr;
    std::atomic<bool> active{false};
    std::mutex bufferMutex;
    std::vector<int16_t> buffer;   // always 16kHz int16
    DWORD comThreadId = 0;         // thread that called CoInitializeEx

    // Native format info for conversion
    int nativeRate = 48000;
    int targetRate = 16000;
    bool isFloat = false;
    int bytesPerFrame = 4;  // default 32-bit float
    int nChannels = 1;      // channel count for correct downsampling

    std::unique_ptr<std::thread> readThread;

    ~WasapiCapturer() {
        if (capture) capture->Release();
        if (client)  client->Release();
        if (device)  device->Release();
        if (enumerator) enumerator->Release();
    }
};

// Convert native samples to 16kHz int16 and append to buffer
static void ConvertAndAppend(WasapiCapturer* cap, BYTE* data, UINT32 frames) {
    std::vector<int16_t> converted;
    int ratio = cap->nativeRate / cap->targetRate;  // e.g. 3 for 48k→16k
    if (ratio < 1) ratio = 1;
    int nCh = cap->nChannels;

    if (cap->isFloat) {
        float* fdata = (float*)data;
        for (UINT32 i = 0; i < frames; i += ratio) {
            // Take first channel of each frame, step by nChannels
            float sample = fdata[i * nCh];
            if (sample > 1.0f) sample = 1.0f;
            if (sample < -1.0f) sample = -1.0f;
            converted.push_back((int16_t)(sample * 32767.0f));
        }
    } else {
        int16_t* sdata = (int16_t*)data;
        for (UINT32 i = 0; i < frames; i += ratio) {
            // Take first channel of each frame, step by nChannels
            converted.push_back(sdata[i * nCh]);
        }
    }

    std::lock_guard<std::mutex> lock(cap->bufferMutex);
    // Cap buffer to prevent unbounded growth (max ~60s of audio)
    const size_t MAX_BUFFER = 16000 * 60;
    if (cap->buffer.size() + converted.size() > MAX_BUFFER) {
        size_t excess = cap->buffer.size() + converted.size() - MAX_BUFFER;
        if (excess <= cap->buffer.size()) {
            cap->buffer.erase(cap->buffer.begin(), cap->buffer.begin() + excess);
        } else {
            cap->buffer.clear();
        }
    }
    cap->buffer.insert(cap->buffer.end(), converted.begin(), converted.end());
}

bool AudioCapture::Start() {
    Log("AUDIO", "Start");
    if (_active) { Log("AUDIO", "Start: already active"); return true; }
    if (g_audioActive.exchange(true)) {
        Log("AUDIO", "Start: another instance already capturing, skip");
        return false;
    }
    auto* cap = new WasapiCapturer();
    _capturer = cap;

    // Helper to cleanup on failure
    auto cleanupOnFail = [&]() {
        if (cap->capture) { cap->capture->Release(); cap->capture = nullptr; }
        if (cap->client)  { cap->client->Release();  cap->client = nullptr; }
        if (cap->device)  { cap->device->Release();  cap->device = nullptr; }
        if (cap->enumerator) { cap->enumerator->Release(); cap->enumerator = nullptr; }
        delete cap;
        _capturer = nullptr;
        g_audioActive = false;
        CoUninitialize();
    };

    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    cap->comThreadId = GetCurrentThreadId();

    HRESULT hr = CoCreateInstance(CLSID_MMDeviceEnumerator, nullptr,
        CLSCTX_ALL, IID_IMMDeviceEnumerator, (void**)&cap->enumerator);
    if (FAILED(hr)) { Log("AUDIO", "CoCreateInstance(MMDeviceEnumerator) FAILED hr=0x%08X", hr); cleanupOnFail(); return false; }
    Log("AUDIO", "Step 1/6: MMDeviceEnumerator OK");

    hr = cap->enumerator->GetDefaultAudioEndpoint(eCapture, eConsole, &cap->device);
    if (FAILED(hr)) { Log("AUDIO", "GetDefaultAudioEndpoint FAILED hr=0x%08X", hr); cleanupOnFail(); return false; }
    Log("AUDIO", "Step 2/6: Default audio endpoint OK");

    hr = cap->device->Activate(IID_IAudioClient, CLSCTX_ALL,
        nullptr, (void**)&cap->client);
    if (FAILED(hr)) { Log("AUDIO", "Activate(IAudioClient) FAILED hr=0x%08X", hr); cleanupOnFail(); return false; }
    Log("AUDIO", "Step 3/6: IAudioClient activated");

    WAVEFORMATEX* pwfx = nullptr;
    hr = cap->client->GetMixFormat(&pwfx);
    if (FAILED(hr)) { Log("AUDIO", "GetMixFormat FAILED hr=0x%08X", hr); cleanupOnFail(); return false; }
    Log("AUDIO", "Mix format v2: %dHz %dch %dbit tag=0x%04X cbSize=%d",
        pwfx->nSamplesPerSec, pwfx->nChannels, pwfx->wBitsPerSample,
        pwfx->wFormatTag, pwfx->cbSize);

    // Detect native format
    cap->nativeRate = pwfx->nSamplesPerSec;
    cap->targetRate = 16000;
    cap->isFloat = false;
    cap->bytesPerFrame = pwfx->nBlockAlign;
    cap->nChannels = pwfx->nChannels;

    if (pwfx->wFormatTag == WAVE_FORMAT_EXTENSIBLE && pwfx->cbSize >= 22) {
        WAVEFORMATEXTENSIBLE* wfext = (WAVEFORMATEXTENSIBLE*)pwfx;
        if (IsEqualGUID(wfext->SubFormat, SUBTYPE_IEEE_FLOAT)) {
            cap->isFloat = true;
            Log("AUDIO", "Mix format SubType: IEEE_FLOAT (32-bit float)");
        } else if (IsEqualGUID(wfext->SubFormat, KSDATAFORMAT_SUBTYPE_PCM)) {
            Log("AUDIO", "Mix format SubType: PCM");
        } else {
            Log("AUDIO", "Mix format SubType: unknown GUID");
        }
    }

    // Initialize with NATIVE format (no AUTOCONVERTPCM)
    // This avoids the silent WASAPI conversion failure on WAVE_FORMAT_EXTENSIBLE devices
    DWORD streamFlags = 0;
    REFERENCE_TIME bufDuration = 500000;
    hr = cap->client->Initialize(AUDCLNT_SHAREMODE_SHARED, streamFlags,
        bufDuration, 0, pwfx, nullptr);

    if (FAILED(hr)) {
        Log("AUDIO", "Initialize FAILED hr=0x%08X (native, no flags)", hr);
        // Fallback: try with AUTOCONVERTPCM
        streamFlags = AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
        WAVEFORMATEX wfxReq = {};
        wfxReq.wFormatTag = WAVE_FORMAT_PCM;
        wfxReq.nChannels = 1;
        wfxReq.nSamplesPerSec = 16000;
        wfxReq.wBitsPerSample = 16;
        wfxReq.nBlockAlign = 2;
        wfxReq.nAvgBytesPerSec = 32000;
        wfxReq.cbSize = 0;
        hr = cap->client->Initialize(AUDCLNT_SHAREMODE_SHARED, streamFlags,
            bufDuration, 0, &wfxReq, nullptr);
        if (FAILED(hr)) {
            Log("AUDIO", "Initialize FAILED hr=0x%08X (fallback with AUTOCONVERTPCM)", hr);
            CoTaskMemFree(pwfx);
            cleanupOnFail();
            return false;
        }
        Log("AUDIO", "Step 4/6: AudioClient initialized (16kHz, AUTOCONVERTPCM fallback)");
    } else {
        Log("AUDIO", "Step 4/6: AudioClient initialized (native format, manual conversion)");
    }

    UINT32 bufSize;
    hr = cap->client->GetBufferSize(&bufSize);
    Log("AUDIO", "Buffer size: %u frames", bufSize);

    CoTaskMemFree(pwfx);

    hr = cap->client->GetService(IID_IAudioCaptureClient,
        (void**)&cap->capture);
    if (FAILED(hr)) { Log("AUDIO", "GetService(CaptureClient) FAILED hr=0x%08X", hr); cleanupOnFail(); return false; }
    Log("AUDIO", "Step 5/6: CaptureClient obtained");

    hr = cap->client->Start();
    if (FAILED(hr)) { Log("AUDIO", "Start FAILED hr=0x%08X", hr); cleanupOnFail(); return false; }
    Log("AUDIO", "Step 6/6: AudioClient started");
    cap->active = true;
    _active = true;

    // Read thread
    cap->readThread = std::make_unique<std::thread>([cap]() {
        Log("AUDIO", "Capture thread started (native=%dHz float=%d)", cap->nativeRate, cap->isFloat);
        int readCount = 0;
        while (cap->active) {
            Sleep(50);
            UINT32 pktSize = 0;
            HRESULT hr = cap->capture->GetNextPacketSize(&pktSize);
            if (FAILED(hr) && readCount < 10) {
                Log("AUDIO", "CAP: GetNextPacketSize FAILED hr=0x%08X loop=%d", hr, readCount);
            }
            while (SUCCEEDED(hr) && pktSize > 0) {
                BYTE* data;
                UINT32 frames = 0;
                DWORD flags = 0;
                hr = cap->capture->GetBuffer(&data, &frames, &flags, nullptr, nullptr);
                if (SUCCEEDED(hr) && frames > 0) {
                    ConvertAndAppend(cap, data, frames);
                }
                cap->capture->ReleaseBuffer(frames);
                hr = cap->capture->GetNextPacketSize(&pktSize);
            }
            readCount++;
            if (readCount % 20 == 0) {
                std::lock_guard<std::mutex> lock(cap->bufferMutex);
                Log("AUDIO", "Capture: %d loops, buffer=%zu frames", readCount, cap->buffer.size());
            }
        }
        cap->client->Stop();
        Log("AUDIO", "Capture thread exiting");
    });
    Log("AUDIO", "Start DONE");
    return true;
}

void AudioCapture::Stop() {
    Log("AUDIO", "Stop");
    if (!_capturer) { Log("AUDIO", "Stop: no capturer, skip"); return; }
    auto* cap = static_cast<WasapiCapturer*>(_capturer);
    cap->active = false;
    _active = false;

    if (cap->readThread && cap->readThread->joinable()) {
        Log("AUDIO", "Stop: joining read thread...");
        cap->readThread->join();
        Log("AUDIO", "Stop: read thread joined");
    }
    cap->readThread.reset();

    // Release COM interfaces (safe from any thread)
    if (cap->capture) { cap->capture->Release(); cap->capture = nullptr; }
    if (cap->client)  { cap->client->Release();  cap->client = nullptr; }
    if (cap->device)  { cap->device->Release();  cap->device = nullptr; }
    if (cap->enumerator) { cap->enumerator->Release(); cap->enumerator = nullptr; }
    DWORD comTid = cap->comThreadId;
    delete cap;
    _capturer = nullptr;
    g_audioActive = false;

    // CoUninitialize must be called from the same thread that called CoInitializeEx.
    // If we're on a different thread, skip it — the COM apartment will be cleaned
    // up when that thread exits. This is safer than calling cross-thread.
    if (GetCurrentThreadId() == comTid) {
        CoUninitialize();
    } else {
        Log("AUDIO", "Stop: skipping CoUninitialize (cross-thread, comTid=%lu curTid=%lu)", comTid, GetCurrentThreadId());
    }
    Log("AUDIO", "Stop DONE");
}

std::vector<int16_t> AudioCapture::Read(size_t maxSamples) {
    if (!_capturer) return {};
    auto* cap = static_cast<WasapiCapturer*>(_capturer);
    std::lock_guard<std::mutex> lock(cap->bufferMutex);
    size_t n = (std::min)(maxSamples, cap->buffer.size());
    std::vector<int16_t> result(cap->buffer.begin(), cap->buffer.begin() + n);
    cap->buffer.erase(cap->buffer.begin(), cap->buffer.begin() + n);
    return result;
}
