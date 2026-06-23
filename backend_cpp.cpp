// backend_cpp.cpp - Standalone CPU ASR server (sherpa-onnx + punctuation)

#include <winsock2.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <thread>
#include <mutex>

#include "sherpa-onnx/c-api/c-api.h"

#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "ws2_32.lib")

// ============ Config ============
static std::string g_model_dir;
static std::string g_punct_dir;
static int g_port = 8765;
static std::string g_host = "127.0.0.1";

static const SherpaOnnxOfflineRecognizer* g_recognizer = nullptr;
static const SherpaOnnxOfflinePunctuation* g_punct = nullptr;
static std::mutex g_mutex;

// ============ WAV I/O ============
struct WavHeader {
    char riff[4]; uint32_t size; char wave[4];
    char fmt[4]; uint32_t fmt_size; uint16_t audio_fmt; uint16_t channels;
    uint32_t sample_rate; uint32_t byte_rate; uint16_t block_align; uint16_t bits;
    char data[4]; uint32_t data_size;
};

static std::vector<int16_t> ReadWav(const std::string& path, int* sr) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return {};
    WavHeader hdr;
    fread(&hdr, sizeof(hdr), 1, f);
    if (sr) *sr = hdr.sample_rate;
    int nsamples = hdr.data_size / sizeof(int16_t);
    std::vector<int16_t> samples(nsamples);
    fread(samples.data(), sizeof(int16_t), nsamples, f);
    fclose(f);
    return samples;
}

static void WriteWav(const std::string& path, const int16_t* data, int n, int sr = 16000) {
    FILE* f = fopen(path.c_str(), "wb");
    WavHeader hdr = {};
    memcpy(hdr.riff, "RIFF", 4);
    memcpy(hdr.wave, "WAVE", 4);
    memcpy(hdr.fmt, "fmt ", 4);
    hdr.fmt_size = 16; hdr.audio_fmt = 1; hdr.channels = 1;
    hdr.sample_rate = sr; hdr.bits = 16;
    hdr.block_align = 2; hdr.byte_rate = sr * 2;
    memcpy(hdr.data, "data", 4);
    hdr.data_size = n * 2;
    hdr.size = 36 + hdr.data_size;
    fwrite(&hdr, sizeof(hdr), 1, f);
    fwrite(data, sizeof(int16_t), n, f);
    fclose(f);
}

// ============ Async HTTP Server ============
struct HttpClient {
    SOCKET sock;
    char recv_buf[65536];
    int recv_len;
};

static void SendJson(SOCKET s, int code, const char* json) {
    char resp[16384];
    snprintf(resp, sizeof(resp),
        "HTTP/1.1 %d OK\r\nContent-Type: application/json\r\nContent-Length: %d\r\nConnection: close\r\n\r\n%s",
        code, (int)strlen(json), json);
    send(s, resp, (int)strlen(resp), 0);
}

static void HandleClient(SOCKET s) {
    char buf[262144];  // 256K — enough for ~8s of 16kHz PCM
    int n = recv(s, buf, sizeof(buf) - 1, 0);
    if (n <= 0) { closesocket(s); return; }
    buf[n] = 0;

    // Parse first line
    char method[16] = {}, path[256] = {};
    sscanf(buf, "%s %s", method, path);

    if (strcmp(method, "GET") == 0 && strcmp(path, "/health") == 0) {
        SendJson(s, 200, "{\"status\":\"ok\",\"model\":\"Paraformer-Large-CPU\"}");
        closesocket(s); return;
    }

    if (strcmp(method, "POST") != 0 || strcmp(path, "/v1/recognize") != 0) {
        SendJson(s, 404, "{}"); closesocket(s); return;
    }

    // Parse multipart boundary
    char* ct = strstr(buf, "Content-Type: ");
    if (!ct) { SendJson(s, 400, "{\"error\":\"no content-type\"}"); closesocket(s); return; }
    ct += 14;
    // Find end of Content-Type line WITHOUT modifying the buffer
    // (modifying it breaks \r\n\r\n search below)
    char* line_end = strstr(ct, "\r\n");
    if (!line_end) line_end = strchr(ct, '\n');
    char ct_buf[512];
    int ct_len = line_end ? (int)(line_end - ct) : (int)strlen(ct);
    if (ct_len >= (int)sizeof(ct_buf)) ct_len = sizeof(ct_buf) - 1;
    memcpy(ct_buf, ct, ct_len);
    ct_buf[ct_len] = 0;
    char* bd = strstr(ct_buf, "boundary=");
    if (!bd) { SendJson(s, 400, "{\"error\":\"no boundary\"}"); closesocket(s); return; }
    bd += 9;
    if (*bd == '"') { bd++; char* q = strchr(bd, '"'); if (q) *q = 0; }

    // Find body start
    char* body = strstr(buf, "\r\n\r\n");
    if (!body) { SendJson(s, 400, "{\"error\":\"no body\"}"); closesocket(s); return; }
    body += 4;
    int body_len = n - (int)(body - buf);

    // Read remaining body if needed
    char* clh = strstr(buf, "Content-Length: ");
    if (clh) {
        int expected = atoi(clh + 16);
        while (body_len < expected) {
            int r = recv(s, body + body_len, expected - body_len, 0);
            if (r <= 0) break;
            body_len += r;
        }
    }

    // Parse multipart
    std::string marker = std::string("--") + bd;
    std::vector<int16_t> pcm;
    char* search = body;
    while (search < body + body_len) {
        char* section_start = strstr(search, marker.c_str());
        if (!section_start) break;
        section_start += marker.size();
        if (section_start >= body + body_len) break;
        search = section_start;
        // Skip headers
        char* data_start = strstr(section_start, "\r\n\r\n");
        if (!data_start) break;
        data_start += 4;
        // Find next boundary or end
        char* next_bd = strstr(data_start, marker.c_str());
        int data_len = next_bd ? (int)(next_bd - data_start) : (int)(body + body_len - data_start);
        // Trim trailing \r\n
        if (data_len >= 2 && data_start[data_len-2] == '\r' && data_start[data_len-1] == '\n')
            data_len -= 2;
        // This is the audio field
        if (strstr(section_start, "name=\"audio\"")) {
            int nsamples = data_len / 2;
            pcm.resize(nsamples);
            memcpy(pcm.data(), data_start, nsamples * 2);
        }
    }

    if (pcm.empty()) {
        SendJson(s, 400, "{\"text\":\"\",\"error\":\"empty audio\"}");
        closesocket(s); return;
    }

    // Write temp WAV
    char tmp_path[MAX_PATH];
    GetTempPathA(MAX_PATH, tmp_path);
    strcat(tmp_path, "asr_cpp.wav");
    WriteWav(tmp_path, pcm.data(), (int)pcm.size());

    // Convert int16 to float
    int nsamples = (int)pcm.size();
    std::vector<float> samples_f(nsamples);
    for (int i = 0; i < nsamples; i++)
        samples_f[i] = pcm[i] / 32768.0f;

    // ASR
    std::lock_guard<std::mutex> lock(g_mutex);
    auto stream = SherpaOnnxCreateOfflineStream(g_recognizer);
    SherpaOnnxAcceptWaveformOffline(stream, 16000, samples_f.data(), nsamples);
    SherpaOnnxDecodeOfflineStream(g_recognizer, stream);
    const SherpaOnnxOfflineRecognizerResult* result = SherpaOnnxGetOfflineStreamResult(stream);
    std::string text = result && result->text ? result->text : "";

    // Punctuation
    if (!text.empty() && g_punct) {
        const char* punct_text = SherpaOfflinePunctuationAddPunct(g_punct, text.c_str());
        if (punct_text) {
            text = punct_text;
        }
    }

    SherpaOnnxDestroyOfflineRecognizerResult(result);
    SherpaOnnxDestroyOfflineStream(stream);

    float dur = (float)pcm.size() / 16000.0f;
    printf("[ASR] %.1fs -> \"%s\"\n", dur, text.c_str());

    char json[16384];
    snprintf(json, sizeof(json), "{\"text\":\"%s\"}", text.c_str());
    SendJson(s, 200, json);
    closesocket(s);

    DeleteFileA(tmp_path);
}

static void ServerThread() {
    WSADATA wsa;
    WSAStartup(MAKEWORD(2,2), &wsa);

    SOCKET server = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = inet_addr(g_host.c_str());
    addr.sin_port = htons(g_port);
    bind(server, (sockaddr*)&addr, sizeof(addr));
    listen(server, 5);

    printf("[Server] Listening on %s:%d\n", g_host.c_str(), g_port);

    while (true) {
        SOCKET client = accept(server, nullptr, nullptr);
        if (client == INVALID_SOCKET) break;
        std::thread(HandleClient, client).detach();
    }
    closesocket(server);
    WSACleanup();
}

// ============ Main ============
int main(int argc, char* argv[]) {
    g_model_dir = "models/sherpa-onnx-paraformer-zh-2024-03-09";
    g_punct_dir = "models/sherpa-onnx-punct-ct-transformer-zh-en-vocab272727-2024-04-12";

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--port") == 0 && i+1 < argc) g_port = atoi(argv[++i]);
        else if (strcmp(argv[i], "--host") == 0 && i+1 < argc) g_host = argv[++i];
        else if (strcmp(argv[i], "--model-dir") == 0 && i+1 < argc) g_model_dir = argv[++i];
        else if (strcmp(argv[i], "--punct-dir") == 0 && i+1 < argc) g_punct_dir = argv[++i];
    }

    printf("=== CPU ASR Backend (C++) ===\n");
    printf("[Init] Loading Paraformer-Large ONNX...\n");

    // Paraformer - zero init config
    SherpaOnnxOfflineRecognizerConfig config;
    memset(&config, 0, sizeof(config));
    config.model_config.num_threads = 2;
    config.model_config.provider = "cpu";
    std::string model_path = g_model_dir + "/model.int8.onnx";
    std::string tokens_path = g_model_dir + "/tokens.txt";
    config.model_config.paraformer.model = model_path.c_str();
    config.model_config.tokens = tokens_path.c_str();

    g_recognizer = SherpaOnnxCreateOfflineRecognizer(&config);
    if (!g_recognizer) {
        printf("[Error] Failed to create recognizer\n");
        return 1;
    }
    printf("[Init] ASR model loaded OK\n");

    // Punctuation - zero init config
    SherpaOnnxOfflinePunctuationConfig pconfig;
    memset(&pconfig, 0, sizeof(pconfig));
    std::string punct_model = g_punct_dir + "/model.onnx";
    pconfig.model.ct_transformer = punct_model.c_str();
    pconfig.model.num_threads = 1;
    g_punct = SherpaOnnxCreateOfflinePunctuation(&pconfig);
    if (g_punct) {
        printf("[Init] Punctuation model loaded OK\n");
    } else {
        printf("[Warn] Punctuation model not loaded, text will have no punctuation\n");
    }

    printf("[Server] Ready.\n");
    ServerThread();

    SherpaOnnxDestroyOfflineRecognizer(g_recognizer);
    if (g_punct) SherpaOnnxDestroyOfflinePunctuation(g_punct);
    return 0;
}
