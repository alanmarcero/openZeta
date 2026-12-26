// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "dsp/ZetaFft.h"
#include "dsp/ZetaTypes.h"
#include <array>
#include <atomic>
#include <memory>

namespace zeta {

// Shared immutable bank of 60 mathematically synthesized clean-room factory single-cycle
// waveforms (2048 samples each) + 6 mutable user single-cycle .wav slots.
class ZetaWaveLibrary final {
public:
    using ProtoBank = std::array<std::array<float, kWaveSize>, kTotalWaveforms>;

    ZetaWaveLibrary();

    const float* getPrototype(int waveIdx) const noexcept;
    void setUserWave(int slot0to5, const float* samples, int numSamples) noexcept;
    bool hasCustomUserWave(int slot0to5) const noexcept;

private:
    void buildFactoryPrototypes() noexcept;

    std::unique_ptr<ProtoBank> protos_;
    std::array<bool, kNumUserWaves> userLoaded_{};
};

// Per-oscillator real-time 14-stage waveshaper & 18-step half-octave FFT brickwall mip-mapped wavetable.
// Pre-allocated once at construction (zero realtime heap allocations); double-buffered for lock-free UI/audio.
class ZetaShapedWavetable final {
public:
    static constexpr int kPreviewPoints = 256;
    static constexpr int kSpectrumBars = 48;

    ZetaShapedWavetable();

    // Updates shaped mipmap tables ONLY if wave or any of the 14 shapers moved beyond epsilon.
    // Returns true if an FFT rebuild occurred.
    bool updateIfDirty(const ZetaWaveLibrary& lib,
                       int waveIdx,
                       const std::array<float, kNumShapers>& shapers,
                       bool forceRebuild = false) noexcept;

    // Bandlimited sample lookup at normalized phase [0, 1) and phase increment (freq / sampleRate).
    float sampleBandlimited(float phase01, float phaseInc) const noexcept;

    // Fast un-bandlimited LFO / preview sample lookup from lowest mip (mip 0).
    float sampleRaw(float phase01) const noexcept;

    // Copies 256-sample cycle preview and 48-bar normalized harmonic magnitudes (dB-scaled 0..1) for OLED UI.
    void copyUiPreview(std::array<float, kPreviewPoints>& outWave,
                       std::array<float, kSpectrumBars>& outSpec) const noexcept;

    static int selectMipForPhaseInc(float phaseInc) noexcept;
    static int maxHarmonicForMip(int mip) noexcept;

private:
    struct MipSet {
        // Guard sample at kWaveSize duplicates index 0 for branchless linear interpolation
        std::array<std::array<float, kWaveSize + 1>, kNumMips> mips{};
        std::array<float, kPreviewPoints> previewWave{};
        std::array<float, kSpectrumBars> previewSpec{};
    };

    void applyTimeDomainShapers(const float* src,
                                float* dst,
                                const std::array<float, kNumShapers>& s) noexcept;

    ZetaFft2048 fft_;
    std::unique_ptr<std::array<MipSet, 2>> buffers_;
    std::atomic<int> activeBuf_{0};

    int cachedWave_ = -1;
    std::array<float, kNumShapers> cachedShapers_{};

    // Pre-allocated scratch buffers (zero heap allocation)
    std::array<float, kWaveSize> scratchA_{};
    std::array<float, kWaveSize> scratchB_{};
    std::array<float, ZetaFft2048::kBins> baseRe_{};
    std::array<float, ZetaFft2048::kBins> baseIm_{};
    std::array<float, ZetaFft2048::kBins> mipRe_{};
    std::array<float, ZetaFft2048::kBins> mipIm_{};
};

} // namespace zeta
