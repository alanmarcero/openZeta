// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "dsp/ZetaTypes.h"
#include <array>

namespace zeta {

// Pre-allocated, zero-heap-allocation in-place 2048-point Radix-2 Cooley-Tukey Real FFT & IFFT.
// Designed for real-time wavetable waveshaper mip-mapping on the audio thread.
class ZetaFft2048 final {
public:
    static constexpr int kN = kWaveSize;     // 2048 real samples
    static constexpr int kHalf = kN / 2;     // 1024 complex packed points
    static constexpr int kBins = kHalf + 1;  // 0..1024 Nyquist-inclusive complex bins

    ZetaFft2048() noexcept;

    // Forward real-to-complex FFT: timeIn[2048] -> outRe[1025], outIm[1025]
    void forward(const float* timeIn, float* outRe, float* outIm) noexcept;

    // Inverse complex-to-real IFFT: inRe[1025], inIm[1025] -> timeOut[2048]
    void inverse(const float* inRe, const float* inIm, float* timeOut) noexcept;

private:
    void complexFft1024(float* re, float* im, bool invert) const noexcept;

    std::array<uint16_t, kHalf> bitRev_{};
    std::array<float, kHalf> twCos1024_{};
    std::array<float, kHalf> twSin1024_{};
    std::array<float, kHalf + 1> splitCos_{};
    std::array<float, kHalf + 1> splitSin_{};

    // Scratch buffers owned per-instance (zero heap allocation in forward/inverse)
    std::array<float, kHalf> workRe_{};
    std::array<float, kHalf> workIm_{};
};

} // namespace zeta
