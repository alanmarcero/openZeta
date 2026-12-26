// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "dsp/ZetaTypes.h"
#include <array>

namespace zeta {

// Zero-Delay Feedback (ZDF / TPT SVF) stereo multimode filter supporting:
// - 12 dB, 24 dB, and 36 dB/oct (3 cascaded 2-pole ZDF sections -> 72 dB/oct in Dual Serial!)
// - Per-filter `Separation` (+/-2 octaves twin/triple resonant peak offset across cascaded stages)
// - 12/24 dB HPF, 12/24 dB BPF, 12 dB Notch (BRF), 36 dB 3-Formant Vowel, and Reso Comb
// - Per-filter soft Limiter, Stereo Pan, and Output Level
class ZetaStereoFilter final {
public:
    void prepare(float sampleRate) noexcept;
    void reset() noexcept;

    void processSample(float inL, float inR,
                       float& outL, float& outR,
                       const FilterParams& params,
                       float cutoffModNorm,
                       float resoModNorm,
                       float sepModNorm,
                       float panModNorm) noexcept;

    // Maps normalized [0, 1] cutoff to Hz [20 Hz .. 20,000 Hz].
    static float cutoffNormToHz(float norm01, float sampleRate) noexcept;

    // Analytic magnitude response in dB for UI Twin-Peak Filter Display & unit tests.
    static float magnitudeResponseDb(const FilterParams& params,
                                     float sampleRate,
                                     float freqHz) noexcept;

private:
    struct SvStage {
        float ic1eqL = 0.0f;
        float ic2eqL = 0.0f;
        float ic1eqR = 0.0f;
        float ic2eqR = 0.0f;

        void reset() noexcept { ic1eqL = ic2eqL = ic1eqR = ic2eqR = 0.0f; }
    };

    static constexpr int kCombBufSize = 2048;
    static constexpr int kCombMask = kCombBufSize - 1;

    float sr_ = 48000.0f;
    std::array<SvStage, 3> stages_{};
    std::array<float, kCombBufSize> combL_{};
    std::array<float, kCombBufSize> combR_{};
    int combPos_ = 0;
};

} // namespace zeta
