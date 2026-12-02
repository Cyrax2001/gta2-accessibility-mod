#include "i18n.h"
#include "logger.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <atomic>

namespace I18n {

namespace {

std::atomic<uint8_t> g_lang{static_cast<uint8_t>(Lang::Es)};
bool g_manualOverride = false;
char g_lastGameLangChar = 0;

Lang LangFromGta2Char(char c) {
    if (c == 's' || c == 'S') return Lang::Es;
    if (c == 'e' || c == 'E' || c == 'f' || c == 'F' ||
        c == 'g' || c == 'G' || c == 'i' || c == 'I' ||
        c == 'j' || c == 'J') {
        return Lang::En;
    }
    return Lang::Es;
}

bool ReadRegistryLanguageChar(char& outChar) {
    HKEY hKey = nullptr;
    if (RegOpenKeyExA(HKEY_CURRENT_USER, "Software\\DMA Design Ltd\\GTA2\\Option", 0, KEY_READ, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    char buf[32] = {};
    DWORD sz = sizeof(buf) - 1;
    DWORD type = 0;
    bool ok = (RegQueryValueExA(hKey, "language", nullptr, &type, reinterpret_cast<LPBYTE>(buf), &sz) == ERROR_SUCCESS) &&
              (type == REG_SZ) && (buf[0] != '\0');
    RegCloseKey(hKey);
    if (ok) {
        outChar = buf[0];
        return true;
    }
    return false;
}

} // namespace

void Init() {
    g_manualOverride = false;
    g_lastGameLangChar = 0;

    char regCh = 0;
    if (ReadRegistryLanguageChar(regCh)) {
        Lang l = LangFromGta2Char(regCh);
        g_lang.store(static_cast<uint8_t>(l), std::memory_order_relaxed);
        g_lastGameLangChar = regCh;
        AccessLog::FormatA(AccessLog::Level::Info, "LANG",
            "Auto-detected language from GTA2 registry ('%c') -> %s",
            regCh, (l == Lang::En) ? "EN" : "ES");
    }
    SyncFromGame();
}

void SyncFromGame() {
    if (g_manualOverride) return;
    // Verified in gta2.exe 0x004C2670: 0x005E9808 stores active GXT language char ('e','s','f','g','i','j')
    char gameCh = *reinterpret_cast<const char*>(0x005E9808);
    if (gameCh == '\0' || gameCh == g_lastGameLangChar) return;
    if (gameCh == 'e' || gameCh == 's' || gameCh == 'f' || gameCh == 'g' || gameCh == 'i' || gameCh == 'j' ||
        gameCh == 'E' || gameCh == 'S' || gameCh == 'F' || gameCh == 'G' || gameCh == 'I' || gameCh == 'J') {
        g_lastGameLangChar = gameCh;
        Lang l = LangFromGta2Char(gameCh);
        g_lang.store(static_cast<uint8_t>(l), std::memory_order_relaxed);
        AccessLog::FormatA(AccessLog::Level::Info, "LANG",
            "Synced language from GTA2 runtime ('%c') -> %s",
            gameCh, (l == Lang::En) ? "EN" : "ES");
    }
}

Lang GetLang() {
    return static_cast<Lang>(g_lang.load(std::memory_order_relaxed));
}

bool IsEnglish() {
    return GetLang() == Lang::En;
}

const wchar_t* ToggleLanguage() {
    g_manualOverride = true;
    Lang next = IsEnglish() ? Lang::Es : Lang::En;
    g_lang.store(static_cast<uint8_t>(next), std::memory_order_relaxed);
    AccessLog::FormatA(AccessLog::Level::Info, "LANG",
        "Language switched manually -> %s", (next == Lang::En) ? "EN" : "ES");
    return (next == Lang::En) ? L"Language: English" : L"Idioma: Espa\u00F1ol";
}

} // namespace I18n
