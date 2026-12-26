// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "dsp/ZetaTypes.h"
#include "suite/AnalogUnisonStrip.h"
#include "suite/ExtendedSettings.h"

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>
#include <cstdio>
#include <string>

class MidiCcMapping;

namespace zeta_plugin {

// Canonical parameter ID builders
inline juce::String oscParamId(int osc0to5, const char* suffix) {
    return "osc" + juce::String(osc0to5 + 1) + "_" + suffix;
}

inline juce::String oscShaperParamId(int osc0to5, int shaper0to13) {
    return "osc" + juce::String(osc0to5 + 1) + "_shp" + juce::String(shaper0to13 + 1);
}

inline juce::String fltParamId(int flt0to1, const char* suffix) {
    return "flt" + juce::String(flt0to1 + 1) + "_" + suffix;
}

inline juce::String egParamId(int eg0to7, const char* suffix) {
    return "eg" + juce::String(eg0to7 + 1) + "_" + suffix;
}

inline juce::String lfoParamId(int lfo0to7, const char* suffix) {
    return "lfo" + juce::String(lfo0to7 + 1) + "_" + suffix;
}

inline juce::String modParamId(int row0to15, const char* suffix) {
    return "mod" + juce::String(row0to15 + 1) + "_" + suffix;
}

inline juce::String eqBandParamId(int band0to6) {
    return "eq_b" + juce::String(band0to6 + 1);
}

inline juce::String macroParamId(int idx0to7) {
    return "macro_" + juce::String(idx0to7 + 1);
}

// Fast O(1) lock-free raw atomic parameter pointer table for audio-thread patch reading
struct RawParamTable {
    std::atomic<float>* polyMode = nullptr;
    std::atomic<float>* maxVoices = nullptr;
    std::atomic<float>* glideTime = nullptr;
    std::atomic<float>* bendUp = nullptr;
    std::atomic<float>* bendDown = nullptr;
    std::atomic<float>* xyX = nullptr;
    std::atomic<float>* xyY = nullptr;
    std::atomic<float>* mainLevel = nullptr;
    std::atomic<float>* fltRouting = nullptr;

    std::atomic<float>* arpOn = nullptr;
    std::atomic<float>* arpMode = nullptr;
    std::atomic<float>* arpOctaves = nullptr;
    std::atomic<float>* arpSync = nullptr;
    std::atomic<float>* arpGate = nullptr;
    std::atomic<float>* arpSwing = nullptr;

    struct OscRefs {
        std::atomic<float>* wave = nullptr;
        std::atomic<float>* mode = nullptr;
        std::atomic<float>* group = nullptr;
        std::atomic<float>* oct = nullptr;
        std::atomic<float>* semi = nullptr;
        std::atomic<float>* fine = nullptr;
        std::atomic<float>* phase = nullptr;
        std::atomic<float>* bus = nullptr;
        std::atomic<float>* pan = nullptr;
        std::atomic<float>* level = nullptr;
        std::array<std::atomic<float>*, zeta::kNumShapers> shapers{};
    };
    std::array<OscRefs, zeta::kNumOscs> oscs{};

    struct FltRefs {
        std::atomic<float>* type = nullptr;
        std::atomic<float>* cutoff = nullptr;
        std::atomic<float>* reso = nullptr;
        std::atomic<float>* sep = nullptr;
        std::atomic<float>* pan = nullptr;
        std::atomic<float>* level = nullptr;
        std::atomic<float>* limiter = nullptr;
    };
    std::array<FltRefs, zeta::kNumFilters> filters{};

    struct EgRefs {
        std::atomic<float>* delay = nullptr;
        std::atomic<float>* attack = nullptr;
        std::atomic<float>* slopeTime = nullptr;
        std::atomic<float>* slopeLevel = nullptr;
        std::atomic<float>* decay = nullptr;
        std::atomic<float>* sustain = nullptr;
        std::atomic<float>* release = nullptr;
        std::atomic<float>* amount = nullptr;
        std::atomic<float>* curve = nullptr;
    };
    std::array<EgRefs, zeta::kNumEgs> egs{};

    struct LfoRefs {
        std::atomic<float>* wave1 = nullptr;
        std::atomic<float>* wave2 = nullptr;
        std::atomic<float>* morph = nullptr;
        std::atomic<float>* combine = nullptr;
        std::atomic<float>* speed = nullptr;
        std::atomic<float>* sync = nullptr;
        std::atomic<float>* phase = nullptr;
        std::atomic<float>* delay = nullptr;
        std::atomic<float>* fade = nullptr;
    };
    std::array<LfoRefs, zeta::kNumLfos> lfos{};

    struct ModRefs {
        std::atomic<float>* src = nullptr;
        std::atomic<float>* minRange = nullptr;
        std::atomic<float>* amount = nullptr;
        std::atomic<float>* curve = nullptr;
        std::atomic<float>* ctrl = nullptr;
        std::atomic<float>* dst = nullptr;
    };
    std::array<ModRefs, zeta::kNumModRows> modRows{};

    // FX
    std::atomic<float>* distMode = nullptr;
    std::atomic<float>* distDrive = nullptr;
    std::atomic<float>* distTone = nullptr;
    std::atomic<float>* distLevel = nullptr;

    std::atomic<float>* modMode = nullptr;
    std::atomic<float>* modRate = nullptr;
    std::atomic<float>* modDepth = nullptr;
    std::atomic<float>* modFbk = nullptr;
    std::atomic<float>* modTone = nullptr;
    std::atomic<float>* modMix = nullptr;

    std::atomic<float>* compMode = nullptr;
    std::atomic<float>* compThresh = nullptr;
    std::atomic<float>* compRatio = nullptr;
    std::atomic<float>* compGain = nullptr;

    std::atomic<float>* dlyMode = nullptr;
    std::atomic<float>* dlySyncL = nullptr;
    std::atomic<float>* dlySyncR = nullptr;
    std::atomic<float>* dlyFbk = nullptr;
    std::atomic<float>* dlyLoCut = nullptr;
    std::atomic<float>* dlyHiCut = nullptr;
    std::atomic<float>* dlyMix = nullptr;

    std::atomic<float>* revMode = nullptr;
    std::atomic<float>* revSize = nullptr;
    std::atomic<float>* revDamp = nullptr;
    std::atomic<float>* revLoCut = nullptr;
    std::atomic<float>* revHiCut = nullptr;
    std::atomic<float>* revMix = nullptr;

    std::atomic<float>* eqMode = nullptr;
    std::array<std::atomic<float>*, zeta::kNumEqBands> eqBands{};
    std::atomic<float>* cabSim = nullptr;

    std::array<std::atomic<float>*, suite::ExtendedSettings::kNumMacros> macros{};

    void bind(juce::AudioProcessorValueTreeState& apvts) noexcept;
    void applyToPatch(zeta::ZetaPatch& p, const MidiCcMapping* cc = nullptr) const noexcept;
};

juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();
void syncApvtsFromPatch(juce::AudioProcessorValueTreeState& apvts,
                        const zeta::ZetaPatch& p,
                        const std::function<bool(const juce::String&)>& isLocked = {});

} // namespace zeta_plugin
