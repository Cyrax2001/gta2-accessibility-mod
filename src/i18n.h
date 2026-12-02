#pragma once

#include <cstdint>

namespace I18n {

enum class Lang : uint8_t {
    Es = 0,
    En = 1
};

// Initialize from Windows Registry (HKCU\Software\DMA Design Ltd\GTA2\Option\language)
// or GTA 2's live language byte at 0x005E9808.
void Init();

// Poll GTA 2's live language byte (0x005E9808) once loaded, unless user manually toggled language.
void SyncFromGame();

Lang GetLang();
bool IsEnglish();

// Toggle between Spanish and English (locks manual override for the session).
// Returns confirmation text in the newly selected language.
const wchar_t* ToggleLanguage();

inline const wchar_t* Pick(const wchar_t* es, const wchar_t* en) {
    return IsEnglish() ? en : es;
}

} // namespace I18n
