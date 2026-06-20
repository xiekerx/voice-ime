// log.h - debug file logger for voice IME
#pragma once
#include <string>
#include <mutex>

void LogInit(const std::wstring& dir);
void Log(const char* module, const char* fmt, ...);
void LogW(const char* module, const char* fmt, ...);  // with GetLastError
