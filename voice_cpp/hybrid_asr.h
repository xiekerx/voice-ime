// hybrid_asr.h - HTTP ASR client for Python inference backend
#pragma once
#include <string>
#include <vector>
#include <cstdint>

class HybridAsr {
public:
    // Returns recognized text, or empty on failure (caller falls back to local)
    static std::wstring Recognize(
        const std::string& url,                // "http://127.0.0.1:8765/v1/recognize"
        const std::vector<int16_t>& audio,     // 16kHz 16bit mono PCM
        int sample_rate = 16000,
        const std::string& hotwords = ""
    );

private:
    static std::string BuildMultipartBody(
        const std::vector<int16_t>& audio,
        int sample_rate,
        const std::string& hotwords,
        std::string& boundary
    );
};
