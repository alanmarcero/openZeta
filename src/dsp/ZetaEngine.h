// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "dsp/ZetaArp.h"
#include "dsp/ZetaFilter.h"
#include "dsp/ZetaFx.h"
#include "dsp/ZetaMod.h"
#include "dsp/ZetaTypes.h"
#include "dsp/ZetaWavetable.h"
#include "suite/AnalogUnisonEnsemble.h"

#include <array>
#include <cstdint>
#include <memory>

namespace zeta {

// Zero-allocation 32-voice waveshaping synthesizer engine.
// Supports 6 FFT-bandlimited waveshaping oscillators (up to 48 MULTI saws/voice),
// circular inter-oscillator RING/SYNC/PM/FM, dual 36 dB/oct Separation ZDF filters,
// 8x 6-stage sloped EGs, 6+2 morphing LFOs, 16-row curved Mod Matrix, Arpeggiator,
// Analog Unison, and 6-stage Mastering FX + 7-Band Graphic EQ / 30-Curve Simulator.
class ZetaEngine final {
public:
    ZetaEngine();

    void prepare(double sampleRate, int maxBlockSize) noexcept;
    void reset() noexcept;

    void setPatch(const ZetaPatch& patch) noexcept;
    const ZetaPatch& patch() const noexcept { return patch_; }

    void setUnisonParams(const suite::AnalogUnisonEnsemble::Params& p) noexcept { unisonParams_ = p; }
    const suite::AnalogUnisonEnsemble::Params& unisonParams() const noexcept { return unisonParams_; }

    void setTuningA4Hz(float a4Hz) noexcept { a4Hz_ = std::clamp(a4Hz, 400.0f, 480.0f); }
    void setTuningTable(const std::array<float, 128>& midiNoteTable, bool useCustomTable) noexcept {
        tuningNotes_ = midiNoteTable;
        useCustomTuning_ = useCustomTable;
    }

    // MIDI event handlers (safe to call on 0-sample blocks per SUITE-007!)
    void noteOn(int midiNote, int velocity) noexcept;
    void noteOff(int midiNote, int releaseVelocity = 64) noexcept;
    void setSustainPedal(bool down) noexcept;
    void setPitchBend(float normBipolar) noexcept; // -1..+1
    void setModWheel(float norm01) noexcept;       // 0..1
    void setAftertouch(float norm01) noexcept;     // 0..1
    void setBreath(float norm01) noexcept;         // 0..1
    void setFoot(float norm01) noexcept { foot_ = std::clamp(norm01, 0.0f, 1.0f); }
    void setExpression(float norm01) noexcept;     // 0..1
    void allNotesOff() noexcept;                   // CC 123 (triggers release)
    void allSoundOff() noexcept;                   // CC 120 (immediate silence)

    // Renders numSamples of stereo audio (zero heap allocations).
    void render(float* outL, float* outR, int numSamples, double hostBpm = 128.0) noexcept;

    // Custom user single-cycle .wav loader (slot 0..5 -> Wave 60..65)
    void loadUserWave(int slot0to5, const float* samples, int numSamples) noexcept;

    int activeVoiceCount() const noexcept { return lastActiveVoices_; }
    const ZetaWaveLibrary& waveLibrary() const noexcept { return waveLib_; }

    void copyOscPreview(int oscIdx,
                        std::array<float, ZetaShapedWavetable::kPreviewPoints>& outWave,
                        std::array<float, ZetaShapedWavetable::kSpectrumBars>& outSpec) noexcept;

private:
    struct Voice {
        bool active = false;
        bool keyDown = false;
        bool sustained = false;
        int midiNote = 60;
        float currentNote = 60.0f;
        float targetNote = 60.0f;
        float velocity = 1.0f;
        float releaseVel = 0.5f;
        float voiceRandom = 0.0f;
        float altFlip = 1.0f;
        uint64_t age = 0;

        // 6 oscillators x 8 MULTI sub-phases
        std::array<std::array<float, kMultiSubOscs>, kNumOscs> phases{};
        float prevOsc6Sample = 0.0f;
        bool prevOsc6Wrapped = false;
        float prevAmpEnv = 0.0f;
        float curAmpEnv = 0.0f;

        std::array<ZetaStereoFilter, kNumFilters> filters{};
        std::array<ZetaEnvelope, kNumEgs> egs{};
        std::array<ZetaLfo, kNumLocalLfos> lfos{};
        ModTargets mod{};
    };

    void triggerVoiceNoteOn(int midiNote, int velocity) noexcept;
    void triggerVoiceNoteOff(int midiNote, int releaseVelocity) noexcept;
    int allocateVoice(int midiNote) noexcept;
    void refreshOscTables(const ModTargets* activeMod) noexcept;

    float sr_ = 48000.0f;
    float invSr_ = 1.0f / 48000.0f;
    float a4Hz_ = 440.0f;

    ZetaPatch patch_;
    ZetaWaveLibrary waveLib_;
    std::array<ZetaShapedWavetable, kNumOscs> oscTables_{};

    std::unique_ptr<std::array<Voice, kMaxPolyVoices>> voices_;
    std::array<ZetaLfo, kNumGlobalLfos> globalLfos_{};
    ZetaArpeggiator arp_;
    suite::AnalogUnisonEnsemble analogUnison_;
    suite::AnalogUnisonEnsemble::Params unisonParams_{};
    ZetaFxRack fxRack_;

    bool sustainDown_ = false;
    bool prevArpEnabled_ = false;
    float pitchBend_ = 0.0f;
    float modWheel_ = 0.0f;
    float aftertouch_ = 0.0f;
    float breath_ = 0.0f;
    float foot_ = 0.0f;
    float expression_ = 1.0f;
    std::array<float, kNumGlobalLfos> globalLfoSpeedMod_{};
    std::array<float, 128> tuningNotes_{};
    bool useCustomTuning_ = false;
    float lastMonoNote_ = 60.0f;
    bool hasLastMonoNote_ = false;
    float altToggle_ = 1.0f;
    uint32_t rng_ = 0x13579BDFu;
    uint64_t voiceCounter_ = 0;
    int lastActiveVoices_ = 0;

    // Pre-allocated scratch render block (max 4096 samples; chunked internally if larger)
    static constexpr int kInternalChunk = 64;
};

} // namespace zeta
