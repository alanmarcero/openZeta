// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "dsp/ZetaMod.h"
#include "dsp/ZetaTypes.h"
#include <array>
#include <vector>

namespace zeta {

// Zero-allocation pre-allocated 6-Stage Mastering FX Rack:
// 1. Distortion / Decimator -> 2. 6-Voice Modulator -> 3. 3-Mode Compressor ->
// 4. Stereo Tempo Delay -> 5. 4-Mode Stereo Reverb -> 6. 7-Band Graphic EQ + 30-Curve Cabinet Simulator.
class ZetaFxRack final {
public:
    void prepare(double sampleRate) noexcept;
    void reset() noexcept;

    void process(float* left, float* right, int numSamples,
                 const FxParams& fx,
                 const ModTargets& globalFxMod,
                 double bpm) noexcept;

    // Analytic frequency response (dB) of the 7-Band Graphic EQ + 30-Curve Cabinet Simulator
    // for UI live visualization and unit tests.
    static float computeEqSimResponseDb(const FxParams& fx,
                                        float sampleRate,
                                        float freqHz) noexcept;

    static float eqBandCenterHz(int band0to6, int eqMode) noexcept;

private:
    struct Biquad {
        float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f;
        float z1L = 0.0f, z2L = 0.0f, z1R = 0.0f, z2R = 0.0f;

        void resetState() noexcept { z1L = z2L = z1R = z2R = 0.0f; }
        void setBypass() noexcept { b0 = 1.0f; b1 = b2 = a1 = a2 = 0.0f; }
        void setPeaking(float sr, float freqHz, float q, float gainDb) noexcept;
        void setLowPass(float sr, float freqHz, float q) noexcept;
        void setHighPass(float sr, float freqHz, float q) noexcept;

        void processStereo(float& l, float& r) noexcept {
            const float yL = b0 * l + z1L;
            z1L = b1 * l - a1 * yL + z2L;
            z2L = b2 * l - a2 * yL;
            l = yL;

            const float yR = b0 * r + z1R;
            z1R = b1 * r - a1 * yR + z2R;
            z2R = b2 * r - a2 * yR;
            r = yR;
        }

        float magDbAt(float sr, float freqHz) const noexcept;
    };

    void updateEqAndSimCoeffs(const FxParams& fx, float eqLowMod, float eqHighMod) noexcept;

    float sr_ = 48000.0f;

    // 1. Distortion / Decimator state
    float distToneL_ = 0.0f, distToneR_ = 0.0f;
    float decimHoldL_ = 0.0f, decimHoldR_ = 0.0f;
    float decimPhase_ = 0.0f;

    // 2. 6-Voice Modulator state (ring buffer allocated strictly in prepare())
    std::vector<float> modBufL_;
    std::vector<float> modBufR_;
    int modWritePos_ = 0;
    std::array<float, 6> modPhases_{{0.0f, 0.17f, 0.33f, 0.51f, 0.68f, 0.84f}};
    std::array<float, 4> phaserL_{};
    std::array<float, 4> phaserR_{};
    float modFbL_ = 0.0f, modFbR_ = 0.0f;

    // 3. Compressor state
    float compEnv_ = 0.0f;

    // 4. Stereo Tempo Delay state
    std::vector<float> delayBufL_;
    std::vector<float> delayBufR_;
    int delayWritePos_ = 0;
    float dlyLpL_ = 0.0f, dlyLpR_ = 0.0f;
    float dlyHpL_ = 0.0f, dlyHpR_ = 0.0f;
    float dlyMixSmooth_ = 0.0f;
    bool dlyMixInit_ = false;

    // 5. 4-Mode Stereo Reverb state (8 stereo combs + 4 stereo allpasses)
    static constexpr int kNumCombs = 8;
    static constexpr int kNumAllpass = 4;
    std::array<std::vector<float>, kNumCombs> revCombL_{};
    std::array<std::vector<float>, kNumCombs> revCombR_{};
    std::array<int, kNumCombs> revCombPosL_{};
    std::array<int, kNumCombs> revCombPosR_{};
    std::array<float, kNumCombs> revCombLpL_{};
    std::array<float, kNumCombs> revCombLpR_{};
    std::array<std::vector<float>, kNumAllpass> revApL_{};
    std::array<std::vector<float>, kNumAllpass> revApR_{};
    std::array<int, kNumAllpass> revApPosL_{};
    std::array<int, kNumAllpass> revApPosR_{};
    float revHpL_ = 0.0f, revHpR_ = 0.0f;

    // 6. 7-Band Graphic EQ + 30-Curve Cabinet Simulator biquad cascade
    std::array<Biquad, kNumEqBands> eqBiquads_{};
    std::array<Biquad, 4> simBiquads_{};
    int cachedEqMode_ = -1;
    int cachedCabSim_ = -1;
    std::array<float, kNumEqBands> cachedEqBands_{};
    std::array<float, kNumEqBands> eqSmoothBands_{{0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f}};
    bool eqSmoothInit_ = false;
};

} // namespace zeta
