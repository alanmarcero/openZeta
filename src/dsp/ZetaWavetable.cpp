// SPDX-License-Identifier: MPL-2.0
#include "dsp/ZetaWavetable.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace zeta {

namespace {

constexpr float kTwoPiF = 6.28318530718f;
constexpr float kPiF    = 3.14159265359f;

void normalizeCycle(float* buf, int n) noexcept {
    double mean = 0.0;
    for (int i = 0; i < n; ++i)
        mean += static_cast<double>(buf[i]);
    mean /= static_cast<double>(n);

    float peak = 0.0f;
    for (int i = 0; i < n; ++i) {
        buf[i] -= static_cast<float>(mean);
        peak = std::max(peak, std::abs(buf[i]));
    }
    if (peak > 1e-6f) {
        const float inv = 1.0f / peak;
        for (int i = 0; i < n; ++i)
            buf[i] *= inv;
    }
}

float readLinearCycle(const float* buf, float phase01) noexcept {
    float p = phase01 - std::floor(phase01);
    const float pos = p * static_cast<float>(kWaveSize);
    const int i0 = static_cast<int>(pos) & kWaveMask;
    const int i1 = (i0 + 1) & kWaveMask;
    const float frac = pos - std::floor(pos);
    return buf[i0] + frac * (buf[i1] - buf[i0]);
}

} // namespace

ZetaWaveLibrary::ZetaWaveLibrary()
    : protos_(std::make_unique<ProtoBank>()) {
    buildFactoryPrototypes();
}

const float* ZetaWaveLibrary::getPrototype(int waveIdx) const noexcept {
    const int clamped = std::clamp(waveIdx, 0, kTotalWaveforms - 1);
    return (*protos_)[static_cast<size_t>(clamped)].data();
}

bool ZetaWaveLibrary::hasCustomUserWave(int slot0to5) const noexcept {
    if (slot0to5 < 0 || slot0to5 >= kNumUserWaves)
        return false;
    return userLoaded_[static_cast<size_t>(slot0to5)];
}

void ZetaWaveLibrary::setUserWave(int slot0to5, const float* samples, int numSamples) noexcept {
    if (slot0to5 < 0 || slot0to5 >= kNumUserWaves || samples == nullptr || numSamples < 4)
        return;

    auto& dst = (*protos_)[static_cast<size_t>(kNumFactoryWaves + slot0to5)];
    for (int i = 0; i < kWaveSize; ++i) {
        const float pos = (static_cast<float>(i) / static_cast<float>(kWaveSize)) * static_cast<float>(numSamples);
        const int i0 = std::clamp(static_cast<int>(pos), 0, numSamples - 1);
        const int i1 = (i0 + 1) % numSamples;
        const float frac = pos - std::floor(pos);
        const float s0 = std::isfinite(samples[i0]) ? samples[i0] : 0.0f;
        const float s1 = std::isfinite(samples[i1]) ? samples[i1] : 0.0f;
        dst[static_cast<size_t>(i)] = s0 + frac * (s1 - s0);
    }
    normalizeCycle(dst.data(), kWaveSize);
    userLoaded_[static_cast<size_t>(slot0to5)] = true;
}

void ZetaWaveLibrary::buildFactoryPrototypes() noexcept {
    auto& protos = *protos_;
    protos[0].fill(0.0f); // 0 = OFF

    auto addHarmonics = [&](int idx, auto weightFn) {
        auto& w = protos[static_cast<size_t>(idx)];
        w.fill(0.0f);
        for (int h = 1; h <= 128; ++h) {
            float amp = 0.0f;
            float ph = 0.0f;
            weightFn(h, amp, ph);
            if (std::abs(amp) < 1e-6f)
                continue;
            for (int i = 0; i < kWaveSize; ++i) {
                const float t = static_cast<float>(i) / static_cast<float>(kWaveSize);
                w[static_cast<size_t>(i)] += amp * std::sin(kTwoPiF * static_cast<float>(h) * t + ph);
            }
        }
        normalizeCycle(w.data(), kWaveSize);
    };

    // #1 Vintage Saw 1 (subtle analog RC tilt + slight phase curvature)
    addHarmonics(1, [](int h, float& amp, float& ph) {
        amp = (1.0f / static_cast<float>(h)) * std::exp(-0.0028f * static_cast<float>(h));
        ph = 0.015f * static_cast<float>(h % 5);
    });
    // #2 Vintage Saw 2 (warm tri-saw hybrid)
    addHarmonics(2, [](int h, float& amp, float& ph) {
        const float saw = 1.0f / static_cast<float>(h);
        const float tri = (h & 1) ? (1.0f / static_cast<float>(h * h)) : 0.0f;
        amp = 0.72f * saw + 0.55f * tri;
        ph = 0.0f;
    });
    // #3 Pure Sine
    addHarmonics(3, [](int h, float& amp, float& ph) {
        amp = (h == 1) ? 1.0f : 0.0f;
        ph = 0.0f;
    });
    // #4 Pure Square
    addHarmonics(4, [](int h, float& amp, float& ph) {
        amp = (h & 1) ? (1.0f / static_cast<float>(h)) : 0.0f;
        ph = 0.0f;
    });
    // #5 Vintage Square (slight even-harmonic asymmetry)
    addHarmonics(5, [](int h, float& amp, float& ph) {
        amp = (h & 1) ? (1.0f / static_cast<float>(h)) : (0.09f / static_cast<float>(h * h));
        ph = (h & 1) ? 0.0f : 0.4f;
    });
    // #6 Triangle
    addHarmonics(6, [](int h, float& amp, float& ph) {
        if ((h & 1) == 0) { amp = 0.0f; return; }
        const float sign = (((h - 1) / 2) & 1) ? -1.0f : 1.0f;
        amp = sign / static_cast<float>(h * h);
        ph = 0.0f;
    });
    // #7 Pulse 25% & #8 Pulse 12%
    for (int pIdx = 0; pIdx < 2; ++pIdx) {
        const float duty = (pIdx == 0) ? 0.25f : 0.125f;
        auto& w = protos[static_cast<size_t>(7 + pIdx)];
        for (int i = 0; i < kWaveSize; ++i) {
            const float t = static_cast<float>(i) / static_cast<float>(kWaveSize);
            w[static_cast<size_t>(i)] = (t < duty) ? 1.0f : -1.0f;
        }
        normalizeCycle(w.data(), kWaveSize);
    }
    // #9..15 Super-Harmonic & Pulse/Saw Hybrids (heavily used in trance banks: #9, #11, #12, #13!)
    addHarmonics(9, [](int h, float& amp, float& ph) {
        amp = (1.0f / std::pow(static_cast<float>(h), 0.82f)) * (1.0f + 0.35f * std::cos(static_cast<float>(h) * 0.7f));
        ph = 0.0f;
    });
    addHarmonics(10, [](int h, float& amp, float& ph) {
        amp = (1.0f / std::pow(static_cast<float>(h), 0.78f)) * ((h % 3 == 0) ? 1.35f : 0.85f);
        ph = 0.0f;
    });
    addHarmonics(11, [](int h, float& amp, float& ph) {
        amp = (1.0f / static_cast<float>(h)) * (0.65f + 0.45f * std::sin(static_cast<float>(h) * 0.45f));
        ph = 0.0f;
    });
    addHarmonics(12, [](int h, float& amp, float& ph) {
        // Crisp bright ramp saw (#12 top wave in P00/P02!)
        amp = 1.0f / static_cast<float>(h);
        ph = 0.0f;
    });
    addHarmonics(13, [](int h, float& amp, float& ph) {
        // Hollow 33% pulse-saw (#13)
        amp = (h % 3 == 0) ? 0.12f / static_cast<float>(h) : (1.0f / static_cast<float>(h));
        ph = 0.0f;
    });
    addHarmonics(14, [](int h, float& amp, float& ph) {
        // Double phase-offset saw
        amp = (1.0f / static_cast<float>(h)) * std::abs(std::cos(static_cast<float>(h) * 0.38f));
        ph = 0.0f;
    });
    addHarmonics(15, [](int h, float& amp, float& ph) {
        // Octave saw stack (1x + 2x)
        amp = (1.0f / static_cast<float>(h)) + ((h % 2 == 0) ? (1.2f / static_cast<float>(h)) : 0.0f);
        ph = 0.0f;
    });

    // #16..24 Sync & FM Digital Spectra
    for (int idx = 16; idx <= 24; ++idx) {
        auto& w = protos[static_cast<size_t>(idx)];
        const int mode = idx - 16;
        for (int i = 0; i < kWaveSize; ++i) {
            const float t = static_cast<float>(i) / static_cast<float>(kWaveSize);
            float v = 0.0f;
            if (mode < 3) {
                // Hard-synced windowed saw sweeps (ratios 2.4, 3.7, 5.2)
                const float ratio = 2.4f + static_cast<float>(mode) * 1.4f;
                const float st = std::fmod(t * ratio, 1.0f);
                v = (2.0f * st - 1.0f) * (1.0f - 0.65f * t);
            } else {
                // Clean-room 2-operator integer-ratio FM spectra (periodic on [0, 1))
                static constexpr int kCar[6] = {1, 1, 2, 1, 1, 3};
                static constexpr int kMod[6] = {3, 5, 7, 4, 2, 8};
                static constexpr float kIdx[6] = {1.8f, 2.4f, 1.6f, 1.1f, 2.9f, 1.4f};
                const int m = mode - 3;
                v = std::sin(kTwoPiF * static_cast<float>(kCar[m]) * t
                           + kIdx[m] * std::sin(kTwoPiF * static_cast<float>(kMod[m]) * t));
            }
            w[static_cast<size_t>(i)] = v;
        }
        normalizeCycle(w.data(), kWaveSize);
    }

    // #25..29 Vowel Formant Waves (A, E, I, O, U)
    static constexpr float kVowelH1[5] = {3.0f, 2.0f, 1.5f, 2.5f, 1.5f};
    static constexpr float kVowelH2[5] = {6.0f, 9.0f, 12.0f, 5.0f, 4.0f};
    for (int v = 0; v < 5; ++v) {
        const float f1 = kVowelH1[v];
        const float f2 = kVowelH2[v];
        addHarmonics(25 + v, [f1, f2](int h, float& amp, float& ph) {
            const float hf = static_cast<float>(h);
            const float g1 = std::exp(-0.22f * (hf - f1) * (hf - f1));
            const float g2 = 0.65f * std::exp(-0.10f * (hf - f2) * (hf - f2));
            amp = (0.35f / hf) + g1 + g2;
            ph = 0.0f;
        });
    }

    // #30..35 Resonant, Parabolic, Staircase, Harmonic Fold
    for (int r = 0; r < 3; ++r) {
        const float peakH = 5.0f + static_cast<float>(r) * 4.0f;
        addHarmonics(30 + r, [peakH](int h, float& amp, float& ph) {
            const float hf = static_cast<float>(h);
            amp = (1.0f / hf) * (1.0f + 3.2f * std::exp(-0.18f * (hf - peakH) * (hf - peakH)));
            ph = 0.0f;
        });
    }
    for (int i = 0; i < kWaveSize; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(kWaveSize);
        const float x = 2.0f * t - 1.0f;
        protos[33][static_cast<size_t>(i)] = 1.0f - 2.0f * x * x; // Parabolic
        protos[34][static_cast<size_t>(i)] = std::floor(t * 8.0f) / 3.5f - 1.0f; // Staircase 8
        protos[35][static_cast<size_t>(i)] = std::sin(3.4f * std::sin(kTwoPiF * t)); // Harmonic fold
    }
    normalizeCycle(protos[33].data(), kWaveSize);
    normalizeCycle(protos[34].data(), kWaveSize);
    normalizeCycle(protos[35].data(), kWaveSize);

    // #36..52 Additive Organ Drawbars, Reeds, Strings, Vocal Choir, Metallic Chimes
    static constexpr int kDrawbarHarms[9] = {1, 2, 3, 4, 6, 8, 10, 12, 16};
    static constexpr float kOrganPresets[4][9] = {
        {1.0f, 0.8f, 1.0f, 0.9f, 0.6f, 0.8f, 0.5f, 0.6f, 0.9f}, // Full Organ
        {1.0f, 0.9f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.4f, 0.0f}, // Jazz Organ
        {1.0f, 0.0f, 0.8f, 0.0f, 0.7f, 0.0f, 0.4f, 0.0f, 0.2f}, // Perc Organ
        {1.0f, 0.0f, 0.0f, 0.9f, 0.0f, 0.7f, 0.0f, 0.0f, 0.6f}  // Hollow Organ
    };
    for (int org = 0; org < 4; ++org) {
        addHarmonics(36 + org, [org](int h, float& amp, float& ph) {
            amp = 0.0f;
            ph = 0.0f;
            for (int d = 0; d < 9; ++d) {
                if (h == kDrawbarHarms[d])
                    amp = kOrganPresets[org][d];
            }
        });
    }
    for (int idx = 40; idx <= 52; ++idx) {
        const int variant = idx - 40;
        addHarmonics(idx, [variant](int h, float& amp, float& ph) {
            const float hf = static_cast<float>(h);
            switch (variant) {
                case 0: amp = (h <= 4) ? (1.0f / (hf * hf)) : 0.0f; break; // Pipe Flute
                case 1: amp = (1.0f / hf) * std::sin(hf * 0.85f); break;   // Reed Oboe
                case 2: amp = (h & 1) ? (1.0f / std::pow(hf, 1.15f)) : 0.04f / hf; break; // Clarinet
                case 3: amp = std::exp(-0.08f * hf) * (1.0f + 0.4f * std::sin(hf * 0.5f)); break; // Brass
                case 4: amp = (1.0f / std::pow(hf, 0.9f)) * (0.8f + 0.2f * std::cos(hf * 1.3f)); break; // Strings
                case 5: amp = std::exp(-0.12f * (hf - 4.0f) * (hf - 4.0f)) + 0.5f / hf; break; // Choir 1
                case 6: amp = std::exp(-0.09f * (hf - 7.0f) * (hf - 7.0f)) + 0.45f / hf; break; // Choir 2
                case 7: amp = (0.6f / hf) + 0.8f * std::exp(-0.15f * (hf - 11.0f) * (hf - 11.0f)); break; // Throat
                case 8: amp = (1.0f / hf) * std::sin(hf * 0.31f); break; // Clav Pulse
                case 9: amp = 1.0f / std::pow(hf, 0.72f); break; // Harpsi
                case 10: amp = ((h == 1 || h == 4 || h == 9 || h == 15 || h == 22) ? (1.0f / std::sqrt(hf)) : 0.0f); break; // Chime
                case 11: amp = ((h % 3 == 1) ? (1.0f / std::pow(hf, 0.85f)) : 0.0f); break; // Bell Cluster
                default: amp = ((h == 1 || h == 2 || h == 3 || h == 6 || h == 9 || h == 12) ? (1.0f / std::sqrt(hf)) : 0.05f / hf); break; // Fifths
            }
            ph = 0.1f * static_cast<float>((h * (variant + 1)) % 7);
        });
    }

    // #53..57 Sub & Acid Resonant Waves
    addHarmonics(53, [](int h, float& amp, float&) { amp = (h == 1) ? 1.0f : ((h == 2) ? 0.65f : 0.0f); });
    addHarmonics(54, [](int h, float& amp, float&) { amp = (h == 1) ? 1.2f : (0.6f / static_cast<float>(h)); });
    addHarmonics(55, [](int h, float& amp, float&) { amp = (h == 1) ? 1.1f : ((h & 1) ? 0.55f / static_cast<float>(h) : 0.0f); });
    addHarmonics(56, [](int h, float& amp, float&) {
        const float hf = static_cast<float>(h);
        amp = (1.0f / hf) + 1.4f * std::exp(-0.25f * (hf - 8.0f) * (hf - 8.0f));
    });
    addHarmonics(57, [](int h, float& amp, float&) {
        const float hf = static_cast<float>(h);
        amp = ((h & 1) ? (1.0f / hf) : 0.0f) + 1.4f * std::exp(-0.25f * (hf - 9.0f) * (hf - 9.0f));
    });

    // #58 Filtered/Pink Noise Cycle & #59 White Noise Cycle
    uint32_t rng = 0x5A335441u;
    float pinkLp = 0.0f;
    for (int i = 0; i < kWaveSize; ++i) {
        rng = rng * 1664525u + 1013904223u;
        const float white = static_cast<float>(rng >> 8) * (2.0f / 16777216.0f) - 1.0f;
        pinkLp = 0.86f * pinkLp + 0.14f * white;
        protos[58][static_cast<size_t>(i)] = pinkLp;
        protos[59][static_cast<size_t>(i)] = white;
    }
    normalizeCycle(protos[58].data(), kWaveSize);
    normalizeCycle(protos[59].data(), kWaveSize);

    // User Wave defaults (60..65) seeded with musical hybrid shapes until user loads a .wav
    for (int u = 0; u < kNumUserWaves; ++u)
        protos[static_cast<size_t>(kNumFactoryWaves + u)] = protos[static_cast<size_t>(1 + u)];
}

// ============================================================================
// ZetaShapedWavetable
// ============================================================================

ZetaShapedWavetable::ZetaShapedWavetable()
    : buffers_(std::make_unique<std::array<MipSet, 2>>()) {
    cachedShapers_.fill(-999.0f);
}

int ZetaShapedWavetable::maxHarmonicForMip(int mip) noexcept {
    static constexpr int kMaxHarms[kNumMips] = {
        1024, 724, 512, 362, 256, 181, 128, 90, 64, 45, 32, 22, 16, 11, 8, 5, 4, 2
    };
    return kMaxHarms[std::clamp(mip, 0, kNumMips - 1)];
}

int ZetaShapedWavetable::selectMipForPhaseInc(float phaseInc) noexcept {
    const float inc = std::abs(phaseInc);
    if (inc <= 1e-6f)
        return 0;
    // Strict brickwall guard: selected mip MUST have maxHarmonic <= 0.485 / phaseInc (zero harmonics above Nyquist!)
    const float maxAllowed = 0.485f / inc;
    int mip = 0;
    while (mip < kNumMips - 1 && static_cast<float>(maxHarmonicForMip(mip)) > maxAllowed)
        ++mip;
    return mip;
}

void ZetaShapedWavetable::applyTimeDomainShapers(const float* src,
                                                 float* dst,
                                                 const std::array<float, kNumShapers>& s) noexcept {
    const float warpAmt   = std::clamp(s[static_cast<size_t>(ShaperId::Warp)], 0.0f, 1.0f);
    const float twistAmt  = std::clamp(s[static_cast<size_t>(ShaperId::Twist)], 0.0f, 1.0f);
    const float multAmt   = std::clamp(s[static_cast<size_t>(ShaperId::Multipoint)], 0.0f, 1.0f);
    const float winAmt    = std::clamp(s[static_cast<size_t>(ShaperId::Window)], 0.0f, 1.0f);
    const float driveAmt  = std::clamp(s[static_cast<size_t>(ShaperId::Drive)], 0.0f, 1.0f);
    const float waveAmt   = std::clamp(s[static_cast<size_t>(ShaperId::Wave)], 0.0f, 1.0f);
    const float offsetAmt = std::clamp(s[static_cast<size_t>(ShaperId::Offset)], 0.0f, 1.0f);
    const float shrinkAmt = std::clamp(s[static_cast<size_t>(ShaperId::Shrink)], 0.0f, 1.0f);
    const float syncAmt   = std::clamp(s[static_cast<size_t>(ShaperId::SelfSync)], 0.0f, 1.0f);
    const float bitAmt    = std::clamp(s[static_cast<size_t>(ShaperId::BitReduction)], 0.0f, 1.0f);
    const float symRaw    = std::clamp(s[static_cast<size_t>(ShaperId::Symmetry)], 0.02f, 0.98f);
    const float dcRaw     = std::clamp(s[static_cast<size_t>(ShaperId::DcAdjust)], 0.0f, 1.0f);

    // Stage A: Phase-domain remapping (Symmetry PWM skew -> Shrink zero-pad -> SelfSync 1x..8x)
    const bool phaseIdentity = (std::abs(symRaw - 0.5f) < 1e-4f)
                            && (shrinkAmt < 1e-4f)
                            && (syncAmt < 1e-4f);
    if (phaseIdentity) {
        std::memcpy(scratchA_.data(), src, sizeof(float) * kWaveSize);
    } else {
        const float activeSpan = std::max(0.08f, 1.0f - 0.88f * shrinkAmt);
        const float syncMult = 1.0f + 7.0f * syncAmt;
        for (int i = 0; i < kWaveSize; ++i) {
            const float t = static_cast<float>(i) / static_cast<float>(kWaveSize);
            if (t >= activeSpan) {
                scratchA_[static_cast<size_t>(i)] = 0.0f;
                continue;
            }
            float u = t / activeSpan;
            // SelfSync internal hard-sync repeat
            if (syncAmt >= 1e-4f)
                u = std::fmod(u * syncMult, 1.0f);
            // Symmetry piecewise linear time warp around 0.5
            float warpedPhase = u;
            if (u < symRaw)
                warpedPhase = 0.5f * (u / symRaw);
            else
                warpedPhase = 0.5f + 0.5f * ((u - symRaw) / (1.0f - symRaw));

            scratchA_[static_cast<size_t>(i)] = readLinearCycle(src, warpedPhase);
        }
    }

    // Stage B: Amplitude & non-linear sample transformations
    const float bitLevels = (bitAmt > 1e-4f) ? std::max(1.0f, std::floor(std::pow(2.0f, 1.0f + (1.0f - bitAmt) * 11.0f))) : 0.0f;
    const float dcShift = (dcRaw - 0.5f) * 1.4f;

    for (int i = 0; i < kWaveSize; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(kWaveSize);
        float x = scratchA_[static_cast<size_t>(i)];

        // 2. Twist: phase-dependent polarity wrap & flip
        if (twistAmt >= 1e-4f) {
            const float rot = std::fmod(t + twistAmt * 0.5f, 1.0f);
            const float pol = (rot < twistAmt) ? -1.0f : 1.0f;
            x = readLinearCycle(scratchA_.data(), rot) * pol;
        }

        // 3. Multipoint: 3-point zero-notch modulation inside cycle
        if (multAmt >= 1e-4f) {
            const float notch = 1.0f - multAmt * std::abs(std::sin(3.0f * kPiF * t));
            x *= notch;
        }

        // 4. Window: triangular cycle envelope window (1 - |2t - 1|)
        if (winAmt >= 1e-4f) {
            const float triWin = 1.0f - std::abs(2.0f * t - 1.0f);
            x = x * (1.0f - winAmt) + (x * triWin) * winAmt;
        }

        // 6. Wave: fundamental sine reinforcement
        if (waveAmt >= 1e-4f) {
            const float fund = std::sin(kTwoPiF * t);
            x = x * (1.0f - 0.45f * waveAmt) + fund * (1.15f * waveAmt);
        }

        // 7. Offset: add offset and modulo-wrap opposite polarity into [-1, 1]
        if (offsetAmt >= 1e-4f) {
            float y = x + 2.0f * offsetAmt;
            y = std::fmod(y + 1.0f, 2.0f);
            if (y < 0.0f) y += 2.0f;
            x = y - 1.0f;
        }

        // 1. Warp: smooth harmonic wavefolder
        if (warpAmt >= 1e-4f) {
            const float foldGain = 1.0f + 5.5f * warpAmt;
            x = std::sin(x * foldGain * 1.57079633f);
        }

        // 5. Drive: high-gain saturation + clip
        if (driveAmt >= 1e-4f) {
            const float g = 1.0f + 11.0f * driveAmt;
            x = std::clamp(std::tanh(x * g * 0.7f) * 1.35f, -1.0f, 1.0f);
        }

        // 10. Bit Reduction: stepped quantizer
        if (bitLevels > 0.0f) {
            x = std::round(x * bitLevels) / bitLevels;
        }

        // 12. DC Adjust: bipolar DC shift with rail clamp
        if (std::abs(dcShift) >= 1e-4f) {
            x = std::clamp(x + dcShift, -1.25f, 1.25f);
        }

        dst[i] = x;
    }
}

bool ZetaShapedWavetable::updateIfDirty(const ZetaWaveLibrary& lib,
                                        int waveIdx,
                                        const std::array<float, kNumShapers>& shapers,
                                        bool forceRebuild) noexcept {
    const int clampedWave = std::clamp(waveIdx, 0, kTotalWaveforms - 1);
    bool dirty = forceRebuild || (clampedWave != cachedWave_);
    if (!dirty) {
        for (size_t i = 0; i < kNumShapers; ++i) {
            if (std::abs(shapers[i] - cachedShapers_[i]) > 0.0015f) {
                dirty = true;
                break;
            }
        }
    }
    if (!dirty)
        return false;

    cachedWave_ = clampedWave;
    cachedShapers_ = shapers;

    const int writeIdx = 1 - activeBuf_.load(std::memory_order_relaxed);
    auto& target = (*buffers_)[static_cast<size_t>(writeIdx)];

    if (clampedWave == 0) {
        for (auto& m : target.mips)
            m.fill(0.0f);
        target.previewWave.fill(0.0f);
        target.previewSpec.fill(0.0f);
        activeBuf_.store(writeIdx, std::memory_order_release);
        return true;
    }

    // 1. Apply time/phase-domain shapers 1..12 on 2048-sample prototype
    applyTimeDomainShapers(lib.getPrototype(clampedWave), scratchB_.data(), shapers);

    // 2. Run 2048-point Real FFT -> baseRe_[0..1024], baseIm_[0..1024]
    fft_.forward(scratchB_.data(), baseRe_.data(), baseIm_.data());

    // Remove residual post-FFT DC (bin 0) so waveshaped audio never clicks or offsets filters,
    // while retaining the asymmetric harmonic spectrum created by DC Adjust + Clip/Warp!
    baseRe_[0] = 0.0f;
    baseIm_[0] = 0.0f;

    // 3. Spectral shapers 13 (HPF) & 14 (LPF) directly in harmonic domain
    const float hpfAmt = std::clamp(shapers[static_cast<size_t>(ShaperId::Hpf)], 0.0f, 1.0f);
    const float lpfAmt = std::clamp(shapers[static_cast<size_t>(ShaperId::Lpf)], 0.0f, 1.0f);

    if (hpfAmt >= 1e-4f) {
        // Exponential harmonic high-pass cutoff from bin 1 up to bin 96
        const float hpCutBin = std::pow(96.0f, hpfAmt);
        for (int k = 1; k <= kHalfBins; ++k) {
            const float ratio = static_cast<float>(k) / hpCutBin;
            const float gain = (ratio >= 1.0f) ? 1.0f : (ratio * ratio * ratio);
            baseRe_[static_cast<size_t>(k)] *= gain;
            baseIm_[static_cast<size_t>(k)] *= gain;
        }
    }

    if (lpfAmt >= 1e-4f) {
        // Exponential harmonic low-pass cutoff from bin 1024 down to bin 1 (pure fundamental at 1.0)
        const float lpCutBin = std::pow(1024.0f, 1.0f - lpfAmt);
        for (int k = 1; k <= kHalfBins; ++k) {
            if (static_cast<float>(k) > lpCutBin) {
                const float over = static_cast<float>(k) / std::max(1.0f, lpCutBin);
                const float gain = 1.0f / (1.0f + 12.0f * (over - 1.0f) * (over - 1.0f));
                baseRe_[static_cast<size_t>(k)] *= gain;
                baseIm_[static_cast<size_t>(k)] *= gain;
            }
        }
    }

    // 4. Populate 48-bar log-grouped harmonic spectrum preview for UI scope
    float maxBarMag = 1e-6f;
    for (int b = 0; b < kSpectrumBars; ++b) {
        const int k0 = 1 + (b * 64) / kSpectrumBars;
        const int k1 = std::max(k0, 1 + ((b + 1) * 64) / kSpectrumBars - 1);
        float mag = 0.0f;
        for (int k = k0; k <= k1 && k <= kHalfBins; ++k) {
            const float re = baseRe_[static_cast<size_t>(k)];
            const float im = baseIm_[static_cast<size_t>(k)];
            mag = std::max(mag, std::sqrt(re * re + im * im));
        }
        target.previewSpec[static_cast<size_t>(b)] = mag;
        maxBarMag = std::max(maxBarMag, mag);
    }
    for (int b = 0; b < kSpectrumBars; ++b) {
        const float norm = target.previewSpec[static_cast<size_t>(b)] / maxBarMag;
        target.previewSpec[static_cast<size_t>(b)] = std::pow(std::clamp(norm, 0.0f, 1.0f), 0.45f);
    }

    // 5. Brickwall-zero harmonics above Nyquist for each of the 10 octave mip tables & IFFT
    float mip0NormScale = 1.0f;
    for (int m = 0; m < kNumMips; ++m) {
        const int maxH = maxHarmonicForMip(m);
        for (int k = 0; k <= maxH; ++k) {
            mipRe_[static_cast<size_t>(k)] = baseRe_[static_cast<size_t>(k)];
            mipIm_[static_cast<size_t>(k)] = baseIm_[static_cast<size_t>(k)];
        }
        for (int k = maxH + 1; k <= kHalfBins; ++k) {
            mipRe_[static_cast<size_t>(k)] = 0.0f;
            mipIm_[static_cast<size_t>(k)] = 0.0f;
        }
        if (maxH == kHalfBins)
            mipIm_[kHalfBins] = 0.0f;

        auto& outMip = target.mips[static_cast<size_t>(m)];
        fft_.inverse(mipRe_.data(), mipIm_.data(), outMip.data());

        if (m == 0) {
            float peak = 0.0f;
            for (int i = 0; i < kWaveSize; ++i)
                peak = std::max(peak, std::abs(outMip[static_cast<size_t>(i)]));
            mip0NormScale = (peak > 1e-5f) ? (1.0f / peak) : 1.0f;
        }

        for (int i = 0; i < kWaveSize; ++i)
            outMip[static_cast<size_t>(i)] *= mip0NormScale;
        outMip[kWaveSize] = outMip[0]; // Guard sample for fast interpolation
    }

    // 6. Populate 256-sample cycle waveform preview from mip 0
    const auto& m0 = target.mips[0];
    for (int i = 0; i < kPreviewPoints; ++i)
        target.previewWave[static_cast<size_t>(i)] = m0[static_cast<size_t>((i * kWaveSize) / kPreviewPoints)];

    activeBuf_.store(writeIdx, std::memory_order_release);
    return true;
}

float ZetaShapedWavetable::sampleBandlimited(float phase01, float phaseInc) const noexcept {
    const auto& cur = (*buffers_)[static_cast<size_t>(activeBuf_.load(std::memory_order_acquire))];
    const float inc = std::max(1e-7f, std::abs(phaseInc));
    const float maxAllowed = 0.485f / inc;

    // Guarantee mipLo itself has ZERO harmonics above Nyquist (maxHarmonicForMip(mipLo) <= maxAllowed),
    // and smoothly crossfade toward mipHi (mipLo + 1) only within the final 25% margin before the next step.
    const int mipLo = selectMipForPhaseInc(inc);
    const int mipHi = std::min(kNumMips - 1, mipLo + 1);
    float mipFrac = 0.0f;
    if (mipLo < mipHi) {
        const float hLo = static_cast<float>(maxHarmonicForMip(mipLo));
        const float hHi = static_cast<float>(maxHarmonicForMip(mipHi));
        if (maxAllowed < hLo * 1.18f && hLo > hHi)
            mipFrac = std::clamp((hLo * 1.18f - maxAllowed) / (hLo * 0.18f), 0.0f, 1.0f);
    }

    float p = phase01 - std::floor(phase01);
    const float pos = p * static_cast<float>(kWaveSize);
    const int idx = static_cast<int>(pos) & kWaveMask;
    const float frac = pos - std::floor(pos);

    const auto& tLo = cur.mips[static_cast<size_t>(mipLo)];
    const float sLo = tLo[static_cast<size_t>(idx)] + frac * (tLo[static_cast<size_t>(idx + 1)] - tLo[static_cast<size_t>(idx)]);
    if (mipFrac < 1e-4f || mipLo == mipHi)
        return sLo;

    const auto& tHi = cur.mips[static_cast<size_t>(mipHi)];
    const float sHi = tHi[static_cast<size_t>(idx)] + frac * (tHi[static_cast<size_t>(idx + 1)] - tHi[static_cast<size_t>(idx)]);
    return sLo + mipFrac * (sHi - sLo);
}

float ZetaShapedWavetable::sampleRaw(float phase01) const noexcept {
    const auto& cur = (*buffers_)[static_cast<size_t>(activeBuf_.load(std::memory_order_acquire))];
    float p = phase01 - std::floor(phase01);
    const float pos = p * static_cast<float>(kWaveSize);
    const int idx = static_cast<int>(pos) & kWaveMask;
    const float frac = pos - std::floor(pos);
    const auto& t0 = cur.mips[0];
    return t0[static_cast<size_t>(idx)] + frac * (t0[static_cast<size_t>(idx + 1)] - t0[static_cast<size_t>(idx)]);
}

void ZetaShapedWavetable::copyUiPreview(std::array<float, kPreviewPoints>& outWave,
                                        std::array<float, kSpectrumBars>& outSpec) const noexcept {
    const auto& cur = (*buffers_)[static_cast<size_t>(activeBuf_.load(std::memory_order_acquire))];
    outWave = cur.previewWave;
    outSpec = cur.previewSpec;
}

} // namespace zeta
