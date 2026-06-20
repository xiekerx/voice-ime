// asr.cpp - Pure HTTP ASR client (no local model)
#include "asr.h"
#include "config.h"
#include "log.h"
#include "hybrid_asr.h"
#include <vector>
#include <cstring>
#include <cstdio>

#ifdef _WIN32
#include <windows.h>
static std::string GetDllPath() {
    HMODULE hModule = nullptr;
    GetModuleHandleExW(
        GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
        GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        (LPCWSTR)&GetDllPath, &hModule);
    WCHAR path[MAX_PATH];
    GetModuleFileNameW(hModule, path, MAX_PATH);
    std::wstring ws(path);
    auto pos = ws.rfind(L'\\');
    if (pos != std::wstring::npos) ws = ws.substr(0, pos);
    ws += L"\\";
    int len = WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string result(len - 1, '\0');
    WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), -1, &result[0], len, nullptr, nullptr);
    return result;
}
#else
static std::string GetDllPath() { return "./"; }
#endif

bool AsrEngine::Init() {
    VoiceConfig cfg;
    std::string configPath = GetDllPath() + "voice_config.json";
    cfg.Load(configPath);
    _hybrid_url = cfg.hybrid_url;

    _hotwords_text.clear();
    if (!cfg.hotwords_file.empty()) {
        std::string hwPath = GetDllPath() + cfg.hotwords_file;
        FILE* hf = fopen(hwPath.c_str(), "r");
        if (hf) {
            char line[256];
            while (fgets(line, sizeof(line), hf)) {
                char* nl = strchr(line, '\n'); if (nl) *nl = 0;
                if (line[0] && line[0] != '#') {
                    if (!_hotwords_text.empty()) _hotwords_text += " ";
                    _hotwords_text += line;
                }
            }
            fclose(hf);
        }
    }

    if (_hybrid_url.empty()) {
        Log("ASR", "No backend configured (hybrid_url empty). IME will not produce text.");
    } else {
        Log("ASR", "Backend: %s", _hybrid_url.c_str());
    }
    return true;
}

std::wstring AsrEngine::Recognize(const std::vector<int16_t>& audio) {
    if (audio.empty()) return L"";

    if (_hybrid_url.empty()) {
        return L"";  // No backend, no output
    }

    auto text = HybridAsr::Recognize(_hybrid_url, audio, 16000, _hotwords_text);
    if (!text.empty()) return text;

    Log("ASR", "Backend failed, showing error message");
    return L"[Backend Offline]";
}
