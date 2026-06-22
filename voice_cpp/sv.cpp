// sv.cpp - Speaker Verification using sherpa-onnx C API
#include "sv.h"
#include "log.h"
#include <sherpa-onnx/c-api/c-api.h>
#include <cstdio>
#include <cstring>
#include <vector>
#include <cmath>

// Destructor: release sherpa-onnx objects
SpeakerVerifier::~SpeakerVerifier() {
    if (_extractor) {
        SherpaOnnxDestroySpeakerEmbeddingExtractor(_extractor);
        _extractor = nullptr;
    }
    if (_manager) {
        SherpaOnnxDestroySpeakerEmbeddingManager(_manager);
        _manager = nullptr;
    }
}

// Simple float array persistence (since we don't have numpy)
static bool SaveVector(const std::string& path, const float* data, int32_t dim) {
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return false;
    fwrite(&dim, sizeof(dim), 1, f);
    fwrite(data, sizeof(float), dim, f);
    fclose(f);
    return true;
}

static float* LoadVector(const std::string& path, int32_t* outDim) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return nullptr;
    int32_t dim;
    if (fread(&dim, sizeof(dim), 1, f) != 1) { fclose(f); return nullptr; }
    if (dim <= 0 || dim > 10000) {  // sanity check
        Log("SV", "LoadVector: invalid dim=%d, refusing", dim);
        fclose(f);
        return nullptr;
    }
    float* data = (float*)malloc(dim * sizeof(float));
    if (!data) { fclose(f); return nullptr; }
    if (fread(data, sizeof(float), dim, f) != (size_t)dim) {
        free(data); fclose(f); return nullptr;
    }
    fclose(f);
    *outDim = dim;
    return data;
}

bool SpeakerVerifier::Init(const std::string& modelPath, float threshold,
                           const std::string& voiceprintPath) {
    _threshold = threshold;
    _voiceprintPath = voiceprintPath;

    SherpaOnnxSpeakerEmbeddingExtractorConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.model = modelPath.c_str();
    cfg.num_threads = 1;
    cfg.provider = "cpu";
    cfg.debug = 0;

    _extractor = SherpaOnnxCreateSpeakerEmbeddingExtractor(&cfg);
    if (!_extractor) {
        Log("SV", "Init: create extractor FAILED for %s", modelPath.c_str());
        return false;
    }

    int32_t dim = SherpaOnnxSpeakerEmbeddingExtractorDim(_extractor);
    _manager = SherpaOnnxCreateSpeakerEmbeddingManager(dim);
    if (!_manager) {
        Log("SV", "Init: create manager FAILED");
        SherpaOnnxDestroySpeakerEmbeddingExtractor(_extractor);
        _extractor = nullptr;
        return false;
    }

    // Load existing voiceprint if available
    int32_t vpDim = 0;
    float* vp = LoadVector(_voiceprintPath, &vpDim);
    if (vp && vpDim == dim) {
        SherpaOnnxSpeakerEmbeddingManagerAdd(_manager, "me", vp);
        _enrolled = true;
        Log("SV", "Init: loaded voiceprint, %d dim", dim);
        free(vp);
    } else {
        Log("SV", "Init: no voiceprint yet, %d dim (threshold=%.2f)", dim, threshold);
    }

    return true;
}

// Compute embedding for audio chunk
// Caller MUST call SherpaOnnxSpeakerEmbeddingExtractorDestroyEmbedding on the returned pointer.
static const float* ComputeEmbedding(const SherpaOnnxSpeakerEmbeddingExtractor* ex,
                                      const std::vector<int16_t>& audio) {
    // Convert to float32
    std::vector<float> samples(audio.size());
    for (size_t i = 0; i < audio.size(); i++)
        samples[i] = audio[i] / 32768.0f;

    const auto* stream = SherpaOnnxSpeakerEmbeddingExtractorCreateStream(ex);
    if (!stream) return nullptr;

    // Accept waveform using OnlineStream API
    SherpaOnnxOnlineStreamAcceptWaveform(stream, 16000, samples.data(), (int32_t)samples.size());
    SherpaOnnxOnlineStreamInputFinished(stream);

    const float* emb = nullptr;
    if (!SherpaOnnxSpeakerEmbeddingExtractorIsReady(ex, stream)) {
        // Not ready — compute and immediately destroy to avoid leak
        emb = SherpaOnnxSpeakerEmbeddingExtractorComputeEmbedding(ex, stream);
        if (emb) {
            SherpaOnnxSpeakerEmbeddingExtractorDestroyEmbedding(emb);
        }
        SherpaOnnxDestroyOnlineStream(stream);
        return nullptr;
    }

    emb = SherpaOnnxSpeakerEmbeddingExtractorComputeEmbedding(ex, stream);
    SherpaOnnxDestroyOnlineStream(stream);  // stream can be destroyed after ComputeEmbedding
    return emb;
}

bool SpeakerVerifier::Enroll(const std::vector<int16_t>& audio) {
    if (!_extractor || !_manager) return false;
    const float* emb = ComputeEmbedding(_extractor, audio);
    if (!emb) {
        Log("SV", "Enroll: compute embedding FAILED");
        return false;
    }

    int32_t dim = SherpaOnnxSpeakerEmbeddingExtractorDim(_extractor);
    SaveVector(_voiceprintPath, emb, dim);
    SherpaOnnxSpeakerEmbeddingManagerAdd(_manager, "me", emb);
    SherpaOnnxSpeakerEmbeddingExtractorDestroyEmbedding(emb);  // free embedding
    _enrolled = true;
    Log("SV", "Enroll: OK, voiceprint saved");
    return true;
}

bool SpeakerVerifier::Verify(const std::vector<int16_t>& audio) {
    if (!_extractor || !_manager || !_enrolled) {
        return true;  // not enrolled, allow all
    }
    const float* emb = ComputeEmbedding(_extractor, audio);
    if (!emb) {
        Log("SV", "Verify: compute embedding FAILED");
        return true;  // fail open
    }

    int32_t result = SherpaOnnxSpeakerEmbeddingManagerVerify(
        _manager, "me", emb, _threshold);
    SherpaOnnxSpeakerEmbeddingExtractorDestroyEmbedding(emb);  // free embedding
    Log("SV", "Verify: %s (threshold=%.2f)", result ? "MATCH" : "REJECT", _threshold);
    return result != 0;
}
