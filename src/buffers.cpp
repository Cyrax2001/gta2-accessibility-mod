#include "buffers.h"
#include "i18n.h"
#include "logger.h"

#include <cstdio>
#include <cstring>
#include <cwctype>
#include <deque>

namespace Buffers {

static constexpr size_t kMaxItemsPerBuffer = 80;

struct BufferChannel {
    std::deque<std::wstring> items;
    int cursor = -1; // 0 = oldest, items.size()-1 = newest

    void Clear() {
        items.clear();
        cursor = -1;
    }

    void Push(const std::wstring& text) {
        if (text.empty()) return;
        if (!items.empty() && items.back() == text) return;

        bool wasAtEnd = (cursor < 0 || cursor == static_cast<int>(items.size()) - 1);
        items.push_back(text);
        if (items.size() > kMaxItemsPerBuffer) {
            items.pop_front();
            if (cursor > 0) {
                --cursor;
            }
        }
        if (wasAtEnd) {
            cursor = static_cast<int>(items.size()) - 1;
        }
    }
};

static BufferChannel g_channels[static_cast<size_t>(Category::Count)];
static Category g_currentCat = Category::All;

const wchar_t* GetCategoryName(Category cat) {
    switch (cat) {
        case Category::All:        return I18n::Pick(L"Todo", L"All");
        case Category::Missions:   return I18n::Pick(L"Misiones", L"Missions");
        case Category::Alerts:     return I18n::Pick(L"Alertas", L"Alerts");
        case Category::Events:     return I18n::Pick(L"Eventos", L"Events");
        case Category::Loot:       return I18n::Pick(L"Bot\u00EDn", L"Loot");
        case Category::Navigation: return I18n::Pick(L"Navegaci\u00F3n", L"Navigation");
        default:                   return I18n::Pick(L"Todo", L"All");
    }
}

static bool ContainsWideIgnoreCase(const std::wstring& haystack, const wchar_t* needle) {
    if (!needle || !needle[0]) return false;
    size_t nlen = wcslen(needle);
    if (haystack.size() < nlen) return false;
    for (size_t i = 0; i + nlen <= haystack.size(); ++i) {
        bool match = true;
        for (size_t j = 0; j < nlen; ++j) {
            if (towlower(haystack[i + j]) != towlower(needle[j])) {
                match = false;
                break;
            }
        }
        if (match) return true;
    }
    return false;
}

static bool IsMissionBanner(const std::wstring& text) {
    return ContainsWideIgnoreCase(text, L"cumplido") ||
           ContainsWideIgnoreCase(text, L"misi") ||
           ContainsWideIgnoreCase(text, L"frenes") ||
           ContainsWideIgnoreCase(text, L"frenzy") ||
           ContainsWideIgnoreCase(text, L"bomba") ||
           ContainsWideIgnoreCase(text, L"zona terminada") ||
           ContainsWideIgnoreCase(text, L"area complete") ||
           ContainsWideIgnoreCase(text, L"extra") ||
           ContainsWideIgnoreCase(text, L"tiempo") ||
           ContainsWideIgnoreCase(text, L"time") ||
           ContainsWideIgnoreCase(text, L"falla") ||
           ContainsWideIgnoreCase(text, L"fail") ||
           ContainsWideIgnoreCase(text, L"completad") ||
           ContainsWideIgnoreCase(text, L"complete") ||
           ContainsWideIgnoreCase(text, L"passed") ||
           ContainsWideIgnoreCase(text, L"job") ||
           ContainsWideIgnoreCase(text, L"mission");
}

static bool IsNonMissionStreetBanner(const std::wstring& text) {
    return ContainsWideIgnoreCase(text, L"atrapado") ||
           ContainsWideIgnoreCase(text, L"busted") ||
           ContainsWideIgnoreCase(text, L"malgastado") ||
           ContainsWideIgnoreCase(text, L"wasted") ||
           ContainsWideIgnoreCase(text, L"achicharrado") ||
           ContainsWideIgnoreCase(text, L"achicharado") ||
           ContainsWideIgnoreCase(text, L"fried") ||
           ContainsWideIgnoreCase(text, L"multa") ||
           ContainsWideIgnoreCase(text, L"robacoches") ||
           ContainsWideIgnoreCase(text, L"car jacker") ||
           ContainsWideIgnoreCase(text, L"genocidio") ||
           ContainsWideIgnoreCase(text, L"asesino") ||
           ContainsWideIgnoreCase(text, L"killa") ||
           ContainsWideIgnoreCase(text, L"elvis") ||
           ContainsWideIgnoreCase(text, L"bonificaci") ||
           ContainsWideIgnoreCase(text, L"bonus") ||
           ContainsWideIgnoreCase(text, L"leccion");
}

static void PushTo(Category cat, const std::wstring& text) {
    g_channels[static_cast<size_t>(cat)].Push(text);
}

void RecordEvent(const char* tag, const std::wstring& text) {
    if (!tag || text.empty()) return;

    if (strcmp(tag, "BRIEF") == 0 ||
        strcmp(tag, "COUNTER") == 0) {
        PushTo(Category::Missions, text);
        PushTo(Category::All, text);
        return;
    }

    if (strcmp(tag, "TIMER") == 0 ||
        strcmp(tag, "WANTED") == 0 ||
        strcmp(tag, "HEALTH") == 0 ||
        strcmp(tag, "CAR_ALERT") == 0) {
        PushTo(Category::Alerts, text);
        PushTo(Category::All, text);
        return;
    }

    if (strcmp(tag, "MISSION_BANNER") == 0) {
        PushTo(Category::Events, text);
        if (!IsNonMissionStreetBanner(text)) {
            PushTo(Category::Missions, text);
        }
        PushTo(Category::All, text);
        return;
    }

    if (strcmp(tag, "BANNER") == 0) {
        PushTo(Category::Events, text);
        if (IsMissionBanner(text)) {
            PushTo(Category::Missions, text);
        }
        PushTo(Category::All, text);
        return;
    }

    if (strcmp(tag, "TICKER") == 0) {
        PushTo(Category::Events, text);
        PushTo(Category::All, text);
        return;
    }

    if (strcmp(tag, "PICKUP") == 0) {
        PushTo(Category::Loot, text);
        PushTo(Category::All, text);
        return;
    }

    if (strcmp(tag, "ZONE") == 0 ||
        strcmp(tag, "CAR") == 0 ||
        strcmp(tag, "AUTOWALK") == 0 ||
        strcmp(tag, "AUTODRIVE") == 0) {
        PushTo(Category::Navigation, text);
        PushTo(Category::All, text);
        return;
    }

    // All other tags (MENU, INPUT, PAUSE, QUIT, SCAN, WEAPON, AMMO, MONEY, GANG,
    // STATUS, DEBUG, OBJECTIVE, BUFFER, Q_HEALTH, Q_WANTED, Q_TIMER, AUTODRIVE_PROF)
    // are intentionally excluded to keep buffers clean and high-signal.
}

std::wstring CycleCategory(int delta) {
    int count = static_cast<int>(Category::Count);
    int next = (static_cast<int>(g_currentCat) + delta) % count;
    if (next < 0) next += count;
    g_currentCat = static_cast<Category>(next);

    const BufferChannel& ch = g_channels[static_cast<size_t>(g_currentCat)];
    const wchar_t* name = GetCategoryName(g_currentCat);
    size_t n = ch.items.size();

    AccessLog::FormatA(AccessLog::Level::Debug, "BUFFER",
        "Category -> %d (items=%u cursor=%d)", next, static_cast<unsigned>(n), ch.cursor);

    wchar_t buf[96];
    if (n == 0) {
        swprintf_s(buf, I18n::Pick(L"%s, vac\u00EDo", L"%s, empty"), name);
    } else {
        swprintf_s(buf, L"%s, %u", name, static_cast<unsigned>(n));
    }
    return buf;
}

std::wstring MovePrev() {
    BufferChannel& ch = g_channels[static_cast<size_t>(g_currentCat)];
    if (ch.items.empty()) return I18n::Pick(L"Vac\u00EDo", L"Empty");

    int n = static_cast<int>(ch.items.size());
    if (ch.cursor < 0 || ch.cursor >= n) {
        ch.cursor = n - 1;
        return ch.items[static_cast<size_t>(ch.cursor)];
    }
    if (ch.cursor > 0) {
        --ch.cursor;
        return ch.items[static_cast<size_t>(ch.cursor)];
    }
    return std::wstring(I18n::Pick(L"Inicio, ", L"Start, ")) + ch.items[0];
}

std::wstring MoveNext() {
    BufferChannel& ch = g_channels[static_cast<size_t>(g_currentCat)];
    if (ch.items.empty()) return I18n::Pick(L"Vac\u00EDo", L"Empty");

    int n = static_cast<int>(ch.items.size());
    if (ch.cursor < 0 || ch.cursor >= n) {
        ch.cursor = n - 1;
        return ch.items[static_cast<size_t>(ch.cursor)];
    }
    if (ch.cursor < n - 1) {
        ++ch.cursor;
        return ch.items[static_cast<size_t>(ch.cursor)];
    }
    return std::wstring(I18n::Pick(L"Fin, ", L"End, ")) + ch.items[static_cast<size_t>(n - 1)];
}

std::wstring MoveHome() {
    BufferChannel& ch = g_channels[static_cast<size_t>(g_currentCat)];
    if (ch.items.empty()) return I18n::Pick(L"Vac\u00EDo", L"Empty");

    ch.cursor = 0;
    return ch.items[0];
}

std::wstring MoveEnd() {
    BufferChannel& ch = g_channels[static_cast<size_t>(g_currentCat)];
    if (ch.items.empty()) return I18n::Pick(L"Vac\u00EDo", L"Empty");

    ch.cursor = static_cast<int>(ch.items.size()) - 1;
    return ch.items[static_cast<size_t>(ch.cursor)];
}

void Reset() {
    for (size_t i = 0; i < static_cast<size_t>(Category::Count); ++i) {
        g_channels[i].Clear();
    }
    g_currentCat = Category::All;
}

} // namespace Buffers
