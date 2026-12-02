#pragma once

#include <string>

namespace Buffers {

enum class Category : int {
    All = 0,     // Todo
    Missions,    // Misiones
    Alerts,      // Alertas
    Events,      // Eventos
    Loot,        // Botin
    Navigation,  // Navegacion
    Count
};

const wchar_t* GetCategoryName(Category cat);

// Route a spoken gameplay message into the appropriate buffer category (plus All).
// Non-gameplay / UI / manual-query tags are ignored automatically.
void RecordEvent(const char* tag, const std::wstring& text);

// Shift + PageUp (-1) / Shift + PageDown (+1): switch active buffer category
std::wstring CycleCategory(int delta);

// PageUp: move to older message in current category
std::wstring MovePrev();

// PageDown: move to newer message in current category
std::wstring MoveNext();

// Home: jump to oldest message in current category
std::wstring MoveHome();

// End: jump to newest message in current category
std::wstring MoveEnd();

// Clear all buffers (e.g. when returning to Frontend)
void Reset();

} // namespace Buffers
