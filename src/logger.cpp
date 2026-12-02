#include "logger.h"

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace AccessLog {

static CRITICAL_SECTION g_cs;
static bool g_csInit = false;
static FILE* g_file = nullptr;
static DWORD g_startTick = 0;
static PVOID g_vehHandle = nullptr;
static LPTOP_LEVEL_EXCEPTION_FILTER g_prevUef = nullptr;
static volatile LONG g_inCrash = 0;
static volatile LONG g_vehLogCount = 0;
static volatile LONG g_warnCount = 0;
static volatile LONG g_errorCount = 0;

static char g_bcMode[64]      = "startup";
static char g_bcPos[96]       = "n/a";
static char g_bcAutowalk[64]  = "off";
static char g_bcAutodrive[64] = "off";
static char g_bcSpeech[160]   = "none";

static const char* LevelStr(Level lvl) {
    switch (lvl) {
        case Level::Trace: return "TRACE";
        case Level::Debug: return "DEBUG";
        case Level::Info:  return "INFO ";
        case Level::Warn:  return "WARN ";
        case Level::Error: return "ERROR";
        case Level::Crash: return "CRASH";
        default:           return "?????";
    }
}

static std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return "";
    int needed = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (needed <= 1) return "";
    std::string out(static_cast<size_t>(needed - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, &out[0], needed, nullptr, nullptr);
    return out;
}

static void WriteLineLocked(Level level, const char* tag, const char* utf8Msg) {
    if (!g_file) return;
    if (level == Level::Warn) InterlockedIncrement(&g_warnCount);
    else if (level == Level::Error || level == Level::Crash) InterlockedIncrement(&g_errorCount);
    SYSTEMTIME st;
    GetLocalTime(&st);
    DWORD elapsed = GetTickCount() - g_startTick;
    DWORD tid = GetCurrentThreadId();
    fprintf(g_file, "[%02u:%02u:%02u.%03u][+%07lu][T:%05lu][%s][%-8s] %s\r\n",
            st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
            static_cast<unsigned long>(elapsed),
            static_cast<unsigned long>(tid),
            LevelStr(level),
            tag ? tag : "GEN",
            utf8Msg ? utf8Msg : "");
    // Flush every line so zero log data is ever lost on sudden termination or crash.
    fflush(g_file);
}

static void DescribeAddress(uintptr_t addr, char* outBuf, size_t outSz) {
    HMODULE mod = nullptr;
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCSTR>(addr), &mod) && mod) {
        char path[MAX_PATH] = {};
        GetModuleFileNameA(mod, path, MAX_PATH);
        const char* baseName = strrchr(path, '\\');
        baseName = baseName ? baseName + 1 : path;
        uintptr_t rva = addr - reinterpret_cast<uintptr_t>(mod);
        snprintf(outBuf, outSz, "%s+0x%06X (0x%08X)", baseName, static_cast<unsigned>(rva), static_cast<unsigned>(addr));
    } else {
        snprintf(outBuf, outSz, "<unknown> (0x%08X)", static_cast<unsigned>(addr));
    }
}

static void LogCrashContext(const char* source, EXCEPTION_POINTERS* ep, bool permanentLatch) {
    if (!ep || !ep->ExceptionRecord || !ep->ContextRecord) return;
    if (InterlockedCompareExchange(&g_inCrash, 1, 0) != 0) return;

    const EXCEPTION_RECORD* er = ep->ExceptionRecord;
    const CONTEXT* ctx = ep->ContextRecord;
    char addrDesc[160] = {};
    DescribeAddress(reinterpret_cast<uintptr_t>(er->ExceptionAddress), addrDesc, sizeof(addrDesc));

    if (g_csInit) EnterCriticalSection(&g_cs);
    WriteLineLocked(Level::Crash, source, "================ UNHANDLED EXCEPTION ================");
    char line[384];
    snprintf(line, sizeof(line), "ExceptionCode=0x%08lX Flags=0x%08lX At=%s",
             er->ExceptionCode, er->ExceptionFlags, addrDesc);
    WriteLineLocked(Level::Crash, source, line);

    if (er->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && er->NumberParameters >= 2) {
        const char* op = (er->ExceptionInformation[0] == 0) ? "READ" :
                         (er->ExceptionInformation[0] == 1) ? "WRITE" : "EXEC";
        snprintf(line, sizeof(line), "AccessViolation: %s at 0x%08X", op, static_cast<unsigned>(er->ExceptionInformation[1]));
        WriteLineLocked(Level::Crash, source, line);
    }

    snprintf(line, sizeof(line), "Regs: EAX=%08lX EBX=%08lX ECX=%08lX EDX=%08lX",
             ctx->Eax, ctx->Ebx, ctx->Ecx, ctx->Edx);
    WriteLineLocked(Level::Crash, source, line);
    snprintf(line, sizeof(line), "      ESI=%08lX EDI=%08lX EBP=%08lX ESP=%08lX EIP=%08lX EFLAGS=%08lX",
             ctx->Esi, ctx->Edi, ctx->Ebp, ctx->Esp, ctx->Eip, ctx->EFlags);
    WriteLineLocked(Level::Crash, source, line);

    snprintf(line, sizeof(line), "Breadcrumbs: mode=[%s] pos=[%s] autowalk=[%s] autodrive=[%s] lastSpeech=[%s]",
             g_bcMode, g_bcPos, g_bcAutowalk, g_bcAutodrive, g_bcSpeech);
    WriteLineLocked(Level::Crash, source, line);

    // Dump top 12 stack words safely via VirtualQuery check
    MEMORY_BASIC_INFORMATION mbi = {};
    if (VirtualQuery(reinterpret_cast<LPCVOID>(ctx->Esp), &mbi, sizeof(mbi)) &&
        mbi.State == MEM_COMMIT && !(mbi.Protect & PAGE_NOACCESS)) {
        const uint32_t* sp = reinterpret_cast<const uint32_t*>(ctx->Esp);
        uintptr_t regionEnd = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
        for (int i = 0; i < 12; ++i) {
            if (reinterpret_cast<uintptr_t>(sp + i + 1) > regionEnd) break;
            char sym[160] = {};
            DescribeAddress(sp[i], sym, sizeof(sym));
            snprintf(line, sizeof(line), "  [ESP+%02X] = %s", i * 4, sym);
            WriteLineLocked(Level::Crash, source, line);
        }
    }
    WriteLineLocked(Level::Crash, source, "=====================================================");
    if (g_csInit) LeaveCriticalSection(&g_cs);

    if (!permanentLatch) {
        InterlockedExchange(&g_inCrash, 0);
    }
}

static bool IsFatalExceptionCode(DWORD code) {
    switch (code) {
        case EXCEPTION_ACCESS_VIOLATION:
        case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:
        case EXCEPTION_DATATYPE_MISALIGNMENT:
        case EXCEPTION_FLT_DIVIDE_BY_ZERO:
        case EXCEPTION_ILLEGAL_INSTRUCTION:
        case EXCEPTION_IN_PAGE_ERROR:
        case EXCEPTION_INT_DIVIDE_BY_ZERO:
        case EXCEPTION_PRIV_INSTRUCTION:
        case EXCEPTION_STACK_OVERFLOW:
            return true;
        default:
            return false;
    }
}

static bool IsAddressInGtaOrMod(LPCVOID addr) {
    HMODULE mod = nullptr;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCSTR>(addr), &mod) || !mod) {
        return false;
    }
    char path[MAX_PATH] = {};
    GetModuleFileNameA(mod, path, MAX_PATH);
    const char* baseName = strrchr(path, '\\');
    baseName = baseName ? baseName + 1 : path;
    return (_stricmp(baseName, "gta2.exe") == 0 || _stricmp(baseName, "dplayx.dll") == 0);
}

static LONG WINAPI VectoredCrashHandler(EXCEPTION_POINTERS* ep) {
    if (ep && ep->ExceptionRecord && IsFatalExceptionCode(ep->ExceptionRecord->ExceptionCode)) {
        if (IsAddressInGtaOrMod(ep->ExceptionRecord->ExceptionAddress)) {
            if (InterlockedIncrement(&g_vehLogCount) <= 5) {
                LogCrashContext("VEH", ep, false);
            }
        }
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

static LONG WINAPI UnhandledCrashFilter(EXCEPTION_POINTERS* ep) {
    LogCrashContext("UEF", ep, true);
    if (g_prevUef) return g_prevUef(ep);
    return EXCEPTION_CONTINUE_SEARCH;
}

void Init() {
    if (g_file) return;
    if (!g_csInit) {
        InitializeCriticalSection(&g_cs);
        g_csInit = true;
    }
    g_startTick = GetTickCount();
    g_warnCount = 0;
    g_errorCount = 0;

    // Resolve log paths next to gta2.exe so shortcuts with custom WorkingDir never misplace logs
    char exePath[MAX_PATH] = {};
    GetModuleFileNameA(nullptr, exePath, MAX_PATH);
    char baseDir[MAX_PATH] = {};
    strncpy(baseDir, exePath, sizeof(baseDir) - 1);
    char* lastSlash = strrchr(baseDir, '\\');
    if (lastSlash) {
        *(lastSlash + 1) = '\0';
    } else {
        baseDir[0] = '\0';
    }

    char logCur[MAX_PATH], logPrev1[MAX_PATH], logPrev2[MAX_PATH];
    snprintf(logCur,   sizeof(logCur),   "%sgta2_access.log", baseDir);
    snprintf(logPrev1, sizeof(logPrev1), "%sgta2_access_prev1.log", baseDir);
    snprintf(logPrev2, sizeof(logPrev2), "%sgta2_access_prev2.log", baseDir);

    // Keep the last 3 sessions so back-to-back restarts never destroy a crash/bug log
    MoveFileExA(logPrev1, logPrev2, MOVEFILE_REPLACE_EXISTING);
    MoveFileExA(logCur,   logPrev1, MOVEFILE_REPLACE_EXISTING);

    g_file = fopen(logCur, "wb");
    if (g_file) {
        const unsigned char bom[3] = {0xEF, 0xBB, 0xBF};
        fwrite(bom, 1, 3, g_file);
    }

    char cwd[MAX_PATH] = {};
    GetCurrentDirectoryA(MAX_PATH, cwd);

    FormatA(Level::Info, "BOOT", "=== GTA 2 Accessibility Mod Session Start (PID=%lu, Build=%s %s) ===",
            GetCurrentProcessId(), __DATE__, __TIME__);
    FormatA(Level::Info, "BOOT", "Executable: %s", exePath);
    FormatA(Level::Info, "BOOT", "WorkingDir: %s", cwd);
    FormatA(Level::Info, "BOOT", "LogFile:    %s", logCur);

    g_vehHandle = AddVectoredExceptionHandler(0, VectoredCrashHandler);
    g_prevUef = SetUnhandledExceptionFilter(UnhandledCrashFilter);
    std::atexit(Shutdown);
    WriteA(Level::Debug, "BOOT", "Crash diagnostics (VEH + UEF) armed.");
}

void Shutdown() {
    if (g_vehHandle) {
        RemoveVectoredExceptionHandler(g_vehHandle);
        g_vehHandle = nullptr;
    }
    if (g_csInit) EnterCriticalSection(&g_cs);
    if (g_file) {
        double secs = static_cast<double>(GetTickCount() - g_startTick) * 0.001;
        char summary[256];
        snprintf(summary, sizeof(summary),
                 "Session summary: duration=%.1fs warnings=%ld errors=%ld lastMode=[%s] lastPos=[%s]",
                 secs, g_warnCount, g_errorCount, g_bcMode, g_bcPos);
        WriteLineLocked(Level::Info, "SHUTDOWN", summary);
        WriteLineLocked(Level::Info, "SHUTDOWN", "=== GTA 2 Accessibility Mod Session End ===");
        fclose(g_file);
        g_file = nullptr;
    }
    if (g_csInit) LeaveCriticalSection(&g_cs);
}

void WriteW(Level level, const char* tag, const std::wstring& msg) {
    if (!g_file) return;
    std::string u8 = WideToUtf8(msg);
    EnterCriticalSection(&g_cs);
    WriteLineLocked(level, tag, u8.c_str());
    LeaveCriticalSection(&g_cs);
}

void WriteA(Level level, const char* tag, const char* msg) {
    if (!g_file) return;
    EnterCriticalSection(&g_cs);
    WriteLineLocked(level, tag, msg);
    LeaveCriticalSection(&g_cs);
}

void FormatA(Level level, const char* tag, const char* fmt, ...) {
    if (!g_file) return;
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    WriteA(level, tag, buf);
}

void FormatW(Level level, const char* tag, const wchar_t* fmt, ...) {
    if (!g_file) return;
    wchar_t buf[1024];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf(buf, sizeof(buf) / sizeof(buf[0]) - 1, fmt, ap);
    buf[sizeof(buf) / sizeof(buf[0]) - 1] = 0;
    va_end(ap);
    WriteW(level, tag, buf);
}

void SetBreadcrumb(const char* key, const char* value) {
    if (!key || !value) return;
    if (strcmp(key, "mode") == 0) {
        strncpy(g_bcMode, value, sizeof(g_bcMode) - 1);
        g_bcMode[sizeof(g_bcMode) - 1] = 0;
    } else if (strcmp(key, "pos") == 0) {
        strncpy(g_bcPos, value, sizeof(g_bcPos) - 1);
        g_bcPos[sizeof(g_bcPos) - 1] = 0;
    } else if (strcmp(key, "autowalk") == 0) {
        strncpy(g_bcAutowalk, value, sizeof(g_bcAutowalk) - 1);
        g_bcAutowalk[sizeof(g_bcAutowalk) - 1] = 0;
    } else if (strcmp(key, "autodrive") == 0) {
        strncpy(g_bcAutodrive, value, sizeof(g_bcAutodrive) - 1);
        g_bcAutodrive[sizeof(g_bcAutodrive) - 1] = 0;
    } else if (strcmp(key, "speech") == 0) {
        strncpy(g_bcSpeech, value, sizeof(g_bcSpeech) - 1);
        g_bcSpeech[sizeof(g_bcSpeech) - 1] = 0;
    }
}

} // namespace AccessLog
