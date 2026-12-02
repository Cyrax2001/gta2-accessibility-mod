// GTA 2 Screen Reader Accessibility Mod
// Loaded transparently as a 32-bit dplayx.dll proxy for Rockstar Classics gta2.exe v9.60.
// Features:
//  - Crash-safe UTF-8 diagnostic logger (gta2_access.log + VEH/UEF crash handler)
//  - Frontend menus, text input, HUD banners, briefings, pickups, zones, vehicles, timers, pause/quit
//  - Scene Scanner with Category Filter (Shift+, / Shift+. categories, , / . objects)
//  - Smart Mission Objective button (O / Shift+O) with native HudArrow tracking
//  - 6-category Message Buffers (PgUp/PgDn/Home/End, Shift+PgUp/PgDn categories)
//  - Adaptive 3D-aware A* Auto-Walk & Auto-Drive (W to toggle, Shift+W driving profiles)

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <string>

#include "logger.h"
#include "i18n.h"
#include "game_api.h"
#include "nav_common.h"
#include "audio_cues.h"
#include "scanner.h"
#include "autowalk.h"
#include "autodrive.h"
#include "autoaim.h"
#include "buffers.h"

// ---------------------------------------------------------------------------
// DirectPlay proxy fallback (allows GTA 2 to boot on Windows 10/11 without
// installing the legacy DirectPlay Windows optional component).
// ---------------------------------------------------------------------------
typedef HRESULT(__stdcall *DirectPlayCreateFn)(void*, void**, void*);
typedef HRESULT(__stdcall *DirectPlayLobbyCreateAFn)(void*, void**, void*, void*, DWORD);

static HMODULE g_realDplay = nullptr;
static DirectPlayCreateFn g_realDPCreate = nullptr;
static DirectPlayLobbyCreateAFn g_realDPLobbyCreateA = nullptr;
static bool g_realDplayChecked = false;

static void TryLoadRealDirectPlay() {
    if (g_realDplayChecked) return;
    g_realDplayChecked = true;

    wchar_t sysPath[MAX_PATH] = {};
    UINT len = GetSystemDirectoryW(sysPath, MAX_PATH);
    if (len == 0 || len >= MAX_PATH - 16) return;
    wcscat_s(sysPath, L"\\dplayx.dll");

    WIN32_FILE_ATTRIBUTE_DATA fad = {};
    if (!GetFileAttributesExW(sysPath, GetFileExInfoStandard, &fad)) return;
    if (fad.nFileSizeLow < 30000) return;

    g_realDplay = LoadLibraryW(sysPath);
    if (g_realDplay) {
        g_realDPCreate = reinterpret_cast<DirectPlayCreateFn>(GetProcAddress(g_realDplay, MAKEINTRESOURCEA(1)));
        g_realDPLobbyCreateA = reinterpret_cast<DirectPlayLobbyCreateAFn>(GetProcAddress(g_realDplay, MAKEINTRESOURCEA(5)));
    }
}

extern "C" HRESULT __stdcall DirectPlayCreate(void* lpGUID, void** lplpDP, void* pUnk) {
    TryLoadRealDirectPlay();
    if (g_realDPCreate) return g_realDPCreate(lpGUID, lplpDP, pUnk);
    if (lplpDP) *lplpDP = nullptr;
    return E_FAIL;
}

extern "C" HRESULT __stdcall DirectPlayLobbyCreateA(void* lpGUID, void** lplpDPL, void* pUnk, void* lpData, DWORD dwDataSize) {
    TryLoadRealDirectPlay();
    if (g_realDPLobbyCreateA) return g_realDPLobbyCreateA(lpGUID, lplpDPL, pUnk, lpData, dwDataSize);
    if (lplpDPL) *lplpDPL = nullptr;
    return E_FAIL;
}

// ---------------------------------------------------------------------------
// Tolk dynamic loader (lazy-initialized on main thread, never inside DllMain)
// ---------------------------------------------------------------------------
typedef void(__cdecl *Tolk_LoadFn)();
typedef void(__cdecl *Tolk_UnloadFn)();
typedef void(__cdecl *Tolk_TrySAPIFn)(bool);
typedef const wchar_t*(__cdecl *Tolk_DetectScreenReaderFn)();
typedef bool(__cdecl *Tolk_OutputFn)(const wchar_t*, bool);
typedef bool(__cdecl *Tolk_SilenceFn)();

static HMODULE g_tolkMod = nullptr;
static Tolk_LoadFn pTolk_Load = nullptr;
static Tolk_UnloadFn pTolk_Unload = nullptr;
static Tolk_TrySAPIFn pTolk_TrySAPI = nullptr;
static Tolk_DetectScreenReaderFn pTolk_DetectScreenReader = nullptr;
static Tolk_OutputFn pTolk_Output = nullptr;
static Tolk_SilenceFn pTolk_Silence = nullptr;
static bool g_tolkInitAttempted = false;
static bool g_tolkReady = false;

static void EnsureTolkLoaded() {
    if (g_tolkInitAttempted) return;
    g_tolkInitAttempted = true;

    g_tolkMod = LoadLibraryW(L"Tolk.dll");
    if (!g_tolkMod) {
        AccessLog::FormatA(AccessLog::Level::Error, "TOLK", "Failed to load Tolk.dll (GetLastError=%lu)", GetLastError());
        return;
    }
    pTolk_Load = reinterpret_cast<Tolk_LoadFn>(GetProcAddress(g_tolkMod, "Tolk_Load"));
    pTolk_Unload = reinterpret_cast<Tolk_UnloadFn>(GetProcAddress(g_tolkMod, "Tolk_Unload"));
    pTolk_TrySAPI = reinterpret_cast<Tolk_TrySAPIFn>(GetProcAddress(g_tolkMod, "Tolk_TrySAPI"));
    pTolk_DetectScreenReader = reinterpret_cast<Tolk_DetectScreenReaderFn>(GetProcAddress(g_tolkMod, "Tolk_DetectScreenReader"));
    pTolk_Output = reinterpret_cast<Tolk_OutputFn>(GetProcAddress(g_tolkMod, "Tolk_Output"));
    pTolk_Silence = reinterpret_cast<Tolk_SilenceFn>(GetProcAddress(g_tolkMod, "Tolk_Silence"));

    if (pTolk_TrySAPI) pTolk_TrySAPI(true);
    if (pTolk_Load) {
        AccessLog::WriteA(AccessLog::Level::Debug, "TOLK", "Calling Tolk_Load()...");
        pTolk_Load();
        g_tolkReady = true;
        const wchar_t* sr = pTolk_DetectScreenReader ? pTolk_DetectScreenReader() : nullptr;
        std::wstring info = L"Tolk initialized. Active screen reader: ";
        info += (sr && sr[0]) ? sr : L"(SAPI fallback / none)";
        AccessLog::WriteW(AccessLog::Level::Info, "TOLK", info);
    }
}

static DWORD g_lastNonCompassSpeechTick = 0;

static void Speak(const char* tag, const std::wstring& text, bool interrupt) {
    if (text.empty()) return;
    if (tag && strcmp(tag, "COMPASS") != 0) {
        g_lastNonCompassSpeechTick = GetTickCount();
    }
    AccessLog::WriteW(AccessLog::Level::Info, tag, text);
    Buffers::RecordEvent(tag, text);

    // Save short ASCII-safe preview into crash breadcrumb
    char bc[140] = {};
    int n = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1, bc, sizeof(bc) - 1, nullptr, nullptr);
    if (n > 0) AccessLog::SetBreadcrumb("speech", bc);

    EnsureTolkLoaded();
    if (g_tolkReady && pTolk_Output) {
        pTolk_Output(text.c_str(), interrupt);
    }
}

// ---------------------------------------------------------------------------
// State tracking for deduplication, transitions & hotkeys
// ---------------------------------------------------------------------------
static uint16_t     g_lastScreenId = 0xFFFF;
static uint16_t     g_lastOptIdx = 0xFFFF;
static std::wstring g_lastFrontendOption;
static std::wstring g_lastNameInput;
static bool         g_wasEditingName = false;
static bool         g_wasInFrontend = true;

static std::wstring g_lastBrief;
static DWORD        g_lastBriefTick = 0;

static std::wstring g_lastBigMsg;
static DWORD        g_lastBigMsgTick = 0;

static std::wstring g_lastPickup;
static DWORD        g_lastPickupTick = 0;

static std::wstring g_lastTicker;
static DWORD        g_lastTickerTick = 0;

static std::wstring g_lastZone;
static DWORD        g_lastZoneTick = 0;
static std::wstring g_currentZone;
static std::wstring g_currentVehicle;
static void*        g_lastCarPtr = nullptr;
static bool         g_inGameInit = false;

// Live HUD state tracking for automatic announcements (weapon, wanted, low health, car damage, mission timer/counter)
static int16_t      g_lastWeaponId = -2;
static uint8_t      g_lastWantedLevel = 0;
static int16_t      g_lastHealth = 100;
static DWORD        g_lastLowHealthTick = 0;
static bool         g_carHalfWarned = false;
static bool         g_carCritWarned = false;
static bool         g_carFireWarned = false;
static bool         g_lastTimerActive = false;
static int32_t      g_lastTimerSec = -1;
static bool         g_lastCounterActive = false;
static int32_t      g_lastCounterVal = 0;
static DWORD        g_lastCounterSpeakTick = 0;

static bool         g_isPaused = false;
static DWORD        g_lastPauseDrawTick = 0;
static bool         g_wasQuitting = false;
static DWORD        g_quitResumePendingTick = 0;
static DWORD        g_lastBreadcrumbTick = 0;
static int          g_compassOctant = -1;
static int          g_compassPendingOctant = -1;
static DWORD        g_compassPendingSinceTick = 0;
static DWORD        g_lastCompassSpeakTick = 0;

// Edge-triggered hotkey states
static bool g_keyOWasDown = false;
static bool g_keyVWasDown = false;
static bool g_keyBackWasDown = false;
static bool g_keyCommaWasDown = false;
static bool g_keyPeriodWasDown = false;
static bool g_keyWWasDown = false;
static bool g_keyDWasDown = false;
static bool g_keyFWasDown = false;
static bool g_keyCWasDown = false;
static bool g_keyAWasDown = false;
static bool g_keySWasDown = false;
static bool g_keyHWasDown = false;
static bool g_keyMWasDown = false;
static bool g_keyGWasDown = false;
static bool g_keyTWasDown = false;
static bool g_keyPgUpWasDown = false;
static bool g_keyPgDnWasDown = false;
static bool g_keyHomeWasDown = false;
static bool g_keyEndWasDown = false;
static bool g_keyLWasDown = false;

// Car door blocked & Train boardability live state
static void* g_exitAttemptCar = nullptr;
static DWORD g_exitAttemptTick = 0;
static bool  g_prevEnterCarDown = false;
static DWORD g_lastDoorBlockedTick = 0;
static bool  g_wasRidingTrainStopped = false;
static void* g_lastBoardableTrainLead = nullptr;
static DWORD g_lastBoardableTrainTick = 0;
static DWORD g_lastTrainPollTick = 0;

static std::wstring FormatTimerConcise(int32_t totalSecs) {
    if (totalSecs < 0) totalSecs = 0;
    int32_t mins = totalSecs / 60;
    int32_t secs = totalSecs % 60;
    wchar_t buf[64];
    const wchar_t* minWord = (mins == 1)
        ? I18n::Pick(L"minuto", L"minute")
        : I18n::Pick(L"minutos", L"minutes");
    const wchar_t* secWord = (secs == 1)
        ? I18n::Pick(L"segundo", L"second")
        : I18n::Pick(L"segundos", L"seconds");
    if (mins > 0 && secs > 0) {
        swprintf_s(buf, L"%d %s %d", mins, minWord, secs);
    } else if (mins > 0) {
        swprintf_s(buf, L"%d %s", mins, minWord);
    } else {
        swprintf_s(buf, L"%d %s", secs, secWord);
    }
    return buf;
}

static const wchar_t* GetFrontendScreenTitle(uint16_t screenId) {
    switch (screenId) {
        case 0:  return I18n::Pick(L"Men\u00FA principal", L"Main menu");
        case 1:  return I18n::Pick(L"Jugar", L"Play");
        case 2:  return I18n::Pick(L"Opciones", L"Options");
        case 3:  return I18n::Pick(L"Nivel completado", L"Level complete");
        case 4:  return I18n::Pick(L"Juego completado", L"Game complete");
        case 5:  return I18n::Pick(L"Puntuaciones", L"High scores");
        case 6:  return I18n::Pick(L"Jugador muerto", L"Player dead");
        case 7:  return I18n::Pick(L"Multijugador", L"Multiplayer");
        case 8:  return I18n::Pick(L"Video de introducci\u00F3n", L"Intro video");
        case 9:  return I18n::Pick(L"Cr\u00E9ditos", L"Credits");
        case 10: return I18n::Pick(L"Escenarios extra", L"Bonus levels");
        case 11: return I18n::Pick(L"Partida guardada", L"Saved game");
        default: return nullptr;
    }
}

static bool IsGameWindowFocused() {
    HWND fg = GetForegroundWindow();
    HWND mainHwnd = Gta2::GetMainHwnd();
    if (!mainHwnd) return true;
    return (fg == mainHwnd);
}

// ---------------------------------------------------------------------------
// Hook 1: Frontend Frame Tick (0x004D1557 -> 0x0045A320)
// ---------------------------------------------------------------------------
static int __fastcall Hook_FrontendTick(void* frontend, void* /*edx*/) {
    int ret = Gta2::Orig_FrontendTick(frontend);
    if (!Gta2::IsPlausiblePtr(frontend)) return ret;

    if (!g_wasInFrontend) {
        g_wasInFrontend = true;
        AutoWalk::Stop(nullptr);
        AutoDrive::Stop(nullptr);
        AutoAim::Reset();
        Scanner::Reset();
        Buffers::Reset();
        g_exitAttemptCar = nullptr;
        g_wasRidingTrainStopped = false;
        g_lastBoardableTrainLead = nullptr;
        AccessLog::SetBreadcrumb("mode", "frontend");
        AccessLog::WriteA(AccessLog::Level::Info, "STATE", "Transition -> Frontend");
    }

    I18n::SyncFromGame();

    // Allow Shift + L language toggle even in menus (not while typing player name)
    if (IsGameWindowFocused() && !g_wasEditingName) {
        bool shiftDown = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
        bool ctrlDown  = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
        bool altDown   = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
        bool lDown     = (GetAsyncKeyState('L') & 0x8000) != 0;
        if (lDown && !g_keyLWasDown && shiftDown && !ctrlDown && !altDown) {
            Speak("LANG", I18n::ToggleLanguage(), true);
        }
        g_keyLWasDown = lDown;
    }

    // Reset in-game tracking while in Frontend
    g_inGameInit = false;
    g_isPaused = false;
    g_wasQuitting = false;
    g_quitResumePendingTick = 0;
    g_compassOctant = -1;
    g_compassPendingOctant = -1;

    uint8_t* fe = reinterpret_cast<uint8_t*>(frontend);
    uint16_t screenId = *reinterpret_cast<uint16_t*>(fe + 0x11E);
    uint32_t submode  = *reinterpret_cast<uint32_t*>(fe + 0x110);

    // Handle player name / high score text input mode (submode 3 or 5).
    // Note: fe + 0x114 is the blinking cursor phase (0/1 every ~130ms), so ignore it!
    if (submode == 3 || submode == 5) {
        const wchar_t* buf = reinterpret_cast<const wchar_t*>(fe + (submode == 3 ? 0xC98C : 0xC9A4));
        std::wstring typed = Gta2::DecodeGta2Text(buf);
        if (!g_wasEditingName) {
            g_wasEditingName = true;
            g_lastNameInput = typed;
            AccessLog::FormatA(AccessLog::Level::Debug, "FRONTEND", "Entered name input (submode=%lu)", submode);
            std::wstring prefix = I18n::Pick(L"Escribir nombre: ", L"Enter name: ");
            std::wstring emptyWord = I18n::Pick(L"vac\u00EDo", L"empty");
            Speak("INPUT", prefix + (typed.empty() ? emptyWord : typed), true);
        } else if (typed != g_lastNameInput) {
            g_lastNameInput = typed;
            Speak("INPUT", typed.empty() ? I18n::Pick(L"Vac\u00EDo", L"Empty") : typed, true);
        }
        return ret;
    } else if (g_wasEditingName) {
        g_wasEditingName = false;
        AccessLog::WriteA(AccessLog::Level::Debug, "FRONTEND", "Exited name input");
    }

    if (screenId == 8 || screenId == 15 || screenId > 16) {
        if (screenId != g_lastScreenId) {
            g_lastScreenId = screenId;
            g_lastOptIdx = 0xFFFF;
            g_lastFrontendOption.clear();
            if (screenId == 8) {
                Speak("VIDEO", I18n::Pick(
                    L"Video de introducci\u00F3n. Pulsa cualquier tecla para omitir.",
                    L"Intro video. Press any key to skip."), true);
            }
        }
        return ret;
    }

    uint8_t* scr = fe + 0x122 + static_cast<size_t>(screenId) * 0xBCA;
    uint16_t optCount = *reinterpret_cast<uint16_t*>(scr + 0x000);
    uint16_t selIdx   = *reinterpret_cast<uint16_t*>(scr + 0xBC6);

    std::wstring optText;
    if (optCount > 0 && optCount <= 20 && selIdx < optCount) {
        uint8_t* opt = scr + 0x004 + static_cast<size_t>(selIdx) * 0x82;
        uint8_t optType = opt[0];
        const wchar_t* rawText = nullptr;
        if (optType == 2) {
            Gta2::Fn_GetDynamicOptText(frontend, screenId, selIdx, &rawText);
        } else {
            rawText = reinterpret_cast<const wchar_t*>(opt + 0x06);
        }
        optText = Gta2::DecodeGta2Text(rawText);
    }

    bool screenChanged = (screenId != g_lastScreenId);
    bool optionChanged = (selIdx != g_lastOptIdx) || (optText != g_lastFrontendOption);

    if (screenChanged || optionChanged) {
        g_lastScreenId = screenId;
        g_lastOptIdx = selIdx;
        g_lastFrontendOption = optText;

        if (screenChanged) {
            char mbuf[64];
            snprintf(mbuf, sizeof(mbuf), "frontend:scr%u", static_cast<unsigned>(screenId));
            AccessLog::SetBreadcrumb("mode", mbuf);
            AccessLog::FormatA(AccessLog::Level::Debug, "FRONTEND", "Screen=%u optCount=%u selIdx=%u",
                               static_cast<unsigned>(screenId), static_cast<unsigned>(optCount), static_cast<unsigned>(selIdx));
        }

        std::wstring announcement;
        if (screenChanged) {
            const wchar_t* title = GetFrontendScreenTitle(screenId);
            if (title) {
                announcement = title;
                if (!optText.empty()) announcement += L". ";
            }
        }
        if (!optText.empty()) {
            announcement += optText;
        }
        if (!announcement.empty()) {
            Speak("MENU", announcement, true);
        }
    }
    return ret;
}

// ---------------------------------------------------------------------------
// Hooks 2-4: Mission Briefings / Phone Calls / Pager Subtitles
// ---------------------------------------------------------------------------
static int __stdcall Hook_HudBriefWrap(wchar_t* dst, const wchar_t* src, int maxWidth, int font) {
    int lines = Gta2::Orig_WrapText(dst, src, maxWidth, font);

    std::wstring body = Gta2::DecodeGta2Text(src);
    if (!body.empty()) {
        std::wstring full;
        if (Gta2::IsPlausiblePtr(dst)) {
            uint8_t gangIcon = reinterpret_cast<const uint8_t*>(dst)[0x502];
            const wchar_t* gang = Gta2::GetGangName(gangIcon);
            if (gang) {
                full = gang;
                full += L": ";
            }
        }
        full += body;

        DWORD now = GetTickCount();
        if (full != g_lastBrief || (now - g_lastBriefTick) > 2500) {
            g_lastBrief = full;
            g_lastBriefTick = now;
            Speak("BRIEF", full, false);
        }
    }
    return lines;
}

// ---------------------------------------------------------------------------
// Hook 5: Big Center Banners (WASTED, BUSTED, MISSION COMPLETE, KILL FRENZY...)
// ---------------------------------------------------------------------------
static void __fastcall Hook_HudBigMessage(void* self, void* /*edx*/) {
    Gta2::Orig_HudBigWrap(self);
    if (!Gta2::IsPlausiblePtr(self)) return;

    const wchar_t* raw = reinterpret_cast<const wchar_t*>(reinterpret_cast<const uint8_t*>(self) + 2);
    std::wstring msg = Gta2::DecodeGta2Text(raw);
    DWORD now = GetTickCount();
    if (!msg.empty() && (msg != g_lastBigMsg || (now - g_lastBigMsgTick) > 2000)) {
        g_lastBigMsg = msg;
        g_lastBigMsgTick = now;
        Speak(Gta2::IsOnMission() ? "MISSION_BANNER" : "BANNER", msg, true);
    }
}

// ---------------------------------------------------------------------------
// Hook 6: Weapon & Powerup Pickups
// ---------------------------------------------------------------------------
static void __fastcall Hook_HudPickup(void* self, void* /*edx*/) {
    Gta2::Orig_HudPickupMeasure(self);
    if (!Gta2::IsPlausiblePtr(self)) return;

    const wchar_t* raw = reinterpret_cast<const wchar_t*>(reinterpret_cast<const uint8_t*>(self) + 2);
    std::wstring msg = Gta2::DecodeGta2Text(raw);
    DWORD now = GetTickCount();
    if (!msg.empty() && (msg != g_lastPickup || (now - g_lastPickupTick) > 1200)) {
        g_lastPickup = msg;
        g_lastPickupTick = now;
        Speak("PICKUP", msg, false);
    }
}

// ---------------------------------------------------------------------------
// Hook 7: Small HUD Ticker / Status / Kill / Save Messages
// ---------------------------------------------------------------------------
static void __fastcall Hook_HudTicker(void* self, void* /*edx*/) {
    Gta2::Orig_HudTickerMeasure(self);
    if (!Gta2::IsPlausiblePtr(self)) return;

    const wchar_t* raw = reinterpret_cast<const wchar_t*>(reinterpret_cast<const uint8_t*>(self) + 2);
    std::wstring msg = Gta2::DecodeGta2Text(raw);
    DWORD now = GetTickCount();
    if (!msg.empty() && (msg != g_lastTicker || (now - g_lastTickerTick) > 1500)) {
        g_lastTicker = msg;
        g_lastTickerTick = now;
        Speak("TICKER", msg, false);
    }
}

// ---------------------------------------------------------------------------
// Hook 8: District / Zone Name Banner
// ---------------------------------------------------------------------------
static void __fastcall Hook_HudZoneName(void* self, void* /*edx*/) {
    Gta2::Orig_HudZoneMeasure(self);
    if (!Gta2::IsPlausiblePtr(self)) return;

    const wchar_t* raw = reinterpret_cast<const wchar_t*>(reinterpret_cast<const uint8_t*>(self) + 2);
    std::wstring msg = Gta2::DecodeGta2Text(raw);
    if (msg == L"TRAINING_MISSION") {
        msg = I18n::Pick(L"Zona de entrenamiento", L"Training area");
    }
    if (!msg.empty()) {
        g_currentZone = msg;
        DWORD now = GetTickCount();
        if (msg != g_lastZone && (now - g_lastZoneTick) > 1500) {
            g_lastZone = msg;
            g_lastZoneTick = now;
            Speak("ZONE", msg, false);
        }
    }
}

// ---------------------------------------------------------------------------
// Hook 9: In-Game Pause Overlay
// ---------------------------------------------------------------------------
static const wchar_t* __fastcall Hook_PauseOverlayFind(void* gxt, void* /*edx*/, const char* key) {
    const wchar_t* res = Gta2::Orig_GxtFind(gxt, key);
    g_lastPauseDrawTick = GetTickCount();
    if (!g_isPaused) {
        g_isPaused = true;
        AutoWalk::Stop(nullptr);
        AutoDrive::Stop(nullptr);
        AccessLog::SetBreadcrumb("mode", "paused");
        std::wstring label = Gta2::DecodeGta2Text(res);
        if (label.empty()) label = I18n::Pick(L"Pausa", L"Paused");
        Speak("PAUSE", label, true);
    }
    return res;
}

// ---------------------------------------------------------------------------
// Hook 10: Per-Frame In-Game HUD Tick (0x004CAB94 -> 0x004C6B70)
// Tracks state transitions, vehicle enter/exit, quit prompt, & ALL hotkeys.
// ---------------------------------------------------------------------------
static void __fastcall Hook_HudTick(void* zoneHud, void* /*edx*/) {
    Gta2::Orig_HudZoneUpdate(zoneHud);

    DWORD now = GetTickCount();
    I18n::SyncFromGame();

    if (g_wasInFrontend) {
        g_wasInFrontend = false;
        AudioCues::Init();
        AccessLog::SetBreadcrumb("mode", "ingame");
        AccessLog::WriteA(AccessLog::Level::Info, "STATE", "Transition -> In-Game");
        // Reset edge-trigger latches when entering gameplay
        g_keyOWasDown = g_keyVWasDown = g_keyBackWasDown = false;
        g_keyCommaWasDown = g_keyPeriodWasDown = g_keyWWasDown = g_keyDWasDown = false;
        g_keyFWasDown = g_keyCWasDown = g_keyLWasDown = false;
        g_keyAWasDown = g_keySWasDown = g_keyHWasDown = g_keyMWasDown = g_keyGWasDown = g_keyTWasDown = false;
        g_keyPgUpWasDown = g_keyPgDnWasDown = g_keyHomeWasDown = g_keyEndWasDown = false;
        g_exitAttemptCar = nullptr;
        g_wasRidingTrainStopped = false;
        g_lastBoardableTrainLead = nullptr;
    }

    // Detect leaving pause overlay
    if (g_isPaused && (now - g_lastPauseDrawTick) > 350) {
        g_isPaused = false;
        AccessLog::SetBreadcrumb("mode", "ingame");
        Speak("PAUSE", I18n::Pick(L"Reanudado", L"Resumed"), true);
    }

    void* localPlayer = Gta2::GetLocalPlayer();
    if (!localPlayer) return;

    // 1. Check Quit confirmation overlay (localPlayer + 0x78A)
    uint8_t isQuitting = reinterpret_cast<uint8_t*>(localPlayer)[0x78A];
    if (isQuitting && !g_wasQuitting) {
        g_wasQuitting = true;
        g_quitResumePendingTick = 0;
        AutoWalk::Stop(nullptr);
        AutoDrive::Stop(nullptr);
        AccessLog::SetBreadcrumb("mode", "quit_prompt");
        Speak("QUIT", I18n::Pick(
            L"\u00BFAbandonar? Intro salir, Escape cancelar",
            L"Quit? Enter to exit, Escape to cancel"), true);
    } else if (!isQuitting && g_wasQuitting) {
        g_wasQuitting = false;
        // Wait 120ms to ensure user cancelled with Escape rather than confirmed Quit into Frontend!
        g_quitResumePendingTick = now;
    }
    if (g_quitResumePendingTick != 0 && (now - g_quitResumePendingTick) >= 120) {
        g_quitResumePendingTick = 0;
        if (!Gta2::IsInFrontend()) {
            AccessLog::SetBreadcrumb("mode", "ingame");
            Speak("QUIT", I18n::Pick(L"Reanudado", L"Resumed"), true);
        }
    }

    // 2. Check Vehicle enter / exit transitions & update position breadcrumb
    void* ped = Gta2::Fn_PlayerGetPed(localPlayer);
    if (Gta2::IsPlausiblePtr(ped)) {
        if ((now - g_lastBreadcrumbTick) >= 500) {
            g_lastBreadcrumbTick = now;
            int32_t px = 0, py = 0, pz = 0;
            int16_t rot = 0;
            Gta2::GetPedPos(ped, px, py, pz);
            Gta2::GetPedRotation(ped, rot);
            char pbuf[96];
            snprintf(pbuf, sizeof(pbuf), "%.1f,%.1f,%.1f rot=%d hp=%d",
                     px * Gta2::FP_INV, py * Gta2::FP_INV, pz * Gta2::FP_INV,
                     static_cast<int>(rot), static_cast<int>(Gta2::GetPedHealth(ped)));
            AccessLog::SetBreadcrumb("pos", pbuf);
        }

        void* car = Gta2::GetPedCar(ped);
        int16_t curWeaponId = Gta2::GetPlayerWeaponId(localPlayer);
        uint8_t curWanted = Gta2::GetPedWantedLevel(ped);
        int16_t curHealth = Gta2::GetPedHealth(ped);

        if (!g_inGameInit) {
            g_inGameInit = true;
            g_lastCarPtr = car;
            g_lastWeaponId = curWeaponId;
            g_lastWantedLevel = curWanted;
            g_lastHealth = curHealth;
            g_carHalfWarned = car ? (Gta2::GetCarHealthPercent(car) <= 50) : false;
            g_carCritWarned = car ? (Gta2::GetCarHealthPercent(car) <= 25 || Gta2::IsCarSmoking(car)) : false;
            g_carFireWarned = false;
            g_lastTimerActive = false;
            g_lastTimerSec = -1;
            g_lastCounterActive = false;
            g_lastCounterVal = 0;
            if (car) {
                g_currentVehicle = Gta2::DecodeGta2Text(Gta2::Fn_CarGetName(car));
            } else {
                g_currentVehicle.clear();
            }
            // Automatically capture initial scene snapshot once when entering a map for easy debugging
            Scanner::DumpDiagnosticSnapshot();
        } else {
            // Vehicle enter/exit transition
            if (car != g_lastCarPtr) {
                g_lastCarPtr = car;
                g_exitAttemptCar = nullptr;
                g_wasRidingTrainStopped = car ? Gta2::IsTrainBoardable(car) : false;
                g_carHalfWarned = car ? (Gta2::GetCarHealthPercent(car) <= 50) : false;
                g_carCritWarned = car ? (Gta2::GetCarHealthPercent(car) <= 25 || Gta2::IsCarSmoking(car)) : false;
                g_carFireWarned = false;
                if (car) {
                    AutoWalk::Stop(nullptr);
                    std::wstring vname = Gta2::DecodeGta2Text(Gta2::Fn_CarGetName(car));
                    if (vname.empty() && Gta2::IsTrainPassengerCoach(car)) {
                        vname = I18n::Pick(L"Tren", L"Train");
                    }
                    g_currentVehicle = vname;
                    if (!vname.empty()) {
                        Speak("CAR", vname, true);
                    }
                } else {
                    AutoDrive::Stop(nullptr);
                    g_currentVehicle.clear();
                    Speak("CAR", I18n::Pick(L"A pie", L"On foot"), true);
                }
            }

            // Live Passenger Train alerts:
            // (A) Riding a train: announce the exact moment it stops at a station so player can exit!
            // (B) On foot near a station: announce when a nearby passenger train stops and is boardable!
            if (car && Gta2::IsTrainPassengerCoach(car)) {
                bool stoppedNow = Gta2::IsTrainBoardable(car);
                if (stoppedNow && !g_wasRidingTrainStopped) {
                    AudioCues::Play(AudioCues::Cue::TrainArrived, 0.0f, 0.95f);
                    std::wstring msg = I18n::Pick(L"Tren detenido, puedes bajar", L"Train stopped, you can exit");
                    if (!g_currentZone.empty()) {
                        msg += L", ";
                        msg += g_currentZone;
                    }
                    Speak("TRAIN", msg, true);
                }
                g_wasRidingTrainStopped = stoppedNow;
            } else if (!car && !g_isPaused && curHealth > 0 && (now - g_lastTrainPollTick) >= 250) {
                g_lastTrainPollTick = now;
                void* carMgr = Gta2::GetCarManager();
                if (Gta2::IsPlausiblePtr(carMgr)) {
                    int32_t px = 0, py = 0, pz = 0;
                    Gta2::GetPedPos(ped, px, py, pz);
                    double pxd = px * Gta2::FP_INV;
                    double pyd = py * Gta2::FP_INV;
                    int pedZ = pz >> 14;
                    void* bestLead = nullptr;
                    double bestDist = 14.0;
                    double bestDx = 0.0, bestDy = 0.0;

                    void* oc = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(carMgr) + 0x04);
                    int guard = 0;
                    while (Gta2::IsPlausiblePtr(oc) && guard++ < 512) {
                        if (Gta2::IsTrainBoardable(oc)) {
                            int32_t tx = 0, ty = 0, tz = 0; int16_t trot = 0;
                            if (Gta2::GetCarPosAndRot(oc, tx, ty, tz, trot) &&
                                std::abs((tz >> 14) - pedZ) <= 1) {
                                double dx = tx * Gta2::FP_INV - pxd;
                                double dy = ty * Gta2::FP_INV - pyd;
                                double d = std::sqrt(dx * dx + dy * dy);
                                if (d < bestDist) {
                                    bestDist = d;
                                    bestDx = dx;
                                    bestDy = dy;
                                    bestLead = Gta2::GetTrainLeadCar(oc);
                                    if (!bestLead) bestLead = oc;
                                }
                            }
                        }
                        oc = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(oc) + 0x4C);
                    }
                    if (bestLead != nullptr) {
                        if (bestLead != g_lastBoardableTrainLead || (now - g_lastBoardableTrainTick) >= 12000) {
                            g_lastBoardableTrainLead = bestLead;
                            g_lastBoardableTrainTick = now;
                            AudioCues::Play(AudioCues::Cue::TrainArrived, 0.0f, 0.95f);
                            wchar_t tbuf[128];
                            const wchar_t* dir = Gta2::GetCardinalDirection(bestDx, bestDy);
                            swprintf_s(tbuf,
                                I18n::Pick(L"Tren detenido, abordable, %.1f %s", L"Train stopped, boardable, %.1f %s"),
                                bestDist, dir);
                            Speak("TRAIN", tbuf, true);
                        }
                    } else if (g_lastBoardableTrainLead != nullptr && (now - g_lastBoardableTrainTick) >= 3500) {
                        // Train departed or player walked away -> re-arm notification
                        g_lastBoardableTrainLead = nullptr;
                    }
                }
            }

            // Automatic progressive vehicle damage warnings (50%, critical/smoking, burning!)
            if (car && !Gta2::IsTrainPassengerCoach(car)) {
                int carHp = Gta2::GetCarHealthPercent(car);
                if (!g_carFireWarned && Gta2::IsCarBurningOrWrecked(car)) {
                    g_carFireWarned = true;
                    g_carCritWarned = true;
                    g_carHalfWarned = true;
                    AutoDrive::Stop(nullptr);
                    Speak("CAR_ALERT", I18n::Pick(L"\u00A1Coche ardiendo, sal!", L"Car on fire, get out!"), true);
                } else if (!g_carCritWarned && (carHp <= 25 || Gta2::IsCarSmoking(car))) {
                    g_carCritWarned = true;
                    g_carHalfWarned = true;
                    Speak("CAR_ALERT", I18n::Pick(L"Coche muy da\u00F1ado", L"Car critically damaged"), true);
                } else if (!g_carHalfWarned && carHp <= 50) {
                    g_carHalfWarned = true;
                    Speak("CAR_ALERT", I18n::Pick(L"Coche al 50%", L"Car at 50%"), false);
                } else if (carHp >= 90 && !Gta2::IsCarSmoking(car) && !Gta2::IsCarBurningOrWrecked(car)) {
                    // Car repaired at Pay 'n' Spray / garage -> re-arm warnings
                    g_carHalfWarned = false;
                    g_carCritWarned = false;
                    g_carFireWarned = false;
                }
            }

            // Automatic HUD mission timer milestones & mission counter changes
            Gta2::HudTimerInfo hti = Gta2::ReadHudTimersAndCounters();
            if (hti.hasTimer) {
                if (!g_lastTimerActive) {
                    g_lastTimerActive = true;
                    g_lastTimerSec = hti.timerSeconds;
                    if (hti.timerSeconds > 0 && hti.timerSeconds <= 600) {
                        Speak("TIMER", FormatTimerConcise(hti.timerSeconds), false);
                    }
                } else if (hti.timerSeconds < g_lastTimerSec) {
                    static const int32_t kMilestones[] = { 60, 30, 15, 10, 5 };
                    for (int32_t m : kMilestones) {
                        if (g_lastTimerSec > m && hti.timerSeconds <= m) {
                            Speak("TIMER", FormatTimerConcise(m), true);
                            break;
                        }
                    }
                    g_lastTimerSec = hti.timerSeconds;
                } else if (hti.timerSeconds > g_lastTimerSec + 2) {
                    // Timer was extended or reset by mission script
                    g_lastTimerSec = hti.timerSeconds;
                }
            } else {
                g_lastTimerActive = false;
                g_lastTimerSec = -1;
            }

            if (hti.hasCounter) {
                if (!g_lastCounterActive) {
                    g_lastCounterActive = true;
                    g_lastCounterVal = hti.counterValue;
                } else if (hti.counterValue != g_lastCounterVal && (now - g_lastCounterSpeakTick) >= 700) {
                    g_lastCounterVal = hti.counterValue;
                    g_lastCounterSpeakTick = now;
                    wchar_t cbuf[32];
                    swprintf_s(cbuf, L"%d", static_cast<int>(hti.counterValue));
                    Speak("COUNTER", cbuf, false);
                }
            } else {
                g_lastCounterActive = false;
            }

            // Automatic weapon change announcement (name + ammo, concise!)
            if (curWeaponId != g_lastWeaponId) {
                g_lastWeaponId = curWeaponId;
                std::wstring wname = Gta2::GetWeaponName(curWeaponId);
                if (curWeaponId < 0) {
                    Speak("WEAPON", wname, true);
                } else {
                    uint8_t ammo = Gta2::GetPlayerWeaponDisplayAmmo(localPlayer, curWeaponId);
                    if (ammo == 0xFF) {
                        Speak("WEAPON", wname, true);
                    } else {
                        wchar_t wbuf[128];
                        swprintf_s(wbuf, L"%s, %u", wname.c_str(), static_cast<unsigned>(ammo));
                        Speak("WEAPON", wbuf, true);
                    }
                }
            }

            // Automatic wanted level change announcement
            if (curWanted != g_lastWantedLevel) {
                g_lastWantedLevel = curWanted;
                if (curWanted == 0) {
                    Speak("WANTED", I18n::Pick(L"Sin b\u00FAsqueda", L"Not wanted"), true);
                } else {
                    wchar_t sbuf[32];
                    swprintf_s(sbuf, I18n::Pick(L"B\u00FAsqueda %u", L"Wanted %u"), static_cast<unsigned>(curWanted));
                    Speak("WANTED", sbuf, true);
                }
            }

            // Automatic low-health warning when dropping below 30
            if (curHealth > 0 && curHealth < 30 && g_lastHealth >= 30 && (now - g_lastLowHealthTick) > 4000) {
                g_lastLowHealthTick = now;
                Speak("HEALTH", I18n::Pick(L"Salud baja", L"Low health"), true);
            }
            g_lastHealth = curHealth;

            // Continuous compass heading announcements (debounced to prevent rapid spin spam,
            // and automatically silenced while Auto-Aim is actively tracking a combat target!)
            if (!g_isPaused && !g_wasQuitting && curHealth > 0) {
                int16_t curRot = 0;
                if (Gta2::GetPedRotation(ped, curRot)) {
                    double compass = NavCommon::SpriteRotToCompass(curRot);
                    int oct = Gta2::CompassDegToOctant(compass);
                    if (g_compassOctant < 0 || AutoAim::IsActivelyTracking()) {
                        g_compassOctant = oct;
                        g_compassPendingOctant = -1;
                    } else if (oct == g_compassOctant) {
                        g_compassPendingOctant = -1;
                    } else {
                        double prevCenter = static_cast<double>(g_compassOctant) * 45.0;
                        if (std::fabs(NavCommon::WrapDeg180(compass - prevCenter)) >= 27.5) {
                            if (g_compassPendingOctant != oct) {
                                g_compassPendingOctant = oct;
                                g_compassPendingSinceTick = now;
                            } else if ((now - g_compassPendingSinceTick) >= 200 &&
                                       (now - g_lastCompassSpeakTick) >= 320) {
                                g_compassOctant = oct;
                                g_compassPendingOctant = -1;
                                g_lastCompassSpeakTick = now;
                                bool autoPilot = AutoWalk::IsActive() || AutoDrive::IsActive();
                                bool canInterrupt = !autoPilot || ((now - g_lastNonCompassSpeechTick) >= 1800);
                                Speak("COMPASS", Gta2::GetOctantName(oct), canInterrupt);
                            }
                        }
                    }
                }
            } else if (curHealth <= 0) {
                g_compassOctant = -1;
                g_compassPendingOctant = -1;
            }
        }
        // Log mission arrow appear / recycle / clear transitions for diagnostics (zero spam)
        Scanner::PollMissionArrowDiagnostics();
    }

    // 3. Hotkeys (only when focused and not in quit dialog)
    if (g_wasQuitting || !IsGameWindowFocused()) return;

    bool shiftDown = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
    bool ctrlDown  = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
    bool altDown   = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;

    // Buffer navigation & silence work even while paused so players can review mission instructions calmly!
    // PageUp / Shift + PageUp: Older message / Previous buffer category
    bool pgUpDown = (GetAsyncKeyState(VK_PRIOR) & 0x8000) != 0;
    if (pgUpDown && !g_keyPgUpWasDown && !ctrlDown && !altDown) {
        if (shiftDown) {
            Speak("BUFFER", Buffers::CycleCategory(-1), true);
        } else {
            Speak("BUFFER", Buffers::MovePrev(), true);
        }
    }
    g_keyPgUpWasDown = pgUpDown;

    // PageDown / Shift + PageDown: Newer message / Next buffer category
    bool pgDnDown = (GetAsyncKeyState(VK_NEXT) & 0x8000) != 0;
    if (pgDnDown && !g_keyPgDnWasDown && !ctrlDown && !altDown) {
        if (shiftDown) {
            Speak("BUFFER", Buffers::CycleCategory(+1), true);
        } else {
            Speak("BUFFER", Buffers::MoveNext(), true);
        }
    }
    g_keyPgDnWasDown = pgDnDown;

    // Home: Jump to oldest message in active buffer category
    bool homeDown = (GetAsyncKeyState(VK_HOME) & 0x8000) != 0;
    if (homeDown && !g_keyHomeWasDown && !shiftDown && !ctrlDown && !altDown) {
        Speak("BUFFER", Buffers::MoveHome(), true);
    }
    g_keyHomeWasDown = homeDown;

    // End: Jump to newest message in active buffer category
    bool endDown = (GetAsyncKeyState(VK_END) & 0x8000) != 0;
    if (endDown && !g_keyEndWasDown && !shiftDown && !ctrlDown && !altDown) {
        Speak("BUFFER", Buffers::MoveEnd(), true);
    }
    g_keyEndWasDown = endDown;

    // Backspace: Silence Tolk immediately
    bool backDown = (GetAsyncKeyState(VK_BACK) & 0x8000) != 0;
    if (backDown && !g_keyBackWasDown) {
        if (g_tolkReady && pTolk_Silence) pTolk_Silence();
    }
    g_keyBackWasDown = backDown;

    // Shift + 'L': Toggle Spanish / English localization on the fly (works even while paused!)
    bool lDown = (GetAsyncKeyState('L') & 0x8000) != 0;
    if (lDown && !g_keyLWasDown && shiftDown && !ctrlDown && !altDown) {
        Speak("LANG", I18n::ToggleLanguage(), true);
    }
    g_keyLWasDown = lDown;

    // Gameplay hotkeys below are disabled while paused
    if (g_isPaused) return;

    // ',' (VK_OEM_COMMA): Cycle previous object; Shift + ',' : Cycle previous category
    bool commaDown = (GetAsyncKeyState(VK_OEM_COMMA) & 0x8000) != 0;
    if (commaDown && !g_keyCommaWasDown && !ctrlDown && !altDown) {
        if (shiftDown) {
            Speak("SCAN", Scanner::CycleCategory(-1), true);
        } else {
            Speak("SCAN", Scanner::CycleObject(-1), true);
            Scanner::SceneTarget sel;
            if (Scanner::GetExplicitSelectedTarget(sel)) {
                AutoAim::AimAtSelectedNow(localPlayer, sel);
            }
        }
    }
    g_keyCommaWasDown = commaDown;

    // '.' (VK_OEM_PERIOD): Cycle next object; Shift + '.' : Cycle next category
    bool periodDown = (GetAsyncKeyState(VK_OEM_PERIOD) & 0x8000) != 0;
    if (periodDown && !g_keyPeriodWasDown && !ctrlDown && !altDown) {
        if (shiftDown) {
            Speak("SCAN", Scanner::CycleCategory(+1), true);
        } else {
            Speak("SCAN", Scanner::CycleObject(+1), true);
            Scanner::SceneTarget sel;
            if (Scanner::GetExplicitSelectedTarget(sel)) {
                AutoAim::AimAtSelectedNow(localPlayer, sel);
            }
        }
    }
    g_keyPeriodWasDown = periodDown;

    // 'W': Toggle adaptive Auto-Walk (on foot) OR Auto-Drive (inside vehicle) towards selected object
    // 'Shift + W': Cycle Auto-Drive profile (Normal/Fast/Follow) in vehicle, OR Auto-Walk profile (Normal/Fast) on foot
    bool wDown = (GetAsyncKeyState('W') & 0x8000) != 0;
    if (wDown && !g_keyWWasDown && !ctrlDown && !altDown) {
        bool inCar = Gta2::IsPlausiblePtr(ped) && (Gta2::GetPedCar(ped) != nullptr);
        if (shiftDown) {
            if (inCar) {
                Speak("AUTODRIVE_PROF", AutoDrive::CycleProfile(), true);
            } else {
                Speak("AUTOWALK_PROF", AutoWalk::CycleProfile(), true);
            }
        } else if (AutoDrive::IsActive()) {
            AutoDrive::Stop(I18n::Pick(L"Detenido", L"Stopped"));
        } else if (AutoWalk::IsActive()) {
            AutoWalk::Stop(I18n::Pick(L"Detenido", L"Stopped"));
        } else if (inCar) {
            AutoDrive::Toggle();
        } else {
            AutoWalk::Toggle();
        }
    }
    g_keyWWasDown = wDown;

    // 'O': Smart mission objective button (lock active mission objective or report live distance & direction)
    // 'Shift + O': Cycle to the next simultaneous active mission objective
    bool oDown = (GetAsyncKeyState('O') & 0x8000) != 0;
    if (oDown && !g_keyOWasDown && !ctrlDown && !altDown) {
        Scanner::SceneTarget pilotTarget;
        bool hasPilotTarget = AutoDrive::GetActiveTarget(pilotTarget) || AutoWalk::GetActiveTarget(pilotTarget);
        Scanner::ObjectiveQueryResult res = Scanner::QueryOrLockObjective(shiftDown, hasPilotTarget ? &pilotTarget : nullptr);
        Speak("OBJECTIVE", res.speech, true);
        if (res.lockedNewTarget) {
            if (AutoDrive::IsActive()) {
                AutoDrive::Retarget(res.target);
            } else if (AutoWalk::IsActive()) {
                AutoWalk::Retarget(res.target);
            }
        }
    }
    g_keyOWasDown = oDown;

    // 'A': Read current weapon ammo (concise!)
    bool aDown = (GetAsyncKeyState('A') & 0x8000) != 0;
    if (aDown && !g_keyAWasDown && !shiftDown && !ctrlDown && !altDown) {
        int16_t wid = Gta2::GetPlayerWeaponId(localPlayer);
        if (wid < 0) {
            Speak("AMMO", I18n::Pick(L"Sin arma", L"No weapon"), true);
        } else {
            uint8_t ammo = Gta2::GetPlayerWeaponDisplayAmmo(localPlayer, wid);
            if (ammo == 0xFF) {
                Speak("AMMO", I18n::Pick(L"Infinita", L"Infinite"), true);
            } else {
                wchar_t abuf[32];
                swprintf_s(abuf, L"%u", static_cast<unsigned>(ammo));
                Speak("AMMO", abuf, true);
            }
        }
    }
    g_keyAWasDown = aDown;

    // 'S': Read wanted level (0..6)
    bool sDown = (GetAsyncKeyState('S') & 0x8000) != 0;
    if (sDown && !g_keySWasDown && !shiftDown && !ctrlDown && !altDown) {
        uint8_t wanted = Gta2::IsPlausiblePtr(ped) ? Gta2::GetPedWantedLevel(ped) : 0;
        if (wanted == 0) {
            Speak("Q_WANTED", I18n::Pick(L"Sin b\u00FAsqueda", L"Not wanted"), true);
        } else {
            wchar_t sbuf[32];
            swprintf_s(sbuf, I18n::Pick(L"B\u00FAsqueda %u", L"Wanted %u"), static_cast<unsigned>(wanted));
            Speak("Q_WANTED", sbuf, true);
        }
    }
    g_keySWasDown = sDown;

    // 'H': Read health, armor & vehicle integrity (concise!)
    bool hDown = (GetAsyncKeyState('H') & 0x8000) != 0;
    if (hDown && !g_keyHWasDown && !shiftDown && !ctrlDown && !altDown) {
        int16_t hp = Gta2::IsPlausiblePtr(ped) ? Gta2::GetPedHealth(ped) : 0;
        uint16_t armor = Gta2::GetPlayerArmor(localPlayer);
        void* car = Gta2::IsPlausiblePtr(ped) ? Gta2::GetPedCar(ped) : nullptr;
        wchar_t hbuf[96];
        if (armor > 0) {
            swprintf_s(hbuf, I18n::Pick(L"Salud %d, blindaje %u", L"Health %d, armor %u"),
                       static_cast<int>(hp), static_cast<unsigned>(armor));
        } else {
            swprintf_s(hbuf, I18n::Pick(L"Salud %d", L"Health %d"), static_cast<int>(hp));
        }
        std::wstring msg(hbuf);
        if (car) {
            wchar_t cbuf[32];
            swprintf_s(cbuf, I18n::Pick(L", coche %d%%", L", car %d%%"), Gta2::GetCarHealthPercent(car));
            msg += cbuf;
        }
        Speak("Q_HEALTH", msg, true);
    }
    g_keyHWasDown = hDown;

    // 'T': Read active mission timer & counter (concise!)
    bool tDown = (GetAsyncKeyState('T') & 0x8000) != 0;
    if (tDown && !g_keyTWasDown && !shiftDown && !ctrlDown && !altDown) {
        Gta2::HudTimerInfo hti = Gta2::ReadHudTimersAndCounters();
        std::wstring msg;
        if (hti.hasTimer) {
            msg = FormatTimerConcise(hti.timerSeconds);
        }
        if (hti.hasCounter) {
            for (int i = 0; i < hti.counterCount; ++i) {
                wchar_t cbuf[32];
                swprintf_s(cbuf, L"%d", static_cast<int>(hti.allCounters[i]));
                if (!msg.empty()) msg += L", ";
                msg += I18n::Pick(L"contador ", L"counter ");
                msg += cbuf;
            }
        }
        if (msg.empty()) {
            Speak("Q_TIMER", I18n::Pick(L"Sin tiempo", L"No timer"), true);
        } else {
            Speak("Q_TIMER", msg, true);
        }
    }
    g_keyTWasDown = tDown;

    // 'M': Read money, multiplier & lives (concise!)
    bool mDown = (GetAsyncKeyState('M') & 0x8000) != 0;
    if (mDown && !g_keyMWasDown && !shiftDown && !ctrlDown && !altDown) {
        uint32_t money = Gta2::GetPlayerMoney(localPlayer);
        uint32_t mult  = Gta2::GetPlayerMultiplier(localPlayer);
        uint32_t lives = Gta2::GetPlayerLives(localPlayer);
        wchar_t mbuf[96];
        const wchar_t* lifeWord = (lives == 1)
            ? I18n::Pick(L"vida", L"life")
            : I18n::Pick(L"vidas", L"lives");
        swprintf_s(mbuf, L"$%lu, x%lu, %lu %s",
                   static_cast<unsigned long>(money),
                   static_cast<unsigned long>(mult),
                   static_cast<unsigned long>(lives),
                   lifeWord);
        Speak("MONEY", mbuf, true);
    }
    g_keyMWasDown = mDown;

    // 'G': Read active gang respect levels (concise!)
    bool gDown = (GetAsyncKeyState('G') & 0x8000) != 0;
    if (gDown && !g_keyGWasDown && !shiftDown && !ctrlDown && !altDown) {
        void* gangMgr = Gta2::GetGangManager();
        uint8_t pid = Gta2::Fn_PlayerGetId(localPlayer);
        std::wstring out;
        if (Gta2::IsPlausiblePtr(gangMgr)) {
            uint8_t* base = reinterpret_cast<uint8_t*>(gangMgr);
            for (int i = 0; i < 10; ++i) {
                uint8_t* gang = base + i * 0x144;
                if (gang[0] == 0) continue;
                uint8_t iconId = gang[0x138];
                const wchar_t* gname = Gta2::GetGangName(iconId);
                if (!gname) continue;
                int8_t raw = *reinterpret_cast<int8_t*>(gang + 0x11C + pid);
                int bars = static_cast<int>(raw) / 20;
                if (!out.empty()) out += L", ";
                wchar_t gbuf[64];
                if (bars > 0)      swprintf_s(gbuf, L"%s +%d", gname, bars);
                else               swprintf_s(gbuf, L"%s %d", gname, bars);
                out += gbuf;
            }
        }
        Speak("GANG", out.empty() ? I18n::Pick(L"Sin bandas", L"No gangs") : out, true);
    }
    g_keyGWasDown = gDown;

    // 'D': Toggle Auto-Drive Run-Over (Atropellar) mode on a crushable target while in vehicle
    // Shift + 'D': Save full scene diagnostic snapshot to gta2_access.log
    bool dDown = (GetAsyncKeyState('D') & 0x8000) != 0;
    if (dDown && !g_keyDWasDown && !ctrlDown && !altDown) {
        if (shiftDown) {
            Scanner::DumpDiagnosticSnapshot();
            Speak("DEBUG", I18n::Pick(L"Instant\u00E1nea guardada", L"Snapshot saved"), true);
        } else if (Gta2::IsPlausiblePtr(ped) && Gta2::GetPedCar(ped) != nullptr) {
            AutoDrive::ToggleRunOver();
        }
    }
    g_keyDWasDown = dDown;

    // 'F': Toggle continuous Auto-Aim (on foot & vehicle weapons/turrets)
    // Shift + 'F': Cycle Auto-Aim target filter (Enemigos / Objetivo fijado / Todos)
    bool fDown = (GetAsyncKeyState('F') & 0x8000) != 0;
    if (fDown && !g_keyFWasDown && !ctrlDown && !altDown) {
        AudioCues::Init();
        if (shiftDown) {
            Speak("AUTOAIM_FILT", AutoAim::CycleFilter(), true);
        } else {
            Speak("AUTOAIM", AutoAim::Toggle(), true);
        }
    }
    g_keyFWasDown = fDown;

    // Shift + 'C': Toggle stereo combat/navigation audio cues
    bool cDown = (GetAsyncKeyState('C') & 0x8000) != 0;
    if (cDown && !g_keyCWasDown && shiftDown && !ctrlDown && !altDown) {
        AudioCues::Init();
        Speak("AUDIO", AudioCues::ToggleEnabled(), true);
    }
    g_keyCWasDown = cDown;

    // 'V': Concise status (vehicle/on-foot, zone, coordinates, autowalk/autodrive/autoaim)
    bool vDown = (GetAsyncKeyState('V') & 0x8000) != 0;
    if (vDown && !g_keyVWasDown && !shiftDown && !ctrlDown && !altDown) {
        std::wstring status = !g_currentVehicle.empty() ? g_currentVehicle : I18n::Pick(L"A pie", L"On foot");
        if (!g_currentZone.empty()) {
            status += L", " + g_currentZone;
        }
        if (Gta2::IsPlausiblePtr(ped)) {
            int32_t px = 0, py = 0, pz = 0;
            Gta2::GetPedPos(ped, px, py, pz);
            wchar_t posStr[64];
            swprintf_s(posStr, L", %d %d", px >> 14, py >> 14);
            status += posStr;
        }
        if (AutoDrive::IsActive()) {
            if (AutoDrive::IsRunOverActive()) {
                status += I18n::Pick(L", atropellando", L", running over");
            } else {
                auto prof = AutoDrive::GetProfile();
                if (prof == AutoDrive::Profile::Fast)        status += I18n::Pick(L", conduciendo r\u00E1pido", L", driving fast");
                else if (prof == AutoDrive::Profile::Follow) status += I18n::Pick(L", siguiendo", L", following");
                else                                         status += I18n::Pick(L", conduciendo", L", driving");
            }
        } else if (AutoWalk::IsActive()) {
            if (AutoWalk::GetProfile() == AutoWalk::Profile::Fast) status += I18n::Pick(L", caminando r\u00E1pido", L", walking fast");
            else                                                   status += I18n::Pick(L", caminando", L", walking");
        }
        if (AutoAim::IsEnabled()) {
            status += I18n::Pick(L", autoapuntado", L", auto-aim");
        }
        Speak("STATUS", status, true);
    }
    g_keyVWasDown = vDown;
}

// ---------------------------------------------------------------------------
// Hook 11: Player::ProcessControls (0x00462812 -> 0x004A4930)
// Injects adaptive Auto-Walk / Auto-Drive steering & movement bits, applies
// continuous Auto-Aim, tracks global HitMarkers, and detects blocked car doors!
// ---------------------------------------------------------------------------
static void __fastcall Hook_PlayerControls(void* localPlayer, void* /*edx*/, uint32_t controlBits) {
    uint32_t finalBits = controlBits;
    bool adActive = AutoDrive::IsActive();
    bool awActive = AutoWalk::IsActive();
    if (adActive) {
        finalBits = AutoDrive::ProcessControls(localPlayer, controlBits);
        adActive = AutoDrive::IsActive();
    } else if (awActive) {
        finalBits = AutoWalk::ProcessControls(localPlayer, controlBits);
        awActive = AutoWalk::IsActive();
    }

    // Global HitMarker & KillConfirm feedback (works whether Auto-Aim is ON or OFF!)
    AutoAim::TickCombatFeedback(localPlayer, finalBits);

    if (AutoAim::IsEnabled()) {
        finalBits = AutoAim::ProcessControls(localPlayer, finalBits, awActive, adActive);
    }

    // Car Doors Blocked & Moving-Train exit alerts:
    // If player presses Enter inside a stopped car and still cannot exit after 320ms,
    // immediately tell them their doors are blocked by walls/obstacles (e.g., Car Shop tunnels)!
    void* ped = localPlayer ? Gta2::Fn_PlayerGetPed(localPlayer) : nullptr;
    void* car = Gta2::IsPlausiblePtr(ped) ? Gta2::GetPedCar(ped) : nullptr;
    bool enterDown = (finalBits & Gta2::CTRL_ENTER_CAR) != 0;
    bool freshEnter = enterDown && !g_prevEnterCarDown;
    g_prevEnterCarDown = enterDown;
    DWORD now = GetTickCount();

    if (car && Gta2::GetPedHealth(ped) > 0) {
        if (freshEnter) {
            if (Gta2::IsTrainPassengerCoach(car)) {
                if (!Gta2::IsTrainBoardable(car) && (now - g_lastDoorBlockedTick) >= 1800) {
                    g_lastDoorBlockedTick = now;
                    AudioCues::Play(AudioCues::Cue::TargetBlocked, 0.0f, 0.90f);
                    Speak("TRAIN", I18n::Pick(
                        L"Tren en movimiento, espera la estaci\u00F3n",
                        L"Train moving, wait for the station"), true);
                }
            } else if (Gta2::GetCarSpeedFixed(car) <= 1500) {
                g_exitAttemptCar = car;
                g_exitAttemptTick = now;
            }
        } else if (g_exitAttemptCar == car && (now - g_exitAttemptTick) >= 320) {
            g_exitAttemptCar = nullptr;
            if (!Gta2::IsTrainPassengerCoach(car) &&
                Gta2::GetCarSpeedFixed(car) <= 1500 &&
                (now - g_lastDoorBlockedTick) >= 1800) {
                g_lastDoorBlockedTick = now;
                AudioCues::Play(AudioCues::Cue::TargetBlocked, 0.0f, 1.0f);
                Speak("CAR_ALERT", I18n::Pick(
                    L"Puertas bloqueadas, avanza o retrocede",
                    L"Doors blocked, move forward or back"), true);
            }
        } else if (g_exitAttemptCar != nullptr && g_exitAttemptCar != car) {
            g_exitAttemptCar = nullptr;
        }
    } else {
        g_exitAttemptCar = nullptr;
    }

    Gta2::Orig_PlayerControls(localPlayer, finalBits);
}

// ---------------------------------------------------------------------------
// Safe rel32 Call-Site Patcher (verifies opcode 0xE8 & exact expected target)
// ---------------------------------------------------------------------------
static bool PatchCallSite(const char* name, uintptr_t callAddr, uintptr_t expectedTarget, void* hookFn) {
    uint8_t* ptr = reinterpret_cast<uint8_t*>(callAddr);
    if (ptr[0] != 0xE8) {
        AccessLog::FormatA(AccessLog::Level::Error, "HOOKS", "FAIL %s at 0x%08X: expected 0xE8, got 0x%02X",
                           name, static_cast<unsigned>(callAddr), ptr[0]);
        return false;
    }
    int32_t oldRel = *reinterpret_cast<int32_t*>(ptr + 1);
    uintptr_t actualTarget = callAddr + 5 + static_cast<uintptr_t>(oldRel);
    if (actualTarget != expectedTarget) {
        AccessLog::FormatA(AccessLog::Level::Error, "HOOKS", "FAIL %s at 0x%08X: expected target 0x%08X, got 0x%08X",
                           name, static_cast<unsigned>(callAddr),
                           static_cast<unsigned>(expectedTarget), static_cast<unsigned>(actualTarget));
        return false;
    }

    DWORD oldProt = 0;
    if (!VirtualProtect(ptr, 5, PAGE_EXECUTE_READWRITE, &oldProt)) {
        AccessLog::FormatA(AccessLog::Level::Error, "HOOKS", "FAIL %s VirtualProtect error=%lu", name, GetLastError());
        return false;
    }
    int32_t newRel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(hookFn) - (callAddr + 5));
    *reinterpret_cast<int32_t*>(ptr + 1) = newRel;
    VirtualProtect(ptr, 5, oldProt, &oldProt);
    FlushInstructionCache(GetCurrentProcess(), ptr, 5);
    AccessLog::FormatA(AccessLog::Level::Debug, "HOOKS", "OK   %s (0x%08X -> 0x%08X)",
                       name, static_cast<unsigned>(callAddr), static_cast<unsigned>(expectedTarget));
    return true;
}

static bool IsTargetGta2Exe() {
    char exePath[MAX_PATH] = {};
    DWORD len = GetModuleFileNameA(nullptr, exePath, MAX_PATH);
    if (len < 8) return false;
    const char* tail = exePath + len - 8;
    return _stricmp(tail, "gta2.exe") == 0;
}

static void InstallHooks() {
    if (!IsTargetGta2Exe()) return;

    AccessLog::Init();
    I18n::Init();
    AutoWalk::SetSpeakCallback(&Speak);
    AutoDrive::SetSpeakCallback(&Speak);
    AutoAim::SetSpeakCallback(&Speak);

    int okCount = 0;
    okCount += PatchCallSite("FrontendTick",     0x004D1557, 0x0045A320, reinterpret_cast<void*>(&Hook_FrontendTick)) ? 1 : 0;
    okCount += PatchCallSite("HudBriefWrap1",    0x004C64E2, 0x004C2450, reinterpret_cast<void*>(&Hook_HudBriefWrap)) ? 1 : 0;
    okCount += PatchCallSite("HudBriefWrap2",    0x004C6596, 0x004C2450, reinterpret_cast<void*>(&Hook_HudBriefWrap)) ? 1 : 0;
    okCount += PatchCallSite("HudBriefWrap3",    0x004C661B, 0x004C2450, reinterpret_cast<void*>(&Hook_HudBriefWrap)) ? 1 : 0;
    okCount += PatchCallSite("HudBigMessage",    0x004C609D, 0x004C5FE0, reinterpret_cast<void*>(&Hook_HudBigMessage)) ? 1 : 0;
    okCount += PatchCallSite("HudPickup",        0x004C6A31, 0x004C69D0, reinterpret_cast<void*>(&Hook_HudPickup)) ? 1 : 0;
    okCount += PatchCallSite("HudTicker",        0x004C6A99, 0x004C6A60, reinterpret_cast<void*>(&Hook_HudTicker)) ? 1 : 0;
    okCount += PatchCallSite("HudZoneName",      0x004C6B48, 0x004C6AD0, reinterpret_cast<void*>(&Hook_HudZoneName)) ? 1 : 0;
    okCount += PatchCallSite("PauseOverlayFind", 0x004CA090, 0x004C23A0, reinterpret_cast<void*>(&Hook_PauseOverlayFind)) ? 1 : 0;
    okCount += PatchCallSite("HudTick",          0x004CAB94, 0x004C6B70, reinterpret_cast<void*>(&Hook_HudTick)) ? 1 : 0;
    okCount += PatchCallSite("PlayerControls",   0x00462812, 0x004A4930, reinterpret_cast<void*>(&Hook_PlayerControls)) ? 1 : 0;

    AccessLog::FormatA(AccessLog::Level::Info, "HOOKS", "GTA2 Access Mod v2 installed (%d/11 hooks active)", okCount);
}

BOOL WINAPI DllMain(HINSTANCE hInst, DWORD reason, LPVOID reserved) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hInst);
        InstallHooks();
    } else if (reason == DLL_PROCESS_DETACH) {
        // Always flush & write the session summary FIRST; only unload Tolk on explicit FreeLibrary
        // (calling COM/Tolk teardown under Loader Lock during process termination can stall/abort).
        AccessLog::Shutdown();
        if (reserved == nullptr) {
            AudioCues::Shutdown();
            if (g_tolkReady && pTolk_Unload) {
                pTolk_Unload();
            }
        }
    }
    return TRUE;
}
