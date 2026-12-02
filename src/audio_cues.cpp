#include "audio_cues.h"
#include "i18n.h"
#include "logger.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace AudioCues {

namespace {

constexpr int   kSampleRate   = 44100;
constexpr int   kChannels     = 2;
constexpr int   kBufFrames    = 768; // ~17.4 ms low-latency stereo chunk
constexpr int   kNumBufs      = 4;
constexpr int   kMaxVoices    = 16;
constexpr float kTwoPi        = 6.28318530717958647692f;
constexpr float kMasterGain   = 0.34f; // Clean, audible over GTA 2 without clipping or ear fatigue

struct Voice {
    bool  active   = false;
    Cue   cue      = Cue::TargetLock;
    int   sample   = 0;
    int   totalLen = 0;
    float leftG    = 0.707f;
    float rightG   = 0.707f;
    float phase1   = 0.0f;
    float phase2   = 0.0f;
};

CRITICAL_SECTION  g_cs;
bool              g_csInit = false;
Voice             g_voices[kMaxVoices];
std::atomic<bool> g_enabled{true};
std::atomic<bool> g_running{false};
std::atomic<bool> g_initialized{false};
HANDLE            g_thread = nullptr;
HANDLE            g_event  = nullptr;

inline float ClampF(float v, float lo, float hi) {
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

inline float SoftEnv(int s, int len, int attack, int release) {
    if (s < 0 || s >= len) return 0.0f;
    float e = 1.0f;
    if (attack > 0 && s < attack) {
        e = static_cast<float>(s) / static_cast<float>(attack);
    }
    int rem = len - 1 - s;
    if (release > 0 && rem < release) {
        float r = static_cast<float>(rem) / static_cast<float>(release);
        if (r < e) e = r;
    }
    return e;
}

inline int CueDurationSamples(Cue c) {
    switch (c) {
        case Cue::TargetLock:          return (kSampleRate * 72) / 1000;
        case Cue::ScanPed:             return (kSampleRate * 58) / 1000;
        case Cue::ScanVehicle:         return (kSampleRate * 76) / 1000;
        case Cue::ScanOccupiedVehicle: return (kSampleRate * 86) / 1000;
        case Cue::ScanObject:          return (kSampleRate * 54) / 1000;
        case Cue::MultiTargetBlast:    return (kSampleRate * 124) / 1000;
        case Cue::TargetBlocked:       return (kSampleRate * 60) / 1000;
        case Cue::HitMarker:           return (kSampleRate * 56) / 1000;
        case Cue::KillConfirm:         return (kSampleRate * 125) / 1000;
        case Cue::DangerClose:         return (kSampleRate * 125) / 1000;
        case Cue::ThrowReady:          return (kSampleRate * 75) / 1000;
        case Cue::NoTarget:            return (kSampleRate * 34) / 1000;
        case Cue::RearThreat:          return (kSampleRate * 95) / 1000;
        case Cue::TrainArrived:        return (kSampleRate * 170) / 1000;
        case Cue::ToggleOn:            return (kSampleRate * 70) / 1000;
        case Cue::ToggleOff:           return (kSampleRate * 70) / 1000;
    }
    return (kSampleRate * 60) / 1000;
}

// Render one sample of a procedural voice with smooth attack/release (no harsh square-wave beeps!)
float RenderVoiceSample(Voice& v) {
    int s = v.sample;
    int len = v.totalLen;
    if (s >= len) {
        v.active = false;
        return 0.0f;
    }
    float t = static_cast<float>(s) / static_cast<float>(len);
    float out = 0.0f;

    switch (v.cue) {
        case Cue::TargetLock: {
            // Crisp two-step ascending lock-on chirp (660 Hz -> 990 Hz with gentle 2nd harmonic)
            int half = len / 2;
            float freq = (s < half) ? 660.0f : 990.0f;
            int ls = (s < half) ? s : (s - half);
            int ll = (s < half) ? half : (len - half);
            float env = SoftEnv(ls, ll, 90, ll / 2);
            v.phase1 += kTwoPi * freq / static_cast<float>(kSampleRate);
            out = (0.82f * std::sin(v.phase1) + 0.18f * std::sin(v.phase1 * 2.0f)) * env * 0.90f;
            break;
        }
        case Cue::ScanPed: {
            // Bright warm organic blip (780 Hz -> 1040 Hz) clearly signifying a pedestrian on foot
            float freq = 780.0f + 260.0f * t;
            float env = SoftEnv(s, len, 65, (len * 3) / 5);
            v.phase1 += kTwoPi * freq / static_cast<float>(kSampleRate);
            out = (0.88f * std::sin(v.phase1) + 0.12f * std::sin(v.phase1 * 2.0f)) * env * 0.85f;
            break;
        }
        case Cue::ScanVehicle: {
            // Resonant hollow metallic ping (300 Hz fundamental + 1.62x inharmonic steel overtone) for vehicles
            float env = SoftEnv(s, len, 45, (len * 3) / 4) * std::exp(-t * 2.4f);
            v.phase1 += kTwoPi * 300.0f / static_cast<float>(kSampleRate);
            v.phase2 += kTwoPi * 486.0f / static_cast<float>(kSampleRate);
            out = (0.64f * std::sin(v.phase1) + 0.36f * std::sin(v.phase2)) * env * 0.95f;
            break;
        }
        case Cue::ScanOccupiedVehicle: {
            // Metallic base (310 Hz) followed by bright human overtone chime (780 Hz) -> occupied car!
            int split = (len * 45) / 100;
            if (s < split) {
                float env = SoftEnv(s, split, 45, split / 2);
                v.phase1 += kTwoPi * 310.0f / static_cast<float>(kSampleRate);
                v.phase2 += kTwoPi * 502.0f / static_cast<float>(kSampleRate);
                out = (0.65f * std::sin(v.phase1) + 0.35f * std::sin(v.phase2)) * env * 0.95f;
            } else {
                int ls = s - split;
                int ll = len - split;
                float env = SoftEnv(ls, ll, 55, (ll * 3) / 5);
                v.phase1 += kTwoPi * 310.0f / static_cast<float>(kSampleRate);
                v.phase2 += kTwoPi * 784.0f / static_cast<float>(kSampleRate);
                out = (0.35f * std::sin(v.phase1) + 0.65f * std::sin(v.phase2)) * env * 0.92f;
            }
            break;
        }
        case Cue::ScanObject: {
            // Crisp hollow woody/electronic knock (540 Hz -> 380 Hz) for destructible props/crates/objects
            float freq = 540.0f - 160.0f * t;
            float env = SoftEnv(s, len, 35, (len * 3) / 4) * std::exp(-t * 3.5f);
            v.phase1 += kTwoPi * freq / static_cast<float>(kSampleRate);
            v.phase2 += kTwoPi * (freq * 1.41f) / static_cast<float>(kSampleRate);
            out = (0.72f * std::sin(v.phase1) + 0.28f * std::sin(v.phase2)) * env * 0.88f;
            break;
        }
        case Cue::MultiTargetBlast: {
            // Unmistakable ascending 4-step power arpeggio (C5 -> E5 -> G5 -> C6) -> multi-kill splash shot!
            int step = (s * 4) / len;
            if (step > 3) step = 3;
            static const float kNotes[4] = { 523.25f, 659.25f, 783.99f, 1046.50f };
            int stepLen = len / 4;
            int ls = s - step * stepLen;
            float env = SoftEnv(ls, stepLen, 45, stepLen / 2);
            float f1 = kNotes[step];
            v.phase1 += kTwoPi * f1 / static_cast<float>(kSampleRate);
            v.phase2 += kTwoPi * (f1 * 1.5f) / static_cast<float>(kSampleRate);
            out = (0.74f * std::sin(v.phase1) + 0.26f * std::sin(v.phase2)) * env * 1.05f;
            break;
        }
        case Cue::TargetBlocked: {
            // Soft muted descending low pulse (295 Hz -> 230 Hz)
            float freq = 295.0f - 65.0f * t;
            float env = SoftEnv(s, len, 140, len / 2);
            v.phase1 += kTwoPi * freq / static_cast<float>(kSampleRate);
            out = std::sin(v.phase1) * env * 0.58f;
            break;
        }
        case Cue::HitMarker: {
            // Unmistakable modern shooter dual-snap hitmarker (cuts cleanly through gunfire)
            int split = (len * 44) / 100;
            if (s < split) {
                float lt = static_cast<float>(s) / static_cast<float>(split);
                float freq = 2300.0f - 850.0f * lt;
                float env = SoftEnv(s, split, 16, split - 16) * std::exp(-lt * 3.0f);
                v.phase1 += kTwoPi * freq / static_cast<float>(kSampleRate);
                v.phase2 += kTwoPi * (freq * 1.48f) / static_cast<float>(kSampleRate);
                out = (0.72f * std::sin(v.phase1) + 0.28f * std::sin(v.phase2)) * env * 1.40f;
            } else {
                int ls = s - split;
                int ll = len - split;
                float lt = static_cast<float>(ls) / static_cast<float>(ll);
                float freq = 1850.0f * std::exp(-lt * 2.2f) + 650.0f;
                float env = SoftEnv(ls, ll, 14, ll - 14) * std::exp(-lt * 3.4f);
                v.phase1 += kTwoPi * freq / static_cast<float>(kSampleRate);
                v.phase2 += kTwoPi * (freq * 1.60f) / static_cast<float>(kSampleRate);
                out = (0.68f * std::sin(v.phase1) + 0.32f * std::sin(v.phase2)) * env * 1.25f;
            }
            break;
        }
        case Cue::KillConfirm: {
            // Satisfying musical fifth chime (587 Hz D5 -> 880 Hz A5 with gentle shimmer)
            int split = (len * 38) / 100;
            float freq1 = (s < split) ? 587.33f : 880.0f;
            float freq2 = (s < split) ? 880.0f  : 1318.5f;
            int ls = (s < split) ? s : (s - split);
            int ll = (s < split) ? split : (len - split);
            float env = SoftEnv(ls, ll, 70, (ll * 3) / 4);
            v.phase1 += kTwoPi * freq1 / static_cast<float>(kSampleRate);
            v.phase2 += kTwoPi * freq2 / static_cast<float>(kSampleRate);
            out = (0.72f * std::sin(v.phase1) + 0.28f * std::sin(v.phase2)) * env * 0.95f;
            break;
        }
        case Cue::DangerClose: {
            // Urgent double low buzz (two 42 ms pulses with brief gap)
            int p1End = (len * 36) / 100;
            int p2Start = (len * 52) / 100;
            float env = 0.0f;
            if (s < p1End) {
                env = SoftEnv(s, p1End, 80, p1End / 3);
            } else if (s >= p2Start) {
                env = SoftEnv(s - p2Start, len - p2Start, 80, (len - p2Start) / 3);
            }
            v.phase1 += kTwoPi * 215.0f / static_cast<float>(kSampleRate);
            v.phase2 += kTwoPi * 322.5f / static_cast<float>(kSampleRate);
            out = (0.65f * std::sin(v.phase1) + 0.35f * std::sin(v.phase2)) * env * 1.05f;
            break;
        }
        case Cue::ThrowReady: {
            // Clean bell ping (1240 Hz + harmonic overtone) signaling exact release moment
            float env = SoftEnv(s, len, 45, (len * 4) / 5) * std::exp(-t * 3.0f);
            v.phase1 += kTwoPi * 1244.5f / static_cast<float>(kSampleRate);
            v.phase2 += kTwoPi * 2489.0f / static_cast<float>(kSampleRate);
            out = (0.78f * std::sin(v.phase1) + 0.22f * std::sin(v.phase2)) * env * 0.95f;
            break;
        }
        case Cue::NoTarget: {
            // Short dry empty-trigger click
            float freq = 520.0f - 280.0f * t;
            float env = SoftEnv(s, len, 20, len - 20) * std::exp(-t * 5.0f);
            v.phase1 += kTwoPi * freq / static_cast<float>(kSampleRate);
            out = std::sin(v.phase1) * env * 0.72f;
            break;
        }
        case Cue::RearThreat: {
            // Double subtle radar pulse for Mines / Oil Slick rear pursuer
            int p1End = (len * 40) / 100;
            int p2Start = (len * 56) / 100;
            float env = 0.0f;
            float freq = 440.0f;
            if (s < p1End) {
                env = SoftEnv(s, p1End, 70, p1End / 2);
                freq = 440.0f;
            } else if (s >= p2Start) {
                env = SoftEnv(s - p2Start, len - p2Start, 70, (len - p2Start) / 2);
                freq = 554.37f;
            }
            v.phase1 += kTwoPi * freq / static_cast<float>(kSampleRate);
            out = std::sin(v.phase1) * env * 0.72f;
            break;
        }
        case Cue::TrainArrived: {
            // Warm two-note station chime (E5 -> C5 with soft bell overtone)
            int split = (len * 45) / 100;
            float f1 = (s < split) ? 659.25f : 523.25f;
            int ls = (s < split) ? s : (s - split);
            int ll = (s < split) ? split : (len - split);
            float lt = static_cast<float>(ls) / static_cast<float>(ll);
            float env = SoftEnv(ls, ll, 80, (ll * 3) / 4) * std::exp(-lt * 2.0f);
            v.phase1 += kTwoPi * f1 / static_cast<float>(kSampleRate);
            v.phase2 += kTwoPi * (f1 * 2.0f) / static_cast<float>(kSampleRate);
            out = (0.76f * std::sin(v.phase1) + 0.24f * std::sin(v.phase2)) * env * 0.92f;
            break;
        }
        case Cue::ToggleOn: {
            float freq = 520.0f + 260.0f * t;
            float env = SoftEnv(s, len, 80, len / 2);
            v.phase1 += kTwoPi * freq / static_cast<float>(kSampleRate);
            out = std::sin(v.phase1) * env * 0.65f;
            break;
        }
        case Cue::ToggleOff: {
            float freq = 660.0f - 240.0f * t;
            float env = SoftEnv(s, len, 80, len / 2);
            v.phase1 += kTwoPi * freq / static_cast<float>(kSampleRate);
            out = std::sin(v.phase1) * env * 0.65f;
            break;
        }
    }

    if (v.phase1 > kTwoPi) v.phase1 -= kTwoPi;
    if (v.phase2 > kTwoPi) v.phase2 -= kTwoPi;
    v.sample++;
    if (v.sample >= v.totalLen) v.active = false;
    return out;
}

void MixBuffer(int16_t* dst, int frames) {
    float mixL[kBufFrames];
    float mixR[kBufFrames];
    std::memset(mixL, 0, sizeof(mixL));
    std::memset(mixR, 0, sizeof(mixR));

    EnterCriticalSection(&g_cs);
    for (int vi = 0; vi < kMaxVoices; ++vi) {
        Voice& v = g_voices[vi];
        if (!v.active) continue;
        for (int i = 0; i < frames && v.active; ++i) {
            float s = RenderVoiceSample(v);
            mixL[i] += s * v.leftG;
            mixR[i] += s * v.rightG;
        }
    }
    LeaveCriticalSection(&g_cs);

    for (int i = 0; i < frames; ++i) {
        // Soft tanh limiter prevents digital clipping when multiple cues overlap
        float l = std::tanh(mixL[i] * kMasterGain);
        float r = std::tanh(mixR[i] * kMasterGain);
        dst[i * 2 + 0] = static_cast<int16_t>(l * 32000.0f);
        dst[i * 2 + 1] = static_cast<int16_t>(r * 32000.0f);
    }
}

DWORD WINAPI AudioMixerThread(LPVOID) {
    WAVEFORMATEX wfx = {};
    wfx.wFormatTag      = WAVE_FORMAT_PCM;
    wfx.nChannels       = kChannels;
    wfx.nSamplesPerSec  = kSampleRate;
    wfx.wBitsPerSample  = 16;
    wfx.nBlockAlign     = (wfx.nChannels * wfx.wBitsPerSample) / 8;
    wfx.nAvgBytesPerSec = wfx.nSamplesPerSec * wfx.nBlockAlign;

    HWAVEOUT hwo = nullptr;
    MMRESULT mr = waveOutOpen(&hwo, WAVE_MAPPER, &wfx,
                              reinterpret_cast<DWORD_PTR>(g_event), 0, CALLBACK_EVENT);
    if (mr != MMSYSERR_NOERROR || !hwo) {
        AccessLog::FormatA(AccessLog::Level::Warn, "AUDIO",
            "waveOutOpen failed (mmr=%u); stereo cues disabled.", static_cast<unsigned>(mr));
        g_running.store(false);
        return 0;
    }

    int16_t pcm[kNumBufs][kBufFrames * kChannels];
    WAVEHDR hdrs[kNumBufs];
    std::memset(pcm, 0, sizeof(pcm));
    std::memset(hdrs, 0, sizeof(hdrs));

    for (int i = 0; i < kNumBufs; ++i) {
        hdrs[i].lpData = reinterpret_cast<LPSTR>(pcm[i]);
        hdrs[i].dwBufferLength = sizeof(pcm[i]);
        waveOutPrepareHeader(hwo, &hdrs[i], sizeof(WAVEHDR));
        waveOutWrite(hwo, &hdrs[i], sizeof(WAVEHDR));
    }

    AccessLog::FormatA(AccessLog::Level::Info, "AUDIO",
        "Stereo cue synthesizer active (%d Hz, %d-frame low-latency mixer).", kSampleRate, kBufFrames);

    while (g_running.load()) {
        WaitForSingleObject(g_event, 30);
        if (!g_running.load()) break;
        for (int i = 0; i < kNumBufs; ++i) {
            if (hdrs[i].dwFlags & WHDR_DONE) {
                MixBuffer(pcm[i], kBufFrames);
                waveOutWrite(hwo, &hdrs[i], sizeof(WAVEHDR));
            }
        }
    }

    waveOutReset(hwo);
    for (int i = 0; i < kNumBufs; ++i) {
        waveOutUnprepareHeader(hwo, &hdrs[i], sizeof(WAVEHDR));
    }
    waveOutClose(hwo);
    return 0;
}

} // namespace

void Init() {
    if (g_initialized.exchange(true)) return;
    InitializeCriticalSection(&g_cs);
    g_csInit = true;
    g_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!g_event) return;
    g_running.store(true);
    g_thread = CreateThread(nullptr, 0, &AudioMixerThread, nullptr, 0, nullptr);
    if (!g_thread) {
        g_running.store(false);
        CloseHandle(g_event);
        g_event = nullptr;
    }
}

void Shutdown() {
    if (!g_initialized.exchange(false)) return;
    g_running.store(false);
    if (g_event) SetEvent(g_event);
    if (g_thread) {
        WaitForSingleObject(g_thread, 400);
        CloseHandle(g_thread);
        g_thread = nullptr;
    }
    if (g_event) {
        CloseHandle(g_event);
        g_event = nullptr;
    }
    if (g_csInit) {
        DeleteCriticalSection(&g_cs);
        g_csInit = false;
    }
}

bool IsEnabled() {
    return g_enabled.load();
}

std::wstring ToggleEnabled() {
    bool next = !g_enabled.load();
    g_enabled.store(next);
    AccessLog::FormatA(AccessLog::Level::Info, "AUDIO", "Stereo cues %s", next ? "ENABLED" : "MUTED");
    if (next) {
        Play(Cue::ToggleOn, 0.0f, 0.85f);
        return I18n::Pick(L"Sonidos activados", L"Sounds on");
    }
    return I18n::Pick(L"Sonidos desactivados", L"Sounds off");
}

void Play(Cue cue, float pan, float gain) {
    if (!g_enabled.load() || !g_running.load() || !g_csInit) return;

    pan = ClampF(pan, -1.0f, 1.0f);
    gain = ClampF(gain, 0.10f, 1.50f);
    // Constant-power stereo pan law (smooth left/center/right image)
    float angle = (pan + 1.0f) * 0.78539816339f; // [0 .. pi/2]
    float lg = std::cos(angle) * gain;
    float rg = std::sin(angle) * gain;

    EnterCriticalSection(&g_cs);
    int slot = -1;
    int oldestSample = -1;
    for (int i = 0; i < kMaxVoices; ++i) {
        if (!g_voices[i].active) {
            slot = i;
            break;
        }
        if (g_voices[i].sample > oldestSample) {
            oldestSample = g_voices[i].sample;
            slot = i;
        }
    }
    if (slot >= 0) {
        Voice& v = g_voices[slot];
        v.active   = true;
        v.cue      = cue;
        v.sample   = 0;
        v.totalLen = CueDurationSamples(cue);
        v.leftG    = lg;
        v.rightG   = rg;
        v.phase1   = 0.0f;
        v.phase2   = 0.0f;
    }
    LeaveCriticalSection(&g_cs);
}

} // namespace AudioCues
