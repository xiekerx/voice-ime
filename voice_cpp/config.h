// config.h - minimal JSON config reader
#pragma once
#include <string>
#include <cstdint>

struct VoiceConfig {
    int vad_threshold = 200;
    int silence_ms = 1500;
    std::string hotwords_file;
    float hotwords_score = 3.0f;
    std::string speaker_model;
    bool speaker_enroll = false;
    float speaker_threshold = 0.5f;
    std::string hybrid_url;    // e.g. "http://127.0.0.1:8765" (empty = local only)

    bool Load(const std::string& path);
};
