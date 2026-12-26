// SPDX-License-Identifier: MPL-2.0
#include "dsp/ZetaMod.h"

#include <algorithm>
#include <cmath>

namespace zeta {

// ============================================================================
// ZetaEnvelope
// ============================================================================

void ZetaEnvelope::prepare(float sampleRate) noexcept {
    sr_ = (std::isfinite(sampleRate) && sampleRate >= 100.0f) ? sampleRate : 48000.0f;
}

void ZetaEnvelope::reset() noexcept {
    stage_ = Stage::Idle;
    stagePos_ = 0.0f;
    stageStartLvl_ = 0.0f;
    level_ = 0.0f;
}

void ZetaEnvelope::forceKill() noexcept {
    reset();
}

float ZetaEnvelope::normToSeconds(float norm01, float minSec, float maxSec) noexcept {
    const float n = std::clamp(norm01, 0.0f, 1.0f);
    if (n <= 0.0005f)
        return minSec;
    if (minSec > 1e-4f && maxSec > minSec)
        return minSec * std::pow(maxSec / minSec, n);
    return minSec + (maxSec - minSec) * (n * n);
}

float ZetaEnvelope::applyCurve(float t01, int curveType, bool rising) noexcept {
    const float t = std::clamp(t01, 0.0f, 1.0f);
    if (curveType == static_cast<int>(EgCurve::Linear))
        return t;
    if (curveType == static_cast<int>(EgCurve::Convex))
        return rising ? (1.0f - (1.0f - t) * (1.0f - t)) : std::sqrt(t);
    // Exponential punchy decay / smooth analog RC charge
    return rising ? (1.0f - std::pow(1.0f - t, 2.4f)) : (t * (2.0f - t) * 0.35f + (1.0f - std::pow(1.0f - t, 3.0f)) * 0.65f);
}

void ZetaEnvelope::noteOn(const EgParams& p, bool legato) noexcept {
    if (legato && stage_ != Stage::Idle && stage_ != Stage::Release)
        return;

    stagePos_ = 0.0f;
    stageStartLvl_ = level_;
    stage_ = (p.delay > 0.002f) ? Stage::Delay : Stage::Attack;
}

void ZetaEnvelope::noteOff(const EgParams&) noexcept {
    if (stage_ == Stage::Idle || stage_ == Stage::Release)
        return;
    stage_ = Stage::Release;
    stagePos_ = 0.0f;
    stageStartLvl_ = level_;
}

float ZetaEnvelope::advance(const EgParams& p, int numSamples) noexcept {
    if (stage_ == Stage::Idle)
        return 0.0f;

    const float dt = static_cast<float>(std::max(1, numSamples)) / sr_;

    switch (stage_) {
        case Stage::Delay: {
            const float dlySec = normToSeconds(p.delay, 0.0f, 4.0f);
            if (dlySec <= 1e-4f) {
                stage_ = Stage::Attack;
                stagePos_ = 0.0f;
                stageStartLvl_ = level_;
            } else {
                stagePos_ += dt / dlySec;
                if (stagePos_ >= 1.0f) {
                    stage_ = Stage::Attack;
                    stagePos_ = 0.0f;
                    stageStartLvl_ = level_;
                }
                break;
            }
            [[fallthrough]];
        }

        case Stage::Attack: {
            const float atkSec = normToSeconds(p.attack, 0.0008f, 8.0f);
            stagePos_ += dt / atkSec;
            if (stagePos_ >= 1.0f) {
                level_ = 1.0f;
                stagePos_ = 0.0f;
                stageStartLvl_ = 1.0f;
                stage_ = (p.slopeTime > 0.002f) ? Stage::Slope : Stage::Decay;
            } else {
                const float shaped = applyCurve(stagePos_, p.curve, true);
                level_ = stageStartLvl_ + shaped * (1.0f - stageStartLvl_);
            }
            break;
        }

        case Stage::Slope: {
            const float slpSec = normToSeconds(p.slopeTime, 0.001f, 6.0f);
            const float target = std::clamp(p.slopeLevel, 0.0f, 1.0f);
            stagePos_ += dt / slpSec;
            if (stagePos_ >= 1.0f) {
                level_ = target;
                stagePos_ = 0.0f;
                stageStartLvl_ = target;
                stage_ = Stage::Decay;
            } else {
                const float shaped = applyCurve(stagePos_, p.curve, target >= stageStartLvl_);
                level_ = stageStartLvl_ + shaped * (target - stageStartLvl_);
            }
            break;
        }

        case Stage::Decay: {
            const float decSec = normToSeconds(p.decay, 0.002f, 10.0f);
            const float sus = std::clamp(p.sustain, 0.0f, 1.0f);
            stagePos_ += dt / decSec;
            if (stagePos_ >= 1.0f) {
                level_ = sus;
                stage_ = Stage::Sustain;
            } else {
                const float shaped = applyCurve(stagePos_, p.curve, false);
                level_ = stageStartLvl_ + shaped * (sus - stageStartLvl_);
            }
            break;
        }

        case Stage::Sustain: {
            level_ = std::clamp(p.sustain, 0.0f, 1.0f);
            break;
        }

        case Stage::Release: {
            const float relSec = normToSeconds(p.release, 0.003f, 12.0f);
            stagePos_ += dt / relSec;
            if (stagePos_ >= 1.0f || stageStartLvl_ <= 1e-5f) {
                level_ = 0.0f;
                stage_ = Stage::Idle;
            } else {
                const float shaped = applyCurve(stagePos_, p.curve, false);
                level_ = stageStartLvl_ * (1.0f - shaped);
            }
            break;
        }

        case Stage::Idle:
            break;
    }

    return std::clamp(level_, 0.0f, 1.0f);
}

void ZetaEnvelope::buildPreviewCurve(const EgParams& p, float* outPts, int numPts) noexcept {
    if (outPts == nullptr || numPts < 8)
        return;

    // Proportional stage widths matching DSP thresholds (delay/slope <= 0.002f skip stage cleanly)
    const float wDly = (p.delay > 0.002f) ? (0.025f + 0.16f * std::clamp(p.delay, 0.0f, 1.0f)) : 0.0f;
    const float wAtk = 0.012f + 0.23f * std::clamp(p.attack, 0.0f, 1.0f);
    const float wSlp = (p.slopeTime > 0.002f) ? (0.035f + 0.18f * std::clamp(p.slopeTime, 0.0f, 1.0f)) : 0.0f;
    const float wDec = 0.055f + 0.23f * std::clamp(p.decay, 0.0f, 1.0f);
    const float wSus = 0.18f;
    const float wRel = 0.045f + 0.23f * std::clamp(p.release, 0.0f, 1.0f);
    const float totalW = wDly + wAtk + wSlp + wDec + wSus + wRel;

    const float slpLvl = (wSlp > 0.0f) ? std::clamp(p.slopeLevel, 0.0f, 1.0f) : 1.0f;
    const float susLvl = std::clamp(p.sustain, 0.0f, 1.0f);

    for (int i = 0; i < numPts; ++i) {
        const float x = (static_cast<float>(i) / static_cast<float>(numPts - 1)) * totalW;
        float y = 0.0f;
        if (x < wDly) {
            y = 0.0f;
        } else if (x < wDly + wAtk) {
            y = applyCurve((x - wDly) / std::max(1e-4f, wAtk), p.curve, true);
        } else if (x < wDly + wAtk + wSlp) {
            const float t = (x - wDly - wAtk) / std::max(1e-4f, wSlp);
            y = 1.0f + applyCurve(t, p.curve, slpLvl >= 1.0f) * (slpLvl - 1.0f);
        } else if (x < wDly + wAtk + wSlp + wDec) {
            const float t = (x - wDly - wAtk - wSlp) / std::max(1e-4f, wDec);
            y = slpLvl + applyCurve(t, p.curve, false) * (susLvl - slpLvl);
        } else if (x < wDly + wAtk + wSlp + wDec + wSus) {
            y = susLvl;
        } else {
            const float t = (x - wDly - wAtk - wSlp - wDec - wSus) / std::max(1e-4f, wRel);
            y = susLvl * (1.0f - applyCurve(t, p.curve, false));
        }
        outPts[i] = std::clamp(y, 0.0f, 1.0f);
    }
}

// ============================================================================
// ZetaLfo
// ============================================================================

void ZetaLfo::prepare(float sampleRate) noexcept {
    sr_ = (std::isfinite(sampleRate) && sampleRate >= 8000.0f) ? sampleRate : 48000.0f;
}

void ZetaLfo::reset(float initialPhase) noexcept {
    phase_ = initialPhase - std::floor(initialPhase);
    elapsedSec_ = 0.0f;
    value_ = 0.0f;
    finishedOneShot_ = false;
}

void ZetaLfo::noteOn(const LfoParams& p) noexcept {
    elapsedSec_ = 0.0f;
    finishedOneShot_ = false;
    // In 'z3ta', phase == 0.50 is free-running; any other phase key-syncs on noteOn!
    if (std::abs(p.phase - 0.5f) > 0.01f) {
        phase_ = std::clamp(p.phase, 0.0f, 1.0f);
        if (phase_ >= 1.0f) phase_ = 0.0f;
    }
}

float ZetaLfo::speedNormToHz(float norm01) noexcept {
    const float n = std::clamp(norm01, 0.0f, 1.0f);
    if (n <= 0.001f)
        return 0.05f;
    // 0.05 Hz .. 32 Hz exponential
    return 0.05f * std::pow(640.0f, n);
}

float ZetaLfo::evalCombinedSample(const ZetaWaveLibrary& waveLib,
                                  const LfoParams& p,
                                  float phase01) noexcept {
    const float ph = phase01 - std::floor(phase01);
    const int idx = static_cast<int>(ph * static_cast<float>(kWaveSize)) & kWaveMask;

    const int w1Idx = (p.wave1 > 0) ? std::clamp(p.wave1, 1, kTotalWaveforms - 1) : 3;
    const int w2Idx = (p.wave2 > 0) ? std::clamp(p.wave2, 1, kTotalWaveforms - 1) : w1Idx;
    const float s1 = waveLib.getPrototype(w1Idx)[idx];
    const float s2 = waveLib.getPrototype(w2Idx)[idx];
    const float m = std::clamp(p.morph, 0.0f, 1.0f);

    float out = s1;
    switch (static_cast<LfoCombine>(std::clamp(p.combine, 0, 8))) {
        case LfoCombine::TimeMorph:
            // Smooth crossfade + split-cycle morph
            out = s1 * (1.0f - m) + s2 * m;
            break;
        case LfoCombine::Add:
            out = std::clamp(s1 * (1.0f - 0.5f * m) + s2 * m, -1.0f, 1.0f);
            break;
        case LfoCombine::Sub:
            out = std::clamp(s1 - s2 * m, -1.0f, 1.0f);
            break;
        case LfoCombine::Mul:
            out = s1 * ((1.0f - m) + m * s2);
            break;
        case LfoCombine::Min:
            out = std::min(s1, s2 * m + s1 * (1.0f - m));
            break;
        case LfoCombine::Max:
            out = std::max(s1, s2 * m + s1 * (1.0f - m));
            break;
        case LfoCombine::Half1:
            out = (ph < std::max(0.05f, m)) ? s1 : s2;
            break;
        case LfoCombine::Half2:
            out = (ph < 0.5f) ? (s1 * (1.0f - m) + s2 * m) : -s2;
            break;
        case LfoCombine::OneShot:
            out = s1 * (1.0f - m) + s2 * m;
            break;
    }
    return std::clamp(out, -1.0f, 1.0f);
}

float ZetaLfo::advance(const ZetaWaveLibrary& waveLib,
                       const LfoParams& p,
                       double bpm,
                       float speedModNorm,
                       int numSamples) noexcept {
    const float dt = static_cast<float>(std::max(1, numSamples)) / sr_;
    elapsedSec_ += dt;

    float freqHz = 0.0f;
    if (p.sync > 0) {
        const float safeBpm = static_cast<float>(std::clamp(bpm, 30.0, 300.0));
        const float beats = syncDivToBeats(p.sync);
        freqHz = (safeBpm / 60.0f) / std::max(0.03125f, beats);
    } else {
        freqHz = speedNormToHz(std::clamp(p.speed + speedModNorm, 0.0f, 1.0f));
    }

    if (!finishedOneShot_) {
        phase_ += freqHz * dt;
        if (phase_ >= 1.0f) {
            if (static_cast<LfoCombine>(std::clamp(p.combine, 0, 8)) == LfoCombine::OneShot) {
                phase_ = 0.999f;
                finishedOneShot_ = true;
            } else {
                phase_ -= std::floor(phase_);
            }
        }
    }

    const float delaySec = ZetaEnvelope::normToSeconds(p.delay, 0.0f, 4.0f);
    if (elapsedSec_ < delaySec) {
        value_ = 0.0f;
        return 0.0f;
    }

    float fadeGain = 1.0f;
    const float fadeSec = ZetaEnvelope::normToSeconds(p.fadeIn, 0.0f, 4.0f);
    if (fadeSec > 1e-4f)
        fadeGain = std::clamp((elapsedSec_ - delaySec) / fadeSec, 0.0f, 1.0f);

    value_ = evalCombinedSample(waveLib, p, phase_) * fadeGain;
    return value_;
}

void ZetaLfo::buildPreviewCycle(const ZetaWaveLibrary& waveLib,
                                const LfoParams& p,
                                float* outPts,
                                int numPts) noexcept {
    if (outPts == nullptr || numPts <= 0)
        return;
    for (int i = 0; i < numPts; ++i) {
        const float ph = static_cast<float>(i) / static_cast<float>(numPts);
        outPts[i] = evalCombinedSample(waveLib, p, ph);
    }
}

// ============================================================================
// ZetaModMatrix
// ============================================================================

float ZetaModMatrix::evalCurve(float srcVal, bool srcIsBipolar, int curveIdx) noexcept {
    // Convert source to unipolar [0..1] and bipolar [-1..+1] representations
    const float uni = srcIsBipolar ? std::clamp(0.5f * (srcVal + 1.0f), 0.0f, 1.0f)
                                   : std::clamp(srcVal, 0.0f, 1.0f);
    const float bip = srcIsBipolar ? std::clamp(srcVal, -1.0f, 1.0f)
                                   : std::clamp(2.0f * srcVal - 1.0f, -1.0f, 1.0f);

    switch (std::clamp(curveIdx, 0, 15)) {
        case 0:  return uni;                                  // Linear +
        case 1:  return 1.0f - uni;                           // Linear -
        case 2:  return uni * uni * uni;                      // Exp +
        case 3:  return 1.0f - uni * uni * uni;               // Exp -
        case 4:  return 1.0f - (1.0f - uni) * (1.0f - uni);   // Log +
        case 5:  return (1.0f - uni) * (1.0f - uni);          // Log -
        case 6:  return uni * uni * (3.0f - 2.0f * uni);      // S-Curve +
        case 7:  return 1.0f - uni * uni * (3.0f - 2.0f * uni); // S-Curve -
        case 8:  return uni * uni;                            // Quad +
        case 9:  return bip * 0.25f;                          // Pitch Fine
        case 10: return uni;                                  // Pitch Oct +
        case 11: return -uni;                                 // Pitch Oct -
        case 12: return bip;                                  // Bipolar
        case 13: return std::floor(uni * 4.0f) / 4.0f;        // Step 4
        case 14: return std::floor(uni * 8.0f) / 8.0f;        // Step 8
        case 15: return std::floor(uni * 12.0f) / 12.0f;      // Step 12
        default: return uni;
    }
}

void ZetaModMatrix::evaluate(const std::array<ModRow, kNumModRows>& rows,
                             const ModInputs& in,
                             ModTargets& out) noexcept {
    out = ModTargets{};
    bool hasVoiceLevelRow = false;
    float voiceLevelAccum = 0.0f;

    auto readSource = [&](int src, bool& isBipolar) noexcept -> float {
        isBipolar = false;
        switch (src) {
            case 0:  return 0.0f;
            case 1: case 2: case 3: case 4: case 5: case 6:
                isBipolar = true;
                return in.lfos[static_cast<size_t>(src - 1)];
            case 7:
                isBipolar = true;
                return in.lfos[6];
            case 8: case 9: case 10: case 11: case 12: case 13:
                return in.egs[static_cast<size_t>(src - 8)];
            case 14: return in.egs[kEgAmpIdx];
            case 15:
                isBipolar = true;
                return in.egs[kEgPitchIdx];
            case 16:
                isBipolar = true;
                return in.lfos[7];
            case 17: return in.noteKeytrack;
            case 18: return in.velocity;
            case 19: return in.releaseVel;
            case 20: return in.aftertouch;
            case 21: isBipolar = true; return in.pitchBend;
            case 22: return in.modWheel;
            case 23: return in.breath;
            case 24: return in.foot;
            case 25: return in.expression;
            case 26: isBipolar = true; return in.unisonIndex;
            case 27: isBipolar = true; return in.voiceRandom;
            case 28: isBipolar = true; return in.altFlip;
            case 29: return in.egs[kEgAmpIdx];
            case 30: return in.arpGate;
            case 31: return 1.0f;
            case 32: return in.xyX;
            case 33: return in.xyY;
            case 34: return 1.0f; // ON (Unity constant source)
            default: return 0.0f;
        }
    };

    auto readControl = [&](int ctrl) noexcept -> float {
        switch (ctrl) {
            case 0:  return 1.0f;
            case 1:  return in.velocity;
            case 2:  return in.noteKeytrack;
            case 3:  return in.aftertouch;
            case 4:  return 0.5f * (in.pitchBend + 1.0f);
            case 5:  return in.breath;
            case 6:  return in.foot;
            case 7:  return in.modWheel;
            case 8:  return in.expression;
            case 9:  return in.xyX;
            case 10: return in.xyY;
            case 11: return 0.5f * (in.lfos[0] + 1.0f);
            case 12: return 0.5f * (in.lfos[1] + 1.0f);
            case 13: return in.egs[0];
            case 14: return in.egs[1];
            case 15: return in.egs[kEgAmpIdx];
            case 16: return std::abs(in.egs[kEgPitchIdx]);
            case 17: return 0.5f * (in.unisonIndex + 1.0f);
            case 18: return 0.5f * (in.voiceRandom + 1.0f);
            case 19: return 1.0f - in.modWheel;
            case 20: return 1.0f - in.velocity;
            default: return 1.0f;
        }
    };

    for (const auto& row : rows) {
        if (!row.enabled || row.source == 0 || row.destination == 0 || std::abs(row.amount) < 1e-5f)
            continue;

        bool srcBipolar = false;
        const float rawSrc = readSource(row.source, srcBipolar);
        const float curved = evalCurve(rawSrc, srcBipolar, row.curve);
        const float ctrl   = readControl(row.control);
        const float span   = row.amount - row.minRange * row.amount * 0.5f;
        const float modVal = (row.minRange * 0.25f + curved * span) * ctrl;

        const int d = row.destination;
        if (d >= 1 && d <= 6) {
            // Pitch scaling: curve 10/11 = 12 st octave, curve 9 = fine 2 st, default = 12 st or 2 st vibrato
            const float semiScale = (row.curve == 12) ? 2.0f : 12.0f;
            out.oscPitchSemis[static_cast<size_t>(d - 1)] += modVal * semiScale;
        } else if (d == 7) {
            const float semiScale = (row.curve == 12) ? 1.5f : 12.0f;
            for (int o = 0; o < kNumOscs; ++o)
                out.oscPitchSemis[static_cast<size_t>(o)] += modVal * semiScale;
        } else if (d >= 8 && d <= 13) {
            out.oscLevel[static_cast<size_t>(d - 8)] += modVal;
        } else if (d == 14) {
            for (int o = 0; o < kNumOscs; ++o)
                out.oscLevel[static_cast<size_t>(o)] += modVal;
        } else if (d == 15) {
            out.fltCutoff[0] += modVal;
        } else if (d == 16) {
            out.fltCutoff[1] += modVal;
        } else if (d == 17) {
            out.fltCutoff[0] += modVal;
            out.fltCutoff[1] += modVal;
        } else if (d == 18) {
            out.fltReso[0] += modVal;
        } else if (d == 19) {
            out.fltReso[1] += modVal;
        } else if (d == 20) {
            out.fltReso[0] += modVal;
            out.fltReso[1] += modVal;
        } else if (d == 21) {
            out.fltSep[0] += modVal;
        } else if (d == 22) {
            out.fltSep[1] += modVal;
        } else if (d == 23) {
            out.fltSep[0] += modVal;
            out.fltSep[1] += modVal;
        } else if (d >= 24 && d <= 29) {
            out.oscPan[static_cast<size_t>(d - 24)] += modVal;
        } else if (d == 30) {
            // Main Voice Level (e.g. ON x Velocity -> Main Level)
            hasVoiceLevelRow = true;
            voiceLevelAccum += std::clamp(modVal, 0.0f, 1.5f);
        } else if (d == 31) {
            out.fltPan[0] += modVal;
        } else if (d == 32) {
            out.fltPan[1] += modVal;
        } else if (d == 33) {
            out.voicePan += modVal;
        } else if (d >= 34 && d <= 39) {
            out.oscBus[static_cast<size_t>(d - 34)] += modVal;
        } else if (d >= 40 && d <= 45) {
            out.oscSymmetry[static_cast<size_t>(d - 40)] += modVal * 0.45f;
        } else if (d == 46) {
            for (int o = 0; o < kNumOscs; ++o)
                out.oscSymmetry[static_cast<size_t>(o)] += modVal * 0.45f;
        } else if (d >= 47 && d <= 54) {
            out.lfoSpeed[static_cast<size_t>(d - 47)] += modVal;
        } else if (d == 55) {
            out.fxDistDrive += modVal;
        } else if (d == 56) {
            out.fxModMix += modVal;
        } else if (d == 57) {
            out.fxModRate += modVal;
        } else if (d == 58) {
            out.fxDelayMix += modVal;
        } else if (d == 59) {
            out.fxDelayFbk += modVal * 0.5f;
        } else if (d == 60) {
            out.fxDelayTone += modVal * 0.5f;
        } else if (d >= 61 && d <= 66) {
            out.oscWarp[static_cast<size_t>(d - 61)] += modVal;
        } else if (d == 67) {
            for (int o = 0; o < kNumOscs; ++o)
                out.oscWarp[static_cast<size_t>(o)] += modVal;
        } else if (d >= 68 && d <= 71) {
            out.oscSelfSync[static_cast<size_t>(d - 68)] += modVal;
        } else if (d == 72) {
            out.fxRevMix += modVal;
        } else if (d == 73) {
            out.fxRevSize += modVal * 0.5f;
        } else if (d == 74) {
            out.fxRevDamp += modVal * 0.5f;
        } else if (d == 75) {
            out.fxMasterMix += modVal;
        } else if (d == 76) {
            out.fxEqHigh += modVal;
        } else if (d == 77) {
            out.fxEqLow += modVal;
        } else if (d == 78) {
            out.fxCabMix += modVal;
        } else if (d >= 79 && d <= 81) {
            out.oscDrive[static_cast<size_t>(d - 79)] += modVal;
        } else if (d >= 82 && d <= 84) {
            out.oscLpf[static_cast<size_t>(d - 82)] += modVal;
        } else if (d == 85) {
            out.fltLevel[0] += modVal;
        } else if (d == 86) {
            out.fltLevel[1] += modVal;
        }
    }

    if (hasVoiceLevelRow)
        out.voiceLevelScale = std::clamp(0.25f + 0.75f * voiceLevelAccum, 0.15f, 1.5f);
}

} // namespace zeta
