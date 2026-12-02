#pragma once

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdint>
#include <string>

namespace AccessLog {

enum class Level {
    Trace = 0,
    Debug = 1,
    Info  = 2,
    Warn  = 3,
    Error = 4,
    Crash = 5
};

// Initializes gta2_access.log (rotating previous log to gta2_access_prev.log),
// installs crash handlers (VEH + UnhandledExceptionFilter), and logs system/process header.
void Init();
void Shutdown();

// Thread-safe UTF-8 logging with monotonic ms, wall-clock HH:MM:SS.mmm, TID, level, and tag.
void WriteW(Level level, const char* tag, const std::wstring& msg);
void WriteA(Level level, const char* tag, const char* msg);
void FormatA(Level level, const char* tag, const char* fmt, ...);
void FormatW(Level level, const char* tag, const wchar_t* fmt, ...);

// Keep lightweight breadcrumb of recent high-level state for crash reports.
void SetBreadcrumb(const char* key, const char* value);

} // namespace AccessLog
