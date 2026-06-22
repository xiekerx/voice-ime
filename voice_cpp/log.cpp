// log.cpp - debug file logger
#include "log.h"
#include <windows.h>
#include <cstdio>
#include <cstdarg>
#include <ctime>

static std::wstring g_logPath;
static std::mutex g_logMutex;
static bool g_initialized = false;

void LogInit(const std::wstring& dir) {
    std::lock_guard<std::mutex> lock(g_logMutex);
    g_logPath = dir + L"\\voice_ime_debug.log";

    // Truncate on init
    FILE* f = _wfopen(g_logPath.c_str(), L"w");
    if (f) {
        SYSTEMTIME st;
        GetLocalTime(&st);
        fprintf(f, "=== Voice IME Debug Log ===\n");
        fprintf(f, "=== Started: %04d-%02d-%02d %02d:%02d:%02d ===\n\n",
            st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
        fclose(f);
    }
    g_initialized = true;
}

void Log(const char* module, const char* fmt, ...) {
    if (!g_initialized) return;

    va_list args;
    va_start(args, fmt);

    // Format the message
    char msg[2048];
    vsnprintf(msg, sizeof(msg), fmt, args);
    va_end(args);

    // Timestamp
    SYSTEMTIME st;
    GetLocalTime(&st);

    std::lock_guard<std::mutex> lock(g_logMutex);
    FILE* f = _wfopen(g_logPath.c_str(), L"a");
    if (f) {
        fprintf(f, "[%02d:%02d:%02d.%03d] [%s] %s\n",
            st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
            module, msg);
        fflush(f);
        fclose(f);
    }
}

void LogW(const char* module, const char* fmt, ...) {
    if (!g_initialized) return;

    DWORD err = GetLastError();  // capture before any other API call
    va_list args;
    va_start(args, fmt);

    char msg[2048];
    vsnprintf(msg, sizeof(msg), fmt, args);
    va_end(args);

    // Format with error code
    char full[2300];
    snprintf(full, sizeof(full), "%s (err=%lu)", msg, err);

    SYSTEMTIME st;
    GetLocalTime(&st);

    std::lock_guard<std::mutex> lock(g_logMutex);
    FILE* f = _wfopen(g_logPath.c_str(), L"a");
    if (f) {
        fprintf(f, "[%02d:%02d:%02d.%03d] [%s] %s\n",
            st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
            module, full);
        fflush(f);
        fclose(f);
    }
}
