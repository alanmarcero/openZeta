// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "dsp/ZetaTypes.h"
#include "dsp/ZetaWavetable.h"
#include <array>

namespace zeta {

// 6-stage Sloped Envelope Generator:
// Delay -> Attack (0..1) -> SlopeTime (1..SlopeLevel) -> Decay (SlopeLevel..Sustain) -> Sustain -> Release
class ZetaEnvelope final {
public:
    enum class Stage : uint8_t {
        Idle = 0,
        Delay,
        Attack,
        Slope,
        Decay,
        Sustain,
        Release
    };

    void prepare(float sampleRate) noexcept;
    void reset() noexcept;
    void noteOn(const EgParams& p, bool legato = false) noexcept;
    void noteOff(const EgParams& p) noexcept;
    void forceKill() noexcept;

    // Advances by numSamples (control-rate or per-sample) and returns envelope level [0..1].
    float advance(const EgParams& p, int numSamples = 1) noexcept;

    float level() const noexcept { return level_; }
    bool isActive() const noexcept { return stage_ != Stage::Idle; }
    Stage stage() const noexcept { return stage_; }

    static float normToSeconds(float norm01, float minSec, float maxSec) noexcept;
    static void buildPreviewCurve(const EgParams& p, float* outPts, int numPts) noexcept;

private:
    static float applyCurve(float t01, int curveType, bool rising) noexcept;

    float sr_ = 48000.0f;
    Stage stage_ = Stage::Idle;
    float stagePos_ = 0.0f;
    float stageStartLvl_ = 0.0f;
    float level_ = 0.0f;
};

// Dual-Waveform Morphing LFO (Wave 1, Wave 2, Morph, Combine math, Speed/Sync, Delay, FadeIn, Phase)
class ZetaLfo final {
public:
    void prepare(float sampleRate) noexcept;
    void reset(float initialPhase = 0.0f) noexcept;
    void noteOn(const LfoParams& p) noexcept;

    // Evaluates bipolar LFO value [-1..+1] after advancing numSamples.
    float advance(const ZetaWaveLibrary& waveLib,
                  const LfoParams& p,
                  double bpm,
                  float speedModSemitones,
                  int numSamples = 1) noexcept;

    float currentValue() const noexcept { return value_; }

    static float speedNormToHz(float norm01) noexcept;
    static float evalCombinedSample(const ZetaWaveLibrary& waveLib,
                                    const LfoParams& p,
                                    float phase01) noexcept;
    static void buildPreviewCycle(const ZetaWaveLibrary& waveLib,
                                  const LfoParams& p,
                                  float* outPts,
                                  int numPts) noexcept;

private:
    float sr_ = 48000.0f;
    float phase_ = 0.0f;
    float elapsedSec_ = 0.0f;
    float value_ = 0.0f;
    bool finishedOneShot_ = false;
};

// Control-rate modulation inputs for one voice
struct ModInputs {
    std::array<float, kNumLfos> lfos{}; // bipolar -1..+1
    std::array<float, kNumEgs> egs{};   // unipolar 0..1 (scaled by amount where appropriate)
    float noteKeytrack = 0.5f;          // 0..1 around C4
    float velocity = 1.0f;              // 0..1
    float releaseVel = 0.5f;            // 0..1
    float aftertouch = 0.0f;            // 0..1
    float pitchBend = 0.0f;             // -1..+1
    float modWheel = 0.0f;              // 0..1
    float breath = 0.0f;                // 0..1
    float foot = 0.0f;                  // 0..1
    float expression = 1.0f;            // 0..1
    float unisonIndex = 0.0f;           // -1..+1
    float voiceRandom = 0.0f;           // -1..+1
    float altFlip = 1.0f;               // -1 or +1
    float arpGate = 1.0f;               // 0..1
    float xyX = 0.5f;                   // 0..1
    float xyY = 0.5f;                   // 0..1
};

// Accumulated modulation offsets across all 87 destinations
struct ModTargets {
    std::array<float, kNumOscs> oscPitchSemis{};
    std::array<float, kNumOscs> oscLevel{};
    std::array<float, kNumOscs> oscPan{};
    std::array<float, kNumOscs> oscBus{};
    std::array<float, kNumOscs> oscSymmetry{};
    std::array<float, kNumOscs> oscWarp{};
    std::array<float, kNumOscs> oscSelfSync{};
    std::array<float, kNumOscs> oscDrive{};
    std::array<float, kNumOscs> oscLpf{};

    std::array<float, kNumFilters> fltCutoff{};
    std::array<float, kNumFilters> fltReso{};
    std::array<float, kNumFilters> fltSep{};
    std::array<float, kNumFilters> fltPan{};
    std::array<float, kNumFilters> fltLevel{};

    std::array<float, kNumLfos> lfoSpeed{};

    float voiceLevelScale = 1.0f;
    float voicePan = 0.0f;

    float fxDistDrive = 0.0f;
    float fxModMix = 0.0f;
    float fxModRate = 0.0f;
    float fxDelayMix = 0.0f;
    float fxDelayFbk = 0.0f;
    float fxDelayTone = 0.0f;
    float fxRevMix = 0.0f;
    float fxRevSize = 0.0f;
    float fxRevDamp = 0.0f;
    float fxMasterMix = 0.0f;
    float fxEqHigh = 0.0f;
    float fxEqLow = 0.0f;
    float fxCabMix = 0.0f;
};

class ZetaModMatrix final {
public:
    static float evalCurve(float srcVal, bool srcIsBipolar, int curveIdx) noexcept;
    static void evaluate(const std::array<ModRow, kNumModRows>& rows,
                         const ModInputs& in,
                         ModTargets& out) noexcept;
};

} // namespace zeta
