// asr.h - HTTP ASR client (no local model)
#pragma once
#include <string>
#include <vector>
#include <cstdint>

struct AsrEngine {
    std::string _hybrid_url;
    std::string _hotwords_text;

    bool Init();
    std::wstring Recognize(const std::vector<int16_t>& audio);
};
