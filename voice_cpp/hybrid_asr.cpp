// hybrid_asr.cpp - HTTP multipart POST to Python ASR backend via WinHTTP
#include "hybrid_asr.h"
#include "log.h"
#include <windows.h>
#include <winhttp.h>
#include <codecvt>
#include <locale>
#pragma comment(lib, "winhttp.lib")

static std::wstring Utf8ToWide(const std::string& utf8) {
    if (utf8.empty()) return L"";
    int len = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, nullptr, 0);
    if (len <= 0) return L"";
    std::wstring result(len, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, &result[0], len);
    result.resize(len - 1);
    return result;
}

static std::string WideToUtf8(const std::wstring& ws) {
    if (ws.empty()) return "";
    int len = WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (len <= 0) return "";
    std::string result(len - 1, '\0');
    WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), -1, &result[0], len, nullptr, nullptr);
    return result;
}

// ── URL parsing helpers ──
struct UrlParts {
    std::wstring host;
    int port = 80;
    std::wstring path;
    bool https = false;
};

static UrlParts ParseUrl(const std::string& url) {
    UrlParts p;
    const char* s = url.c_str();
    if (strncmp(s, "https://", 8) == 0) { p.https = true; s += 8; p.port = 443; }
    else if (strncmp(s, "http://", 7) == 0) { s += 7; }

    const char* slash = strchr(s, '/');
    std::string hostPort(s, slash ? (size_t)(slash - s) : strlen(s));
    if (slash) p.path = Utf8ToWide(slash);

    auto colon = hostPort.find(':');
    if (colon != std::string::npos) {
        p.host = Utf8ToWide(hostPort.substr(0, colon));
        p.port = atoi(hostPort.c_str() + colon + 1);
    } else {
        p.host = Utf8ToWide(hostPort);
    }
    return p;
}

// ── Multipart body builder ──
std::string HybridAsr::BuildMultipartBody(
    const std::vector<int16_t>& audio,
    int sample_rate,
    const std::string& hotwords,
    std::string& boundary)
{
    boundary = "----VoiceIME";
    boundary += std::to_string(GetTickCount64());

    std::string body;
    auto add = [&](const std::string& s) { body += s; };

    // audio field
    add("--" + boundary + "\r\n");
    add("Content-Disposition: form-data; name=\"audio\"; filename=\"audio.pcm\"\r\n");
    add("Content-Type: application/octet-stream\r\n\r\n");
    body.append((const char*)audio.data(), audio.size() * sizeof(int16_t));
    add("\r\n");

    // sample_rate field
    add("--" + boundary + "\r\n");
    add("Content-Disposition: form-data; name=\"sample_rate\"\r\n\r\n");
    add(std::to_string(sample_rate) + "\r\n");

    // hotwords field
    if (!hotwords.empty()) {
        add("--" + boundary + "\r\n");
        add("Content-Disposition: form-data; name=\"hotwords\"\r\n\r\n");
        add(hotwords + "\r\n");
    }

    add("--" + boundary + "--\r\n");
    return body;
}

// ── Main entry point ──
std::wstring HybridAsr::Recognize(
    const std::string& url,
    const std::vector<int16_t>& audio,
    int sample_rate,
    const std::string& hotwords)
{
    if (url.empty() || audio.empty()) return L"";
    if (audio.size() < 16000) return L""; // skip < 1 second, likely noise

    UrlParts parts = ParseUrl(url);
    if (parts.host.empty()) return L"";

    std::string boundary;
    std::string body = BuildMultipartBody(audio, sample_rate, hotwords, boundary);

    // Open session
    HINTERNET hSession = WinHttpOpen(
        L"VoiceIME/1.0",
        WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) { Log("HYBRID", "WinHttpOpen failed"); return L""; }

    HINTERNET hConnect = WinHttpConnect(hSession, parts.host.c_str(),
        (INTERNET_PORT)parts.port, 0);
    if (!hConnect) { Log("HYBRID", "WinHttpConnect failed"); WinHttpCloseHandle(hSession); return L""; }

    HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"POST",
        parts.path.c_str(), nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
        parts.https ? WINHTTP_FLAG_SECURE : 0);
    if (!hRequest) {
        Log("HYBRID", "WinHttpOpenRequest failed");
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return L"";
    }

    // Set timeout
    DWORD timeout = 5000;  // 5s, GPU should return in ~2s
    WinHttpSetOption(hRequest, WINHTTP_OPTION_CONNECT_TIMEOUT, &timeout, sizeof(timeout));
    WinHttpSetOption(hRequest, WINHTTP_OPTION_RECEIVE_TIMEOUT, &timeout, sizeof(timeout));
    WinHttpSetOption(hRequest, WINHTTP_OPTION_SEND_TIMEOUT, &timeout, sizeof(timeout));

    // Set content type header
    std::wstring ct = L"multipart/form-data; boundary=" + Utf8ToWide(boundary);
    WinHttpAddRequestHeaders(hRequest, (L"Content-Type: " + ct).c_str(),
        (DWORD)-1, WINHTTP_ADDREQ_FLAG_ADD);

    // Send
    BOOL ok = WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
        (LPVOID)body.data(), (DWORD)body.size(), (DWORD)body.size(), 0);
    if (!ok) {
        Log("HYBRID", "WinHttpSendRequest failed: %d", GetLastError());
        WinHttpCloseHandle(hRequest);
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return L"";
    }

    ok = WinHttpReceiveResponse(hRequest, nullptr);
    if (!ok) {
        Log("HYBRID", "WinHttpReceiveResponse failed");
        WinHttpCloseHandle(hRequest);
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return L"";
    }

    // Read response body
    std::string resp;
    char buf[4096];
    DWORD read = 0;
    while (WinHttpReadData(hRequest, buf, sizeof(buf), &read) && read > 0) {
        resp.append(buf, read);
    }

    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);

    if (resp.empty()) { Log("HYBRID", "empty response"); return L""; }

    // Parse JSON: {"text":"...","elapsed_ms":123}
    // Find "text" key, then find the colon after it, then find the opening quote
    auto pos = resp.find("\"text\"");
    if (pos == std::string::npos) { Log("HYBRID", "no 'text' in response: %s", resp.c_str()); return L""; }
    
    // Find the colon after "text"
    auto colonPos = resp.find(':', pos + 6);
    if (colonPos == std::string::npos) return L"";
    
    // Find the opening quote of the value (skip whitespace between colon and quote)
    pos = resp.find('"', colonPos + 1);
    if (pos == std::string::npos) return L"";
    
    // Find the closing quote, handling escaped quotes
    auto end = pos + 1;
    while (end < resp.size()) {
        if (resp[end] == '\\' && end + 1 < resp.size()) {
            end += 2;  // skip escaped char
        } else if (resp[end] == '"') {
            break;
        } else {
            end++;
        }
    }
    if (end >= resp.size()) return L"";
    
    // Unescape JSON string
    std::string text;
    for (size_t i = pos + 1; i < end; i++) {
        if (resp[i] == '\\' && i + 1 < end) {
            char next = resp[i + 1];
            if (next == 'n') text += '\n';
            else if (next == 't') text += '\t';
            else if (next == 'r') text += '\r';
            else if (next == '"') text += '"';
            else if (next == '\\') text += '\\';
            else if (next == '/') text += '/';
            else text += next;
            i++;
        } else {
            text += resp[i];
        }
    }
    Log("HYBRID", "result: \"%s\"", text.c_str());
    return Utf8ToWide(text);
}
