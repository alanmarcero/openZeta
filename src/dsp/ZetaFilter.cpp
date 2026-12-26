// SPDX-License-Identifier: MPL-2.0
#include "dsp/ZetaFilter.h"

#include <algorithm>
#include <cmath>
#include <complex>

namespace zeta {

namespace {

constexpr float kPiF = 3.14159265359f;

inline float fastTanh(float x) noexcept {
    const float a = std::abs(x);
    if (a >= 4.5f)
        return (x >= 0.0f) ? 1.0f : -1.0f;
    const float x2 = x * x;
    return x * (27.0f + x2) / (27.0f + 9.0f * x2);
}

// Evaluates 2-pole ZDF TPT SVF analog-matched transfer magnitude squared at freqHz
float svfStageMagDb(int modeLpHpBpBr, float fcHz, float kDamp, float sr, float freqHz) noexcept {
    const float nyq = 0.49f * sr;
    const float fc = std::clamp(fcHz, 16.0f, nyq);
    const float f = std::clamp(freqHz, 10.0f, nyq);
    const float g = std::tan(kPiF * fc / sr);
    const float w = std::tan(kPiF * f / sr); // Bilinear pre-warped normalized s = j * (w / g)
    const std::complex<float> s(0.0f, w / std::max(1e-6f, g));
    const std::complex<float> den = s * s + kDamp * s + 1.0f;

    std::complex<float> num(1.0f, 0.0f);
    if (modeLpHpBpBr == 1)      num = s * s;                // HP
    else if (modeLpHpBpBr == 2) num = std::max(0.35f, kDamp) * s; // Normalized BP
    else if (modeLpHpBpBr == 3) num = s * s + 1.0f;         // Notch (BR)

    const float mag = std::abs(num) / std::max(1e-7f, std::abs(den));
    return 20.0f * std::log10(std::max(1e-5f, mag));
}

void vowelFrequencies(float morph01, float sep, float& f1, float& f2, float& f3) noexcept {
    // 5 classic vowels A -> E -> I -> O -> U
    static constexpr float kF1[5] = {730.0f, 530.0f, 270.0f, 570.0f, 300.0f};
    static constexpr float kF2[5] = {1090.0f, 1840.0f, 2290.0f, 840.0f, 870.0f};
    static constexpr float kF3[5] = {2440.0f, 2480.0f, 3010.0f, 2410.0f, 2240.0f};

    const float pos = std::clamp(morph01, 0.0f, 1.0f) * 4.0f;
    const int i0 = std::clamp(static_cast<int>(pos), 0, 3);
    const int i1 = i0 + 1;
    const float t = pos - static_cast<float>(i0);
    const float shift = std::exp2(sep * 0.75f);

    f1 = (kF1[i0] + t * (kF1[i1] - kF1[i0])) * shift;
    f2 = (kF2[i0] + t * (kF2[i1] - kF2[i0])) * shift;
    f3 = (kF3[i0] + t * (kF3[i1] - kF3[i0])) * shift;
}

} // namespace

void ZetaStereoFilter::prepare(float sampleRate) noexcept {
    sr_ = (std::isfinite(sampleRate) && sampleRate >= 8000.0f) ? sampleRate : 48000.0f;
    reset();
}

void ZetaStereoFilter::reset() noexcept {
    for (auto& s : stages_)
        s.reset();
    combL_.fill(0.0f);
    combR_.fill(0.0f);
    combPos_ = 0;
}

float ZetaStereoFilter::cutoffNormToHz(float norm01, float sampleRate) noexcept {
    const float c = std::clamp(norm01, 0.0f, 1.0f);
    // 20 Hz * 1000^c -> 20 Hz at 0.0, 632 Hz at 0.5, 20,000 Hz at 1.0
    const float hz = 20.0f * std::pow(1000.0f, c);
    return std::clamp(hz, 18.0f, std::min(22000.0f, 0.475f * sampleRate));
}

void ZetaStereoFilter::processSample(float inL, float inR,
                                     float& outL, float& outR,
                                     const FilterParams& params,
                                     float cutoffModNorm,
                                     float resoModNorm,
                                     float sepModNorm,
                                     float panModNorm) noexcept {
    const auto ftype = static_cast<FilterType>(std::clamp(params.type, 0, 10));
    if (ftype == FilterType::Off) {
        outL = 0.0f;
        outR = 0.0f;
        return;
    }

    const float cut01 = std::clamp(params.cutoff + cutoffModNorm, 0.0f, 1.0f);
    const float res01 = std::clamp(params.reso + resoModNorm, 0.0f, 0.98f);
    const float sep   = std::clamp(params.separation + sepModNorm, -1.0f, 1.0f);
    const float baseHz = cutoffNormToHz(cut01, sr_);

    // Damping factor k = 1/Q: from Butterworth 1.414 down to high-Q 0.055
    const float kDamp = 2.0f - 1.945f * std::pow(res01, 0.70f);

    auto runStage = [&](SvStage& st, float fcHz, float k, int outKind, float& xL, float& xR) noexcept {
        const float fc = std::clamp(fcHz, 18.0f, 0.475f * sr_);
        const float g = std::tan(kPiF * fc / sr_);
        const float a1 = 1.0f / (1.0f + g * (g + k));
        const float a2 = g * a1;
        const float a3 = g * a2;

        const float v3L = xL - st.ic2eqL;
        const float v1L = a1 * st.ic1eqL + a2 * v3L;
        const float v2L = st.ic2eqL + a2 * st.ic1eqL + a3 * v3L;
        st.ic1eqL = 2.0f * v1L - st.ic1eqL;
        st.ic2eqL = 2.0f * v2L - st.ic2eqL;

        const float v3R = xR - st.ic2eqR;
        const float v1R = a1 * st.ic1eqR + a2 * v3R;
        const float v2R = st.ic2eqR + a2 * st.ic1eqR + a3 * v3R;
        st.ic1eqR = 2.0f * v1R - st.ic1eqR;
        st.ic2eqR = 2.0f * v2R - st.ic2eqR;

        if (outKind == 0) { // LP
            xL = v2L;
            xR = v2R;
        } else if (outKind == 1) { // HP
            xL = xL - k * v1L - v2L;
            xR = xR - k * v1R - v2R;
        } else if (outKind == 2) { // BP (constant peak gain normalized)
            const float normBp = std::max(0.40f, k);
            xL = v1L * normBp;
            xR = v1R * normBp;
        } else { // Notch (BR = LP + HP = in - k * v1)
            xL = xL - k * v1L;
            xR = xR - k * v1R;
        }
    };

    float yL = inL;
    float yR = inR;

    // Separation offsets secondary stage up to +-2 octaves (twin-peak formant/reese split)
    const float sepMult2 = std::exp2(sep * 2.0f);
    const float sepMult3 = std::exp2(-sep * 1.25f);

    switch (ftype) {
        case FilterType::Lpf12:
            runStage(stages_[0], baseHz, kDamp, 0, yL, yR);
            break;

        case FilterType::Lpf24:
            runStage(stages_[0], baseHz, kDamp, 0, yL, yR);
            runStage(stages_[1], baseHz * sepMult2, kDamp, 0, yL, yR);
            break;

        case FilterType::Lpf36:
            // Signature 36 dB/oct 6-pole ZDF cascade (72 dB/oct when Filter 1 & 2 run in Serial!)
            runStage(stages_[0], baseHz, kDamp, 0, yL, yR);
            runStage(stages_[1], baseHz * sepMult2, kDamp, 0, yL, yR);
            runStage(stages_[2], baseHz * sepMult3, std::max(0.22f, kDamp), 0, yL, yR);
            break;

        case FilterType::Hpf12:
            runStage(stages_[0], baseHz, kDamp, 1, yL, yR);
            break;

        case FilterType::Hpf24:
            runStage(stages_[0], baseHz, kDamp, 1, yL, yR);
            runStage(stages_[1], baseHz * sepMult2, kDamp, 1, yL, yR);
            break;

        case FilterType::Bpf12:
            runStage(stages_[0], baseHz, kDamp, 2, yL, yR);
            break;

        case FilterType::Bpf24: {
            // When Separation != 0, blend parallel twin-peak 12 dB bandpasses for unmistakable vocal/reese peaks;
            // when Separation == 0, cascade for steep 24 dB bandpass skirt.
            if (std::abs(sep) > 0.03f) {
                float aL = inL, aR = inR;
                float bL = inL, bR = inR;
                runStage(stages_[0], baseHz, kDamp, 2, aL, aR);
                runStage(stages_[1], baseHz * sepMult2, kDamp, 2, bL, bR);
                yL = 0.65f * (aL + bL);
                yR = 0.65f * (aR + bR);
            } else {
                runStage(stages_[0], baseHz, kDamp, 2, yL, yR);
                runStage(stages_[1], baseHz, kDamp, 2, yL, yR);
            }
            break;
        }

        case FilterType::Brf12:
            runStage(stages_[0], baseHz, kDamp, 3, yL, yR);
            break;

        case FilterType::Formant36: {
            float f1 = 500.0f, f2 = 1500.0f, f3 = 2500.0f;
            vowelFrequencies(cut01, sep, f1, f2, f3);
            const float vK = std::clamp(0.32f - 0.24f * res01, 0.06f, 0.35f);
            float b1L = inL, b1R = inR;
            float b2L = inL, b2R = inR;
            float b3L = inL, b3R = inR;
            runStage(stages_[0], f1, vK, 2, b1L, b1R);
            runStage(stages_[1], f2, vK, 2, b2L, b2R);
            runStage(stages_[2], f3, vK, 2, b3L, b3R);
            yL = b1L + 0.78f * b2L + 0.52f * b3L;
            yR = b1R + 0.78f * b2R + 0.52f * b3R;
            break;
        }

        case FilterType::ResoComb: {
            const float delaySamp = std::clamp(sr_ / std::max(30.0f, baseHz), 2.0f, static_cast<float>(kCombBufSize - 4));
            const int dInt = static_cast<int>(delaySamp);
            const float frac = delaySamp - static_cast<float>(dInt);
            const int r0 = (combPos_ - dInt + kCombBufSize) & kCombMask;
            const int r1 = (r0 - 1 + kCombBufSize) & kCombMask;
            const float tapL = combL_[static_cast<size_t>(r0)] + frac * (combL_[static_cast<size_t>(r1)] - combL_[static_cast<size_t>(r0)]);
            const float tapR = combR_[static_cast<size_t>(r0)] + frac * (combR_[static_cast<size_t>(r1)] - combR_[static_cast<size_t>(r0)]);
            const float fb = (sep < 0.0f ? -1.0f : 1.0f) * (0.35f + 0.58f * res01);
            yL = inL + fb * tapL;
            yR = inR + fb * tapR;
            combL_[static_cast<size_t>(combPos_)] = fastTanh(yL);
            combR_[static_cast<size_t>(combPos_)] = fastTanh(yR);
            combPos_ = (combPos_ + 1) & kCombMask;
            runStage(stages_[0], std::min(16000.0f, baseHz * 4.0f), 1.1f, 0, yL, yR);
            break;
        }

        case FilterType::Off:
            break;
    }

    // Per-filter Limiter / Saturation
    if (params.limiter > 0.01f) {
        const float drive = 1.0f + 3.2f * params.limiter;
        yL = fastTanh(yL * drive);
        yR = fastTanh(yR * drive);
    }

    // Stereo Pan & Output Level (0.75 = unity reference in 'z3ta' patches)
    const float gain = std::clamp(params.level, 0.0f, 1.0f) * (1.0f / 0.75f);
    const float pan = std::clamp(params.pan + panModNorm, -1.0f, 1.0f);
    const float ang = (pan + 1.0f) * 0.78539816f;
    const float gL = gain * std::cos(ang) * 1.41421356f;
    const float gR = gain * std::sin(ang) * 1.41421356f;

    outL = yL * gL;
    outR = yR * gR;
}

float ZetaStereoFilter::magnitudeResponseDb(const FilterParams& params,
                                            float sampleRate,
                                            float freqHz) noexcept {
    const auto ftype = static_cast<FilterType>(std::clamp(params.type, 0, 10));
    if (ftype == FilterType::Off)
        return 0.0f;

    const float sr = std::max(8000.0f, sampleRate);
    const float baseHz = cutoffNormToHz(params.cutoff, sr);
    const float res01 = std::clamp(params.reso, 0.0f, 0.98f);
    const float kDamp = 2.0f - 1.945f * std::pow(res01, 0.70f);
    const float sep = std::clamp(params.separation, -1.0f, 1.0f);
    const float sepMult2 = std::exp2(sep * 2.0f);
    const float sepMult3 = std::exp2(-sep * 1.25f);

    float db = 0.0f;
    switch (ftype) {
        case FilterType::Lpf12:
            db = svfStageMagDb(0, baseHz, kDamp, sr, freqHz);
            break;
        case FilterType::Lpf24:
            db = svfStageMagDb(0, baseHz, kDamp, sr, freqHz)
               + svfStageMagDb(0, baseHz * sepMult2, kDamp, sr, freqHz);
            break;
        case FilterType::Lpf36:
            db = svfStageMagDb(0, baseHz, kDamp, sr, freqHz)
               + svfStageMagDb(0, baseHz * sepMult2, kDamp, sr, freqHz)
               + svfStageMagDb(0, baseHz * sepMult3, std::max(0.22f, kDamp), sr, freqHz);
            break;
        case FilterType::Hpf12:
            db = svfStageMagDb(1, baseHz, kDamp, sr, freqHz);
            break;
        case FilterType::Hpf24:
            db = svfStageMagDb(1, baseHz, kDamp, sr, freqHz)
               + svfStageMagDb(1, baseHz * sepMult2, kDamp, sr, freqHz);
            break;
        case FilterType::Bpf12:
            db = svfStageMagDb(2, baseHz, kDamp, sr, freqHz);
            break;
        case FilterType::Bpf24:
            if (std::abs(sep) > 0.03f) {
                const float g1 = std::pow(10.0f, svfStageMagDb(2, baseHz, kDamp, sr, freqHz) * 0.05f);
                const float g2 = std::pow(10.0f, svfStageMagDb(2, baseHz * sepMult2, kDamp, sr, freqHz) * 0.05f);
                db = 20.0f * std::log10(std::max(1e-5f, 0.65f * (g1 + g2)));
            } else {
                db = 2.0f * svfStageMagDb(2, baseHz, kDamp, sr, freqHz);
            }
            break;
        case FilterType::Brf12:
            db = svfStageMagDb(3, baseHz, kDamp, sr, freqHz);
            break;
        case FilterType::Formant36: {
            float f1 = 500.0f, f2 = 1500.0f, f3 = 2500.0f;
            vowelFrequencies(params.cutoff, sep, f1, f2, f3);
            const float vK = std::clamp(0.32f - 0.24f * res01, 0.06f, 0.35f);
            const float m1 = std::pow(10.0f, svfStageMagDb(2, f1, vK, sr, freqHz) * 0.05f);
            const float m2 = 0.78f * std::pow(10.0f, svfStageMagDb(2, f2, vK, sr, freqHz) * 0.05f);
            const float m3 = 0.52f * std::pow(10.0f, svfStageMagDb(2, f3, vK, sr, freqHz) * 0.05f);
            db = 20.0f * std::log10(std::max(1e-5f, m1 + m2 + m3));
            break;
        }
        case FilterType::ResoComb: {
            const float fb = 0.35f + 0.58f * res01;
            const float omegaT = 2.0f * kPiF * freqHz / std::max(30.0f, baseHz);
            const std::complex<float> denom(1.0f - fb * std::cos(omegaT), fb * std::sin(omegaT));
            db = 20.0f * std::log10(1.0f / std::max(0.05f, std::abs(denom)));
            break;
        }
        case FilterType::Off:
            break;
    }

    const float levelScale = std::max(1e-4f, std::clamp(params.level, 0.0f, 1.0f) / 0.75f);
    return std::clamp(db + 20.0f * std::log10(levelScale), -72.0f, 36.0f);
}

} // namespace zeta
