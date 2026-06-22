// sv.h - Speaker Verification via sherpa-onnx
#pragma once
#include <string>
#include <vector>
#include <cstdint>

// Forward declare opaque sherpa types
struct SherpaOnnxSpeakerEmbeddingExtractor;
struct SherpaOnnxSpeakerEmbeddingManager;

struct SpeakerVerifier {
    const SherpaOnnxSpeakerEmbeddingExtractor* _extractor = nullptr;
    const SherpaOnnxSpeakerEmbeddingManager*   _manager = nullptr;
    std::string _voiceprintPath;  // file to persist enrolled embedding
    float _threshold = 0.5f;
    bool _enrolled = false;

    ~SpeakerVerifier();
    bool Init(const std::string& modelPath, float threshold,
              const std::string& voiceprintPath);
    bool IsEnrolled() const { return _enrolled; }

    // Enroll: compute embedding from audio, persist to file
    bool Enroll(const std::vector<int16_t>& audio);

    // Verify: compute embedding, compare with enrolled
    // Returns true if speaker matches
    bool Verify(const std::vector<int16_t>& audio);
};
