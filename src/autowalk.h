#pragma once

#include "scanner.h"
#include <cstdint>
#include <string>

namespace AutoWalk {

enum class Profile : int {
    Normal = 0, // Caminata segura por aceras, evita calzada y trafico
    Fast,       // Ruta mas corta posible, cruza calles y salta obstaculos/coches activamente
    Count
};

// Callback signature for speaking status updates
typedef void(*SpeakFn)(const char* tag, const std::wstring& msg, bool interrupt);

void SetSpeakCallback(SpeakFn fn);

// Get or toggle active walking profile (Shift + W on foot).
// If Auto-Walk is active, triggers an immediate route replan using the new profile!
Profile GetProfile();
const wchar_t* GetProfileName(Profile p);
std::wstring CycleProfile();

// Toggle Auto-Walk (W key): starts towards currently selected object, or stops if already active
void Toggle();

// If Auto-Walk is currently active, immediately redirect to a new target (used by 'O' / 'Shift+O')
bool Retarget(const Scanner::SceneTarget& newTarget);

// Stop Auto-Walk immediately (optionally speaking a reason)
void Stop(const wchar_t* speakReason = nullptr);

bool IsActive();
bool GetActiveTarget(Scanner::SceneTarget& outTarget);

// Called from Player::ProcessControls hook (0x00462812) EVERY game tick.
// Reads user's real controlBits, cancels Auto-Walk if user presses any walking arrow key,
// otherwise injects adaptive steering & movement bits into controlBits!
uint32_t ProcessControls(void* localPlayer, uint32_t userControlBits);

} // namespace AutoWalk
