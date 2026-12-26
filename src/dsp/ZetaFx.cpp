// SPDX-License-Identifier: MPL-2.0
#include "dsp/ZetaFx.h"

#include <algorithm>
#include <cmath>
#include <complex>

namespace zeta {

namespace {

constexpr float kTwoPiF = 6.28318530718f;

inline float fastTanh(float x) noexcept {
    const float a = std::abs(x);
    if (a >= 4.5f)
        return (x >= 0.0f) ? 1.0f : -1.0f;
    const float x2 = x * x;
    return x * (27.0f + x2) / (27.0f + 9.0f * x2);
}

struct CabProfile {
    float hpHz;
    float resLowHz;
    float resLowDb;
    float notchHz;
    float notchDb;
    float lpHz;
};

CabProfile getCabProfile(int simIdx) noexcept {
    const int idx = std::clamp(simIdx, 1, kNumCabCurves - 1) - 1;
    // 30 distinct stereo amp/cabinet resonant curves across 6 families (4x12, 2x12, 1x12, Bass, Rotary/Tape, Lo-Fi)
    static constexpr CabProfile kProfiles[30] = {
        // 1..5: 4x12 Stacks
        {85.0f,  125.0f, +4.5f, 820.0f,  -4.0f, 4800.0f},
        {95.0f,  140.0f, +3.5f, 950.0f,  -2.5f, 4300.0f},
        {110.0f, 155.0f, +3.0f, 700.0f,  -3.5f, 5200.0f},
        {78.0f,  118.0f, +5.5f, 650.0f,  -7.5f, 5000.0f},
        {72.0f,  110.0f, +4.8f, 1100.0f, -3.5f, 3600.0f},
        // 6..10: 2x12 Combos
        {92.0f,  145.0f, +2.8f, 780.0f,  -2.8f, 5800.0f},
        {105.0f, 165.0f, +3.2f, 1150.0f, +2.5f, 5400.0f},
        {75.0f,  120.0f, +3.0f, 550.0f,  -4.5f, 6600.0f},
        {98.0f,  150.0f, +2.5f, 900.0f,  -1.8f, 4900.0f},
        {115.0f, 180.0f, +2.2f, 1800.0f, +3.5f, 7200.0f},
        // 11..15: 1x12 / 1x10 / 1x8 Boutique
        {120.0f, 190.0f, +3.4f, 980.0f,  -2.2f, 5500.0f},
        {135.0f, 215.0f, +3.8f, 1250.0f, +2.0f, 5100.0f},
        {155.0f, 245.0f, +3.2f, 1400.0f, -2.5f, 6000.0f},
        {68.0f,  105.0f, +4.2f, 620.0f,  -3.0f, 3900.0f},
        {190.0f, 310.0f, +4.0f, 1650.0f, +2.8f, 4600.0f},
        // 16..20: Bass Cabinets
        {42.0f,  78.0f,  +5.0f, 420.0f,  -3.5f, 3800.0f},
        {55.0f,  98.0f,  +4.2f, 520.0f,  -2.8f, 5600.0f},
        {35.0f,  62.0f,  +6.0f, 350.0f,  -4.5f, 2800.0f},
        {60.0f,  112.0f, +3.8f, 720.0f,  +2.5f, 7400.0f},
        {32.0f,  56.0f,  +6.5f, 280.0f,  -5.0f, 2100.0f},
        // 21..25: Rotary, Tape, Tube, Vinyl
        {130.0f, 260.0f, +2.8f, 1500.0f, +3.8f, 4400.0f},
        {65.0f,  115.0f, +4.0f, 800.0f,  -3.0f, 2900.0f},
        {38.0f,  85.0f,  +2.6f, 3200.0f, +2.2f, 11500.0f},
        {48.0f,  102.0f, +3.2f, 2400.0f, +2.8f, 9200.0f},
        {170.0f, 340.0f, +2.5f, 1900.0f, +3.0f, 3400.0f},
        // 26..30: Radio / Telephone / Megaphone / Acoustic / Wide Stage
        {280.0f, 480.0f, +3.5f, 2100.0f, +4.5f, 3100.0f},
        {420.0f, 750.0f, +4.0f, 1850.0f, +6.0f, 2650.0f},
        {540.0f, 950.0f, +5.5f, 2400.0f, +6.5f, 3600.0f},
        {82.0f,  195.0f, +4.5f, 720.0f,  -5.5f, 10500.0f},
        {45.0f,  95.0f,  +3.0f, 4800.0f, +3.5f, 14000.0f}
    };
    return kProfiles[idx];
}

float readLinearVec(const std::vector<float>& buf, int writePos, float delaySamp) noexcept {
    const int n = static_cast<int>(buf.size());
    if (n < 4)
        return 0.0f;
    const float clamped = std::clamp(delaySamp, 1.0f, static_cast<float>(n - 3));
    const int dInt = static_cast<int>(clamped);
    const float frac = clamped - static_cast<float>(dInt);
    int r0 = writePos - dInt;
    while (r0 < 0) r0 += n;
    const int r1 = (r0 == 0) ? (n - 1) : (r0 - 1);
    return buf[static_cast<size_t>(r0)] + frac * (buf[static_cast<size_t>(r1)] - buf[static_cast<size_t>(r0)]);
}

} // namespace

// ============================================================================
// Biquad Helpers
// ============================================================================

void ZetaFxRack::Biquad::setPeaking(float sr, float freqHz, float q, float gainDb) noexcept {
    if (std::abs(gainDb) < 0.05f) {
        setBypass();
        return;
    }
    const float f = std::clamp(freqHz, 20.0f, 0.46f * sr);
    const float A = std::pow(10.0f, gainDb / 40.0f);
    const float w0 = kTwoPiF * f / sr;
    const float cosW = std::cos(w0);
    const float alpha = std::sin(w0) / (2.0f * std::max(0.25f, q));

    const float bb0 = 1.0f + alpha * A;
    const float bb1 = -2.0f * cosW;
    const float bb2 = 1.0f - alpha * A;
    const float aa0 = 1.0f + alpha / A;
    const float aa1 = -2.0f * cosW;
    const float aa2 = 1.0f - alpha / A;
    const float invA0 = 1.0f / aa0;

    b0 = bb0 * invA0;
    b1 = bb1 * invA0;
    b2 = bb2 * invA0;
    a1 = aa1 * invA0;
    a2 = aa2 * invA0;
}

void ZetaFxRack::Biquad::setLowPass(float sr, float freqHz, float q) noexcept {
    const float f = std::clamp(freqHz, 40.0f, 0.46f * sr);
    const float w0 = kTwoPiF * f / sr;
    const float cosW = std::cos(w0);
    const float alpha = std::sin(w0) / (2.0f * std::max(0.35f, q));
    const float aa0 = 1.0f + alpha;
    const float invA0 = 1.0f / aa0;

    b0 = (0.5f * (1.0f - cosW)) * invA0;
    b1 = (1.0f - cosW) * invA0;
    b2 = b0;
    a1 = (-2.0f * cosW) * invA0;
    a2 = (1.0f - alpha) * invA0;
}

void ZetaFxRack::Biquad::setHighPass(float sr, float freqHz, float q) noexcept {
    const float f = std::clamp(freqHz, 20.0f, 0.45f * sr);
    const float w0 = kTwoPiF * f / sr;
    const float cosW = std::cos(w0);
    const float alpha = std::sin(w0) / (2.0f * std::max(0.35f, q));
    const float aa0 = 1.0f + alpha;
    const float invA0 = 1.0f / aa0;

    b0 = (0.5f * (1.0f + cosW)) * invA0;
    b1 = -(1.0f + cosW) * invA0;
    b2 = b0;
    a1 = (-2.0f * cosW) * invA0;
    a2 = (1.0f - alpha) * invA0;
}

float ZetaFxRack::Biquad::magDbAt(float sr, float freqHz) const noexcept {
    const float w = kTwoPiF * std::clamp(freqHz, 15.0f, 0.48f * sr) / sr;
    const std::complex<float> z1(std::cos(-w), std::sin(-w));
    const std::complex<float> z2(std::cos(-2.0f * w), std::sin(-2.0f * w));
    const std::complex<float> num = b0 + b1 * z1 + b2 * z2;
    const std::complex<float> den = 1.0f + a1 * z1 + a2 * z2;
    const float mag = std::abs(num) / std::max(1e-6f, std::abs(den));
    return 20.0f * std::log10(std::max(1e-5f, mag));
}

// ============================================================================
// ZetaFxRack
// ============================================================================

float ZetaFxRack::eqBandCenterHz(int band0to6, int eqMode) noexcept {
    static constexpr float kBaseHz[kNumEqBands] = {
        63.0f, 160.0f, 400.0f, 1000.0f, 2500.0f, 6300.0f, 15000.0f
    };
    static constexpr float kModeShift[13] = {
        1.0f, 1.0f, 0.85f, 1.18f, 0.68f, 1.35f, 0.55f,
        0.92f, 0.78f, 1.25f, 0.62f, 1.42f, 1.55f
    };
    const int b = std::clamp(band0to6, 0, kNumEqBands - 1);
    const int m = std::clamp(eqMode, 0, 12);
    return std::clamp(kBaseHz[b] * kModeShift[m], 30.0f, 19500.0f);
}

void ZetaFxRack::prepare(double sampleRate) noexcept {
    sr_ = (std::isfinite(sampleRate) && sampleRate >= 8000.0) ? static_cast<float>(sampleRate) : 48000.0f;

    const int modSamples = std::max(2048, static_cast<int>(std::ceil(sr_ * 0.08f)));
    modBufL_.assign(static_cast<size_t>(modSamples), 0.0f);
    modBufR_.assign(static_cast<size_t>(modSamples), 0.0f);

    const int maxDelaySamples = std::max(8192, static_cast<int>(std::ceil(sr_ * 2.6f)));
    delayBufL_.assign(static_cast<size_t>(maxDelaySamples), 0.0f);
    delayBufR_.assign(static_cast<size_t>(maxDelaySamples), 0.0f);

    static constexpr int kCombBase[kNumCombs] = {1116, 1188, 1277, 1356, 1422, 1491, 1557, 1617};
    static constexpr int kApBase[kNumAllpass] = {556, 441, 341, 225};
    const float scale = sr_ / 44100.0f;

    for (int i = 0; i < kNumCombs; ++i) {
        const int lenL = std::max(64, static_cast<int>(std::lround(static_cast<float>(kCombBase[i]) * scale)));
        const int lenR = std::max(64, static_cast<int>(std::lround(static_cast<float>(kCombBase[i] + 23) * scale)));
        revCombL_[static_cast<size_t>(i)].assign(static_cast<size_t>(lenL), 0.0f);
        revCombR_[static_cast<size_t>(i)].assign(static_cast<size_t>(lenR), 0.0f);
    }
    for (int i = 0; i < kNumAllpass; ++i) {
        const int lenL = std::max(32, static_cast<int>(std::lround(static_cast<float>(kApBase[i]) * scale)));
        const int lenR = std::max(32, static_cast<int>(std::lround(static_cast<float>(kApBase[i] + 19) * scale)));
        revApL_[static_cast<size_t>(i)].assign(static_cast<size_t>(lenL), 0.0f);
        revApR_[static_cast<size_t>(i)].assign(static_cast<size_t>(lenR), 0.0f);
    }

    cachedEqMode_ = -1;
    cachedCabSim_ = -1;
    cachedEqBands_.fill(-999.0f);
    reset();
}

void ZetaFxRack::reset() noexcept {
    distToneL_ = distToneR_ = 0.0f;
    decimHoldL_ = decimHoldR_ = 0.0f;
    decimPhase_ = 0.0f;

    std::fill(modBufL_.begin(), modBufL_.end(), 0.0f);
    std::fill(modBufR_.begin(), modBufR_.end(), 0.0f);
    modWritePos_ = 0;
    phaserL_.fill(0.0f);
    phaserR_.fill(0.0f);
    modFbL_ = modFbR_ = 0.0f;

    compEnv_ = 0.0f;

    std::fill(delayBufL_.begin(), delayBufL_.end(), 0.0f);
    std::fill(delayBufR_.begin(), delayBufR_.end(), 0.0f);
    delayWritePos_ = 0;
    dlyLpL_ = dlyLpR_ = dlyHpL_ = dlyHpR_ = 0.0f;
    dlyMixSmooth_ = 0.0f;
    dlyMixInit_ = false;

    for (auto& c : revCombL_) std::fill(c.begin(), c.end(), 0.0f);
    for (auto& c : revCombR_) std::fill(c.begin(), c.end(), 0.0f);
    for (auto& a : revApL_) std::fill(a.begin(), a.end(), 0.0f);
    for (auto& a : revApR_) std::fill(a.begin(), a.end(), 0.0f);
    revCombPosL_.fill(0);
    revCombPosR_.fill(0);
    revCombLpL_.fill(0.0f);
    revCombLpR_.fill(0.0f);
    revApPosL_.fill(0);
    revApPosR_.fill(0);
    revHpL_ = revHpR_ = 0.0f;

    for (auto& b : eqBiquads_) b.resetState();
    for (auto& b : simBiquads_) b.resetState();
    eqSmoothInit_ = false;
}

void ZetaFxRack::updateEqAndSimCoeffs(const FxParams& fx, float eqLowMod, float eqHighMod) noexcept {
    if (!eqSmoothInit_) {
        eqSmoothBands_ = fx.eqBands;
        eqSmoothInit_ = true;
    }
    bool eqDirty = (fx.eqMode != cachedEqMode_)
                || (std::abs(eqLowMod) > 0.0005f)
                || (std::abs(eqHighMod) > 0.0005f);
    if (!eqDirty) {
        for (size_t i = 0; i < kNumEqBands; ++i) {
            if (std::abs(eqSmoothBands_[i] - cachedEqBands_[i]) > 0.0001f) {
                eqDirty = true;
                break;
            }
        }
    }

    if (eqDirty) {
        cachedEqMode_ = fx.eqMode;
        cachedEqBands_ = eqSmoothBands_;
        if (fx.eqMode <= 0) {
            for (auto& b : eqBiquads_) b.setBypass();
        } else {
            for (int i = 0; i < kNumEqBands; ++i) {
                float norm = std::clamp(eqSmoothBands_[static_cast<size_t>(i)], 0.0f, 1.0f);
                if (i <= 1) norm = std::clamp(norm + 0.5f * eqLowMod, 0.0f, 1.0f);
                if (i >= 5) norm = std::clamp(norm + 0.5f * eqHighMod, 0.0f, 1.0f);
                const float gainDb = (norm - 0.5f) * 24.0f; // -12..+12 dB
                const float fc = eqBandCenterHz(i, fx.eqMode);
                eqBiquads_[static_cast<size_t>(i)].setPeaking(sr_, fc, 1.15f, gainDb);
            }
        }
    }

    if (fx.cabSim != cachedCabSim_) {
        cachedCabSim_ = fx.cabSim;
        if (fx.cabSim <= 0) {
            for (auto& b : simBiquads_) b.setBypass();
        } else {
            const CabProfile cp = getCabProfile(fx.cabSim);
            simBiquads_[0].setHighPass(sr_, cp.hpHz, 0.75f);
            simBiquads_[1].setPeaking(sr_, cp.resLowHz, 1.45f, cp.resLowDb);
            simBiquads_[2].setPeaking(sr_, cp.notchHz, 1.25f, cp.notchDb);
            simBiquads_[3].setLowPass(sr_, cp.lpHz, 0.85f);
        }
    }
}

float ZetaFxRack::computeEqSimResponseDb(const FxParams& fx,
                                         float sampleRate,
                                         float freqHz) noexcept {
    const float sr = std::max(8000.0f, sampleRate);
    float totalDb = 0.0f;

    if (fx.eqMode > 0) {
        for (int i = 0; i < kNumEqBands; ++i) {
            const float gainDb = (std::clamp(fx.eqBands[static_cast<size_t>(i)], 0.0f, 1.0f) - 0.5f) * 24.0f;
            Biquad bq;
            bq.setPeaking(sr, eqBandCenterHz(i, fx.eqMode), 1.15f, gainDb);
            totalDb += bq.magDbAt(sr, freqHz);
        }
    }

    if (fx.cabSim > 0) {
        const CabProfile cp = getCabProfile(fx.cabSim);
        Biquad b0, b1, b2, b3;
        b0.setHighPass(sr, cp.hpHz, 0.75f);
        b1.setPeaking(sr, cp.resLowHz, 1.45f, cp.resLowDb);
        b2.setPeaking(sr, cp.notchHz, 1.25f, cp.notchDb);
        b3.setLowPass(sr, cp.lpHz, 0.85f);
        totalDb += b0.magDbAt(sr, freqHz) + b1.magDbAt(sr, freqHz)
                 + b2.magDbAt(sr, freqHz) + b3.magDbAt(sr, freqHz);
    }

    return std::clamp(totalDb, -36.0f, 24.0f);
}

void ZetaFxRack::process(float* left, float* right, int numSamples,
                         const FxParams& fx,
                         const ModTargets& globalFxMod,
                         double bpm) noexcept {
    if (left == nullptr || numSamples <= 0)
        return;
    if (right == nullptr)
        right = left;

    // ------------------------------------------------------------------------
    // 1. Distortion / Decimator
    // ------------------------------------------------------------------------
    if (fx.distMode > 0) {
        const float drive = std::clamp(fx.distDrive + globalFxMod.fxDistDrive, 0.0f, 1.0f);
        const float gain = 1.0f + drive * 14.0f;
        const float toneAlpha = 0.04f + 0.92f * std::clamp(fx.distTone, 0.0f, 1.0f);
        const float outLvl = std::clamp(fx.distLevel, 0.0f, 1.0f) * 1.1f;
        const float decimStep = 1.0f / (1.0f + drive * 31.0f);

        for (int i = 0; i < numSamples; ++i) {
            float l = left[i];
            float r = right[i];

            switch (fx.distMode) {
                case 1: // Soft Overdrive
                    l = fastTanh(l * gain) / std::max(0.55f, fastTanh(gain * 0.5f));
                    r = fastTanh(r * gain) / std::max(0.55f, fastTanh(gain * 0.5f));
                    break;
                case 2: // Tube Asymmetric
                    l = fastTanh(l * gain + 0.18f * drive) - 0.16f * drive;
                    r = fastTanh(r * gain + 0.18f * drive) - 0.16f * drive;
                    break;
                case 3: // Hard Clip
                    l = std::clamp(l * gain * 0.7f, -0.92f, 0.92f);
                    r = std::clamp(r * gain * 0.7f, -0.92f, 0.92f);
                    break;
                case 4: // Heavy Metal
                    l = fastTanh(std::clamp(l * gain * 1.4f, -1.3f, 1.3f) * 1.5f);
                    r = fastTanh(std::clamp(r * gain * 1.4f, -1.3f, 1.3f) * 1.5f);
                    break;
                case 5: // Decimator (Sample-Rate & Bit Crush)
                    decimPhase_ += decimStep;
                    if (decimPhase_ >= 1.0f) {
                        decimPhase_ -= 1.0f;
                        decimHoldL_ = std::round(l * 32.0f) / 32.0f;
                        decimHoldR_ = std::round(r * 32.0f) / 32.0f;
                    }
                    l = decimHoldL_;
                    r = decimHoldR_;
                    break;
                case 6: // Wavefold
                default:
                    l = std::sin(l * (1.0f + drive * 4.5f) * 1.5707963f);
                    r = std::sin(r * (1.0f + drive * 4.5f) * 1.5707963f);
                    break;
            }

            distToneL_ += toneAlpha * (l - distToneL_);
            distToneR_ += toneAlpha * (r - distToneR_);
            left[i]  = distToneL_ * outLvl;
            right[i] = distToneR_ * outLvl;
        }
    }

    // ------------------------------------------------------------------------
    // 2. 6-Voice Modulator (Mono / Stereo / 6-Voice Chorus, Flanger, Quad Phaser)
    // ------------------------------------------------------------------------
    const float masterMixMod = globalFxMod.fxMasterMix * 0.5f;
    const float modMix = std::clamp(fx.modMix + globalFxMod.fxModMix + masterMixMod, 0.0f, 1.0f);
    if (fx.modMode > 0 && modMix > 0.002f && !modBufL_.empty()) {
        const float rateNorm = std::clamp(fx.modRate + globalFxMod.fxModRate, 0.0f, 1.0f);
        const float rateHz = 0.08f + 5.8f * rateNorm * rateNorm;
        const float depth = std::clamp(fx.modDepth, 0.0f, 1.0f);
        const float fb = std::clamp(fx.modFeedback, -0.82f, 0.82f);
        const int bufN = static_cast<int>(modBufL_.size());

        for (int i = 0; i < numSamples; ++i) {
            const float dryL = left[i];
            const float dryR = right[i];

            for (int v = 0; v < 6; ++v) {
                modPhases_[static_cast<size_t>(v)] += (rateHz * (1.0f + 0.07f * static_cast<float>(v))) / sr_;
                if (modPhases_[static_cast<size_t>(v)] >= 1.0f)
                    modPhases_[static_cast<size_t>(v)] -= 1.0f;
            }

            float wetL = 0.0f;
            float wetR = 0.0f;

            if (fx.modMode == 5) {
                // 4-Stage Stereo Quad Phaser
                const float lfoL = std::sin(modPhases_[0] * kTwoPiF);
                const float lfoR = std::cos(modPhases_[0] * kTwoPiF);
                const float gL = std::clamp(0.18f + 0.65f * depth * (0.5f + 0.5f * lfoL), 0.05f, 0.92f);
                const float gR = std::clamp(0.18f + 0.65f * depth * (0.5f + 0.5f * lfoR), 0.05f, 0.92f);
                float xL = dryL + fb * modFbL_;
                float xR = dryR + fb * modFbR_;
                for (int s = 0; s < 4; ++s) {
                    const float yL = -gL * xL + phaserL_[static_cast<size_t>(s)];
                    phaserL_[static_cast<size_t>(s)] = xL + gL * yL;
                    xL = yL;
                    const float yR = -gR * xR + phaserR_[static_cast<size_t>(s)];
                    phaserR_[static_cast<size_t>(s)] = xR + gR * yR;
                    xR = yR;
                }
                modFbL_ = fastTanh(xL);
                modFbR_ = fastTanh(xR);
                wetL = xL;
                wetR = xR;
            } else {
                modBufL_[static_cast<size_t>(modWritePos_)] = dryL + fb * modFbL_;
                modBufR_[static_cast<size_t>(modWritePos_)] = dryR + fb * modFbR_;

                if (fx.modMode == 4) {
                    // Stereo Flanger (1.5..7.5 ms)
                    const float baseSmp = 0.0022f * sr_;
                    const float modSmp  = 0.0045f * depth * sr_;
                    wetL = readLinearVec(modBufL_, modWritePos_, baseSmp + modSmp * (0.5f + 0.5f * std::sin(modPhases_[0] * kTwoPiF)));
                    wetR = readLinearVec(modBufR_, modWritePos_, baseSmp + modSmp * (0.5f + 0.5f * std::cos(modPhases_[0] * kTwoPiF)));
                    modFbL_ = fastTanh(wetL);
                    modFbR_ = fastTanh(wetR);
                } else if (fx.modMode == 3) {
                    // Signature 6-Voice Stereo Ensemble Chorus
                    static constexpr float kBaseMs[6] = {9.5f, 13.2f, 16.8f, 20.4f, 24.1f, 28.3f};
                    static constexpr float kPan[6]    = {-0.9f, 0.9f, -0.55f, 0.55f, -0.2f, 0.2f};
                    const float modSmp = 0.0055f * depth * sr_;
                    for (int v = 0; v < 6; ++v) {
                        const float dSmp = kBaseMs[v] * 0.001f * sr_ + modSmp * std::sin(modPhases_[static_cast<size_t>(v)] * kTwoPiF);
                        const float src = (v & 1)
                            ? readLinearVec(modBufR_, modWritePos_, dSmp)
                            : readLinearVec(modBufL_, modWritePos_, dSmp);
                        const float p = kPan[v];
                        wetL += src * (0.5f * (1.0f - p)) * 0.48f;
                        wetR += src * (0.5f * (1.0f + p)) * 0.48f;
                    }
                    modFbL_ = wetL * 0.35f;
                    modFbR_ = wetR * 0.35f;
                } else {
                    // Mono / Stereo 2-Voice Chorus
                    const float baseSmp = 0.013f * sr_;
                    const float modSmp  = 0.006f * depth * sr_;
                    wetL = readLinearVec(modBufL_, modWritePos_, baseSmp + modSmp * std::sin(modPhases_[0] * kTwoPiF));
                    wetR = (fx.modMode == 1)
                        ? wetL
                        : readLinearVec(modBufR_, modWritePos_, baseSmp + modSmp * std::cos(modPhases_[0] * kTwoPiF));
                    modFbL_ = wetL * 0.25f;
                    modFbR_ = wetR * 0.25f;
                }

                modWritePos_ = (modWritePos_ + 1) % bufN;
            }

            left[i]  = dryL * (1.0f - 0.45f * modMix) + wetL * modMix;
            right[i] = dryR * (1.0f - 0.45f * modMix) + wetR * modMix;
        }
    }

    // ------------------------------------------------------------------------
    // 3. 3-Mode Stereo Compressor (Fast / Mid / Slow)
    // ------------------------------------------------------------------------
    if (fx.compMode > 0) {
        static constexpr float kAtkSec[4] = {0.005f, 0.0015f, 0.008f, 0.025f};
        static constexpr float kRelSec[4] = {0.080f, 0.045f,  0.130f, 0.320f};
        const int m = std::clamp(fx.compMode, 1, 3);
        const float atkC = std::exp(-1.0f / std::max(1.0f, sr_ * kAtkSec[m]));
        const float relC = std::exp(-1.0f / std::max(1.0f, sr_ * kRelSec[m]));
        const float threshDb = -34.0f + 32.0f * std::clamp(fx.compThreshold, 0.0f, 1.0f);
        const float ratio = 1.5f + 10.5f * std::clamp(fx.compRatio, 0.0f, 1.0f);
        const float makeup = std::pow(10.0f, (std::clamp(fx.compGain, 0.0f, 1.0f) * 14.0f) / 20.0f);

        for (int i = 0; i < numSamples; ++i) {
            const float pk = std::max(std::abs(left[i]), std::abs(right[i]));
            const float coeff = (pk > compEnv_) ? atkC : relC;
            compEnv_ = pk + coeff * (compEnv_ - pk);
            const float envDb = 20.0f * std::log10(std::max(1e-5f, compEnv_));
            float gainLin = makeup;
            if (envDb > threshDb) {
                const float over = envDb - threshDb;
                const float redDb = over * (1.0f - 1.0f / ratio);
                gainLin *= std::pow(10.0f, -redDb / 20.0f);
            }
            left[i]  *= gainLin;
            right[i] *= gainLin;
        }
    }

    // ------------------------------------------------------------------------
    // 4. Stereo Tempo Delay
    // ------------------------------------------------------------------------
    const float dlyMixTarget = (fx.delayMode > 0)
        ? std::clamp(fx.delayMix + globalFxMod.fxDelayMix + masterMixMod, 0.0f, 1.0f)
        : 0.0f;
    if (!dlyMixInit_) {
        dlyMixSmooth_ = dlyMixTarget;
        dlyMixInit_ = true;
    }
    if ((fx.delayMode > 0 || dlyMixSmooth_ > 0.0002f) && (dlyMixTarget > 0.0002f || dlyMixSmooth_ > 0.0002f) && !delayBufL_.empty()) {
        const float dlyMixAlpha = 1.0f - std::exp(-1.0f / std::max(1.0f, 0.010f * sr_));
        const float safeBpm = static_cast<float>(std::clamp(bpm, 40.0, 260.0));
        const float beatSec = 60.0f / safeBpm;
        static constexpr float kDlyBeats[16] = {
            0.125f, 0.1667f, 0.25f, 0.3333f, 0.375f, 0.5f, 0.6667f, 0.75f,
            1.0f,   1.3333f, 1.5f,  2.0f,    3.0f,   4.0f, 0.5f,    0.75f
        };
        const float secL = std::clamp(beatSec * kDlyBeats[std::clamp(fx.delaySyncL, 0, 15)], 0.015f, 2.4f);
        const float secR = std::clamp(beatSec * kDlyBeats[std::clamp(fx.delaySyncR, 0, 15)], 0.015f, 2.4f);
        const int maxSmp = static_cast<int>(delayBufL_.size()) - 4;
        const float smpL = std::clamp(secL * sr_, 4.0f, static_cast<float>(maxSmp));
        const float smpR = std::clamp(secR * sr_, 4.0f, static_cast<float>(maxSmp));
        const float fb = std::clamp(fx.delayFeedback + globalFxMod.fxDelayFbk, 0.0f, 0.90f);
        const float lpAlpha = 0.08f + 0.88f * std::clamp(fx.delayHighCut + globalFxMod.fxDelayTone, 0.0f, 1.0f);
        const float hpAlpha = 0.002f + 0.16f * std::clamp(fx.delayLowCut, 0.0f, 1.0f);
        const int dSize = static_cast<int>(delayBufL_.size());

        for (int i = 0; i < numSamples; ++i) {
            dlyMixSmooth_ += dlyMixAlpha * (dlyMixTarget - dlyMixSmooth_);
            const float tapL = readLinearVec(delayBufL_, delayWritePos_, smpL);
            const float tapR = readLinearVec(delayBufR_, delayWritePos_, smpR);

            dlyLpL_ += lpAlpha * (tapL - dlyLpL_);
            dlyLpR_ += lpAlpha * (tapR - dlyLpR_);
            dlyHpL_ += hpAlpha * (dlyLpL_ - dlyHpL_);
            dlyHpR_ += hpAlpha * (dlyLpR_ - dlyHpR_);
            const float fltL = dlyLpL_ - dlyHpL_;
            const float fltR = dlyLpR_ - dlyHpR_;

            const float inL = left[i];
            const float inR = right[i];

            if (fx.delayMode == 3 || fx.delayMode == 4) {
                // Ping-Pong / Cross Stereo Delay
                const float monoIn = 0.5f * (inL + inR);
                delayBufL_[static_cast<size_t>(delayWritePos_)] = monoIn + fltR * fb;
                delayBufR_[static_cast<size_t>(delayWritePos_)] = fltL * fb;
            } else if (fx.delayMode == 1) {
                const float monoIn = 0.5f * (inL + inR);
                delayBufL_[static_cast<size_t>(delayWritePos_)] = monoIn + fltL * fb;
                delayBufR_[static_cast<size_t>(delayWritePos_)] = monoIn + fltL * fb;
            } else {
                delayBufL_[static_cast<size_t>(delayWritePos_)] = inL + fltL * fb;
                delayBufR_[static_cast<size_t>(delayWritePos_)] = inR + fltR * fb;
            }

            delayWritePos_ = (delayWritePos_ + 1) % dSize;
            left[i]  = inL + fltL * dlyMixSmooth_;
            right[i] = inR + fltR * dlyMixSmooth_;
        }
    }

    // ------------------------------------------------------------------------
    // 5. 4-Mode Stereo Reverb (Small Room, Mid Hall, Big Hall, Lush Plate)
    // ------------------------------------------------------------------------
    const float revMix = std::clamp(fx.revMix + globalFxMod.fxRevMix + masterMixMod, 0.0f, 1.0f);
    if (fx.revMode > 0 && revMix > 0.002f && !revCombL_[0].empty()) {
        static constexpr float kModeSizeBase[5] = {0.7f, 0.66f, 0.76f, 0.84f, 0.80f};
        const float size01 = std::clamp(fx.revSize + globalFxMod.fxRevSize, 0.0f, 1.0f);
        const float fb = std::clamp(kModeSizeBase[std::clamp(fx.revMode, 1, 4)] + 0.14f * size01, 0.50f, 0.965f);
        const float damp = std::clamp(0.12f + 0.78f * std::clamp(fx.revDamp + globalFxMod.fxRevDamp, 0.0f, 1.0f), 0.05f, 0.92f);
        const float hpAlpha = 0.002f + 0.12f * std::clamp(fx.revLowCut, 0.0f, 1.0f);

        for (int i = 0; i < numSamples; ++i) {
            const float inMono = (left[i] + right[i]) * 0.16f;
            revHpL_ += hpAlpha * (inMono - revHpL_);
            const float revIn = inMono - revHpL_;

            float outL = 0.0f;
            float outR = 0.0f;
            for (int c = 0; c < kNumCombs; ++c) {
                const size_t ci = static_cast<size_t>(c);
                auto& bL = revCombL_[ci];
                auto& bR = revCombR_[ci];
                const float yL = bL[static_cast<size_t>(revCombPosL_[ci])];
                const float yR = bR[static_cast<size_t>(revCombPosR_[ci])];

                revCombLpL_[ci] = yL * (1.0f - damp) + revCombLpL_[ci] * damp;
                revCombLpR_[ci] = yR * (1.0f - damp) + revCombLpR_[ci] * damp;
                bL[static_cast<size_t>(revCombPosL_[ci])] = revIn + revCombLpL_[ci] * fb;
                bR[static_cast<size_t>(revCombPosR_[ci])] = revIn + revCombLpR_[ci] * fb;

                revCombPosL_[ci] = (revCombPosL_[ci] + 1) % static_cast<int>(bL.size());
                revCombPosR_[ci] = (revCombPosR_[ci] + 1) % static_cast<int>(bR.size());
                outL += yL;
                outR += yR;
            }

            for (int a = 0; a < kNumAllpass; ++a) {
                const size_t ai = static_cast<size_t>(a);
                auto& aL = revApL_[ai];
                auto& aR = revApR_[ai];
                const float bufL = aL[static_cast<size_t>(revApPosL_[ai])];
                const float bufR = aR[static_cast<size_t>(revApPosR_[ai])];
                const float vnL = outL + 0.5f * bufL;
                const float vnR = outR + 0.5f * bufR;
                aL[static_cast<size_t>(revApPosL_[ai])] = vnL;
                aR[static_cast<size_t>(revApPosR_[ai])] = vnR;
                outL = bufL - 0.5f * vnL;
                outR = bufR - 0.5f * vnR;
                revApPosL_[ai] = (revApPosL_[ai] + 1) % static_cast<int>(aL.size());
                revApPosR_[ai] = (revApPosR_[ai] + 1) % static_cast<int>(aR.size());
            }

            left[i]  = left[i] * (1.0f - 0.35f * revMix) + outL * revMix;
            right[i] = right[i] * (1.0f - 0.35f * revMix) + outR * revMix;
        }
    }

    // ------------------------------------------------------------------------
    // 6. 7-Band Graphic EQ + 30-Curve Stereo Amp/Cabinet Simulator
    // ------------------------------------------------------------------------
    if (fx.eqMode > 0 || fx.cabSim > 0) {
        if (!eqSmoothInit_) {
            eqSmoothBands_ = fx.eqBands;
            eqSmoothInit_ = true;
        }
        constexpr int kEqStep = 16;
        const float eqAlpha = 1.0f - std::exp(-static_cast<float>(kEqStep) / std::max(1.0f, 0.012f * sr_));
        for (int base = 0; base < numSamples; base += kEqStep) {
            const int chunk = std::min(kEqStep, numSamples - base);
            for (size_t b = 0; b < kNumEqBands; ++b)
                eqSmoothBands_[b] += eqAlpha * (fx.eqBands[b] - eqSmoothBands_[b]);
            updateEqAndSimCoeffs(fx, globalFxMod.fxEqLow, globalFxMod.fxEqHigh);

            for (int i = base; i < base + chunk; ++i) {
                float l = left[i];
                float r = right[i];
                if (fx.eqMode > 0) {
                    for (auto& bq : eqBiquads_)
                        bq.processStereo(l, r);
                }
                if (fx.cabSim > 0) {
                    const float cabMix = std::clamp(1.0f + globalFxMod.fxCabMix, 0.0f, 1.0f);
                    float cabL = l;
                    float cabR = r;
                    for (auto& bq : simBiquads_)
                        bq.processStereo(cabL, cabR);
                    cabL = fastTanh(cabL * 1.15f);
                    cabR = fastTanh(cabR * 1.15f);
                    l = l + cabMix * (cabL - l);
                    r = r + cabMix * (cabR - r);
                }
                left[i]  = l;
                right[i] = r;
            }
        }
    }
}

} // namespace zeta
