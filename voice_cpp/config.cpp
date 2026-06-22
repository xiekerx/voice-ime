// config.cpp - trivial JSON config parser (no dependencies)
#include "config.h"
#include "log.h"
#include <cstdio>
#include <cstring>
#include <cstdlib>

static std::string StripQuotes(const char* s) {
    while (*s == ' ' || *s == '\t') s++;
    if (*s == '"') {
        const char* e = strchr(s + 1, '"');
        if (e) return std::string(s + 1, e - s - 1);
    }
    return std::string(s);
}

static int ParseInt(const char* s) {
    while (*s == ' ' || *s == '\t') s++;
    return atoi(s);
}

static float ParseFloat(const char* s) {
    while (*s == ' ' || *s == '\t') s++;
    return (float)atof(s);
}

bool VoiceConfig::Load(const std::string& path) {
    FILE* f = fopen(path.c_str(), "r");
    if (!f) {
        Log("CONFIG", "Load: cannot open %s", path.c_str());
        return false;
    }

    char line[512];
    while (fgets(line, sizeof(line), f)) {
        // Skip comments and empty lines
        if (line[0] == '/' || line[0] == '#' || line[0] == '\n' || line[0] == '\r')
            continue;

        char* colon = strchr(line, ':');
        if (!colon) continue;

        std::string key(line, colon - line);
        // strip whitespace and quotes from key
        size_t ks = key.find_first_of("\"");
        size_t ke = key.find_last_of("\"");
        if (ks != std::string::npos && ke != std::string::npos && ke > ks)
            key = key.substr(ks + 1, ke - ks - 1);

        if (key == "vad_threshold") vad_threshold = ParseInt(colon + 1);
        else if (key == "silence_ms") silence_ms = ParseInt(colon + 1);
        else if (key == "hotwords_file") hotwords_file = StripQuotes(colon + 1);
        else if (key == "hotwords_score") hotwords_score = ParseFloat(colon + 1);
        else if (key == "speaker_model") speaker_model = StripQuotes(colon + 1);
        else if (key == "speaker_enroll") {
            std::string val = StripQuotes(colon + 1);
            // Case-insensitive compare, avoid strstr matching "true" inside "false"
            speaker_enroll = (val == "true" || val == "1" || ParseInt(colon + 1) != 0);
        }
        else if (key == "speaker_threshold") speaker_threshold = ParseFloat(colon + 1);
        else if (key == "hybrid_url") hybrid_url = StripQuotes(colon + 1);
    }
    fclose(f);

    Log("CONFIG", "vad_threshold=%d silence_ms=%d hotwords=%s score=%.1f speaker=%s enroll=%d threshold=%.2f",
        vad_threshold, silence_ms, hotwords_file.c_str(), hotwords_score,
        speaker_model.c_str(), speaker_enroll, speaker_threshold);
    return true;
}
