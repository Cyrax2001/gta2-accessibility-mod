#pragma once

#include "scanner.h"
#include <cstdint>
#include <string>

namespace AutoDrive {

enum class Profile : int {
    Normal = 0, // Conduccion correcta, fluida y respetuosa con carriles y trafico
    Fast,       // Conduccion rapida de maxima eficacia (velocidad punta, adelantamientos agiles)
    Follow,     // Seguimiento y escolta de objetivos en movimiento (mantiene distancia limpia)
    Count
};

typedef void(*SpeakFn)(const char* tag, const std::wstring& msg, bool interrupt);

void SetSpeakCallback(SpeakFn fn);

// Get or toggle active driving profile (Shift + W).
// If Auto-Drive is active, triggers an immediate route replan using the new profile!
Profile GetProfile();
const wchar_t* GetProfileName(Profile p);
std::wstring CycleProfile();

// Toggle adaptive Auto-Drive (W key while inside a vehicle)
void Toggle();

// Toggle Run-Over / Ramming mode (D key while inside a vehicle):
// Actively aims to run over crushable pedestrian targets and announces when successful!
void ToggleRunOver();
bool IsRunOverActive();

// If Auto-Drive is currently active, immediately redirect to a new target (used by 'O' / 'Shift+O')
bool Retarget(const Scanner::SceneTarget& newTarget);

// Stop Auto-Drive immediately (optionally speaking a concise reason)
void Stop(const wchar_t* speakReason = nullptr);

bool IsActive();
bool GetActiveTarget(Scanner::SceneTarget& outTarget);

// Called from Player::ProcessControls hook (0x00462812) EVERY game tick while inside a vehicle.
uint32_t ProcessControls(void* localPlayer, uint32_t userControlBits);

} // namespace AutoDrive
