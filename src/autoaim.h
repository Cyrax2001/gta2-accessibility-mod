#pragma once

#include "scanner.h"

#include <cstdint>
#include <string>

namespace AutoAim {

enum class Filter {
    Enemies  = 0, // Hostile peds (cops when wanted, attackers, hostile gangs, mission targets) + selected combat target
    Selected = 1, // Strictly the target currently selected/locked in Scanner (, / . / O)
    All      = 2  // All living peds (and occupied cars for heavy weapons) — ideal for Kill Frenzy / rampages
};

typedef void (*SpeakFn)(const char* tag, const std::wstring& text, bool interrupt);

void SetSpeakCallback(SpeakFn fn);

bool IsEnabled();
// True while Auto-Aim is actively holding/tracking a live target's rotation (used to quiet compass spam in combat)
bool IsActivelyTracking();

Filter GetFilter();
const wchar_t* GetFilterName();

std::wstring Toggle();
std::wstring CycleFilter();
void Reset();

// Immediately rotate the player (or vehicle turret) to face/aim at a Ped or Vehicle
// selected in the Scanner buffers (, / .) when within reach — no Auto-Walk required!
void AimAtSelectedNow(void* localPlayer, const Scanner::SceneTarget& target);

// Called every frame inside Hook_PlayerControls (even when Auto-Aim is OFF) so player shots
// ALWAYS trigger an unmistakable HitMarker / KillConfirm audio cue when they land on target!
void TickCombatFeedback(void* localPlayer, uint32_t controlBits);

// Called every frame inside Hook_PlayerControls (after AutoWalk/AutoDrive, before Orig_PlayerControls).
// Continuously aims at targets in range + 3D LOS without requiring CTRL_ATTACK or AutoWalk!
uint32_t ProcessControls(void* localPlayer, uint32_t controlBits, bool autoWalkActive, bool autoDriveActive);

} // namespace AutoAim
