// audio.h - WASAPI Audio Capture
#pragma once

#include <vector>
#include <cstdint>
#include <memory>

struct AudioCapture {
    bool Start();
    void Stop();
    // Read captured audio, returns empty if no data
    std::vector<int16_t> Read(size_t maxSamples);
private:
    void* _capturer = nullptr; // opaque
    bool _active = false;
};
