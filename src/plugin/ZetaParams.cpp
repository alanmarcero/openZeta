// SPDX-License-Identifier: MPL-2.0
#include "plugin/ZetaParams.h"

#include <algorithm>
#include <cmath>

namespace zeta_plugin {

namespace {

inline float loadOr(const std::atomic<float>* ptr, float fallback) noexcept {
    return (ptr != nullptr) ? ptr->load(std::memory_order_relaxed) : fallback;
}

inline int loadIntOr(const std::atomic<float>* ptr, int lo, int hi, int fallback) noexcept {
    if (ptr == nullptr)
        return fallback;
    return std::clamp(static_cast<int>(std::lround(ptr->load(std::memory_order_relaxed))), lo, hi);
}

void setParamPlain(juce::AudioProcessorValueTreeState& apvts,
                   const juce::String& id,
                   float plainVal,
                   const std::function<bool(const juce::String&)>& isLocked) {
    if (isLocked && isLocked(id))
        return;
    if (auto* p = apvts.getParameter(id))
        p->setValueNotifyingHost(std::clamp(p->convertTo0to1(plainVal), 0.0f, 1.0f));
}

juce::StringArray makeChoiceArray(int count, const char* (*nameFn)(int) noexcept) {
    juce::StringArray arr;
    for (int i = 0; i < count; ++i)
        arr.add(nameFn(i));
    return arr;
}

} // namespace

juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout() {
    juce::AudioProcessorValueTreeState::ParameterLayout layout;

    const auto init = zeta::ZetaPatch::makeInit();

    // Global & Voice
    layout.add(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{"poly_mode", 1}, "Poly Mode",
        juce::StringArray{"Poly", "Mono", "Legato"}, init.polyMode));
    layout.add(std::make_unique<juce::AudioParameterInt>(
        juce::ParameterID{"max_voices", 1}, "Max Voices", 1, zeta::kMaxPolyVoices, init.maxVoices));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"glide_time", 1}, "Glide Time",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.001f), init.glideTime));
    layout.add(std::make_unique<juce::AudioParameterInt>(
        juce::ParameterID{"bend_up", 1}, "Pitch Bend Up", 0, 24, init.bendUp));
    layout.add(std::make_unique<juce::AudioParameterInt>(
        juce::ParameterID{"bend_down", 1}, "Pitch Bend Down", 0, 24, init.bendDown));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"xy_x", 1}, "X-Y Pad X",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.001f), init.xyX));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"xy_y", 1}, "X-Y Pad Y",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.001f), init.xyY));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"main_level", 1}, "Voice Main Level",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.001f), init.mainLevel));
    layout.add(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{"flt_routing", 1}, "Filter Routing",
        juce::StringArray{"Parallel", "Serial"}, init.filterRouting));

    // Arpeggiator
    layout.add(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID{"arp_on", 1}, "Arp Enable", init.arp.enabled));
    layout.add(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{"arp_mode", 1}, "Arp Mode",
        juce::StringArray{"Up", "Down", "Up/Down", "Random", "Chord"}, init.arp.mode));
    layout.add(std::make_unique<juce::AudioParameterInt>(
        juce::ParameterID{"arp_octaves", 1}, "Arp Octaves", 1, 4, init.arp.octaves));
    layout.add(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{"arp_sync", 1}, "Arp Sync",
        juce::StringArray{"1/4", "1/8", "1/8D", "1/8T", "1/16", "1/16D", "1/16T", "1/32"}, init.arp.sync));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"arp_gate", 1}, "Arp Gate",
        juce::NormalisableRange<float>(0.05f, 1.0f, 0.005f), init.arp.gate));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"arp_swing", 1}, "Arp Swing",
        juce::NormalisableRange<float>(0.0f, 0.60f, 0.005f), init.arp.swing));

    // Built-in Analog Unison group (default Analog 60%)
    layout.add(suite::createAnalogUnisonParamGroup());

    // 8 Assignable Macros
    for (int m = 0; m < suite::ExtendedSettings::kNumMacros; ++m) {
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{macroParamId(m), 1}, "Macro " + juce::String(m + 1),
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.001f), 0.0f));
    }

    // 6 Oscillators x (10 core params + 14 Waveshapers)
    const auto waveChoices  = makeChoiceArray(zeta::kTotalWaveforms, &zeta::waveformName);
    const auto modeChoices  = makeChoiceArray(8, &zeta::oscModeName);
    const auto groupChoices = makeChoiceArray(5, &zeta::oscGroupName);

    for (int o = 0; o < zeta::kNumOscs; ++o) {
        const auto& op = init.oscs[static_cast<size_t>(o)];
        const juce::String pfx = "Osc " + juce::String(o + 1) + " ";

        layout.add(std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID{oscParamId(o, "wave"), 1}, pfx + "Waveform", waveChoices, op.wave));
        layout.add(std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID{oscParamId(o, "mode"), 1}, pfx + "Mode", modeChoices, op.mode));
        layout.add(std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID{oscParamId(o, "group"), 1}, pfx + "Group", groupChoices, op.group));
        layout.add(std::make_unique<juce::AudioParameterInt>(
            juce::ParameterID{oscParamId(o, "oct"), 1}, pfx + "Octave", -5, 5, op.octave));
        layout.add(std::make_unique<juce::AudioParameterInt>(
            juce::ParameterID{oscParamId(o, "semi"), 1}, pfx + "Transpose", -12, 12, op.transpose));
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{oscParamId(o, "fine"), 1}, pfx + "Fine Tune",
            juce::NormalisableRange<float>(-1.0f, 1.0f, 0.005f), op.fine));
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{oscParamId(o, "phase"), 1}, pfx + "Phase / Multi Detune",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), op.phase));
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{oscParamId(o, "bus"), 1}, pfx + "Filter Bus 1/2",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), op.bus));
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{oscParamId(o, "pan"), 1}, pfx + "Pan",
            juce::NormalisableRange<float>(-1.0f, 1.0f, 0.005f), op.pan));
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{oscParamId(o, "level"), 1}, pfx + "Level",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), op.level));

        for (int s = 0; s < zeta::kNumShapers; ++s) {
            layout.add(std::make_unique<juce::AudioParameterFloat>(
                juce::ParameterID{oscShaperParamId(o, s), 1},
                pfx + zeta::shaperName(s),
                juce::NormalisableRange<float>(0.0f, 1.0f, 0.002f),
                op.shapers[static_cast<size_t>(s)]));
        }
    }

    // Dual 36 dB Multimode Separation Filters
    const auto fltChoices = makeChoiceArray(11, &zeta::filterTypeName);
    for (int f = 0; f < zeta::kNumFilters; ++f) {
        const auto& fp = init.filters[static_cast<size_t>(f)];
        const juce::String pfx = "Filter " + juce::String(f + 1) + " ";

        layout.add(std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID{fltParamId(f, "type"), 1}, pfx + "Type", fltChoices, fp.type));
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{fltParamId(f, "cutoff"), 1}, pfx + "Cutoff",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.001f), fp.cutoff));
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{fltParamId(f, "reso"), 1}, pfx + "Resonance",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.002f), fp.reso));
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{fltParamId(f, "sep"), 1}, pfx + "Separation",
            juce::NormalisableRange<float>(-1.0f, 1.0f, 0.005f), fp.separation));
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{fltParamId(f, "pan"), 1}, pfx + "Pan",
            juce::NormalisableRange<float>(-1.0f, 1.0f, 0.005f), fp.pan));
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{fltParamId(f, "level"), 1}, pfx + "Level",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), fp.level));
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{fltParamId(f, "limiter"), 1}, pfx + "Limiter",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), fp.limiter));
    }

    // 8x 6-Stage Sloped Envelopes
    static constexpr const char* kEgTitles[8] = {
        "EG 1", "EG 2", "EG 3", "EG 4", "EG 5", "EG 6", "Amp EG", "Pitch EG"
    };
    for (int e = 0; e < zeta::kNumEgs; ++e) {
        const auto& ep = init.egs[static_cast<size_t>(e)];
        const juce::String pfx = juce::String(kEgTitles[e]) + " ";

        layout.add(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{egParamId(e, "delay"), 1}, pfx + "Delay",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.002f), ep.delay));
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{egParamId(e, "attack"), 1}, pfx + "Attack",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.002f), ep.attack));
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{egParamId(e, "slope_time"), 1}, pfx + "Slope Time",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.002f), ep.slopeTime));
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{egParamId(e, "slope_level"), 1}, pfx + "Slope Level",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.002f), ep.slopeLevel));
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{egParamId(e, "decay"), 1}, pfx + "Decay",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.002f), ep.decay));
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{egParamId(e, "sustain"), 1}, pfx + "Sustain",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.002f), ep.sustain));
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{egParamId(e, "release"), 1}, pfx + "Release",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.002f), ep.release));

        const float minAmt = (e == zeta::kEgAmpIdx) ? 0.0f : -1.0f;
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{egParamId(e, "amount"), 1}, pfx + "Amount",
            juce::NormalisableRange<float>(minAmt, 1.0f, 0.005f), ep.amount));
        layout.add(std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID{egParamId(e, "curve"), 1}, pfx + "Curve",
            juce::StringArray{"Linear", "Exponential", "Convex"}, ep.curve));
    }

    // 8 Dual-Waveform Morphing LFOs
    const auto lfoWaves = makeChoiceArray(zeta::kNumFactoryWaves, &zeta::waveformName);
    const juce::StringArray lfoCombines{
        "Time Morph", "Add", "Subtract", "Multiply", "Minimum", "Maximum", "Half 1", "Half 2", "One-Shot"
    };
    for (int l = 0; l < zeta::kNumLfos; ++l) {
        const auto& lp = init.lfos[static_cast<size_t>(l)];
        const juce::String pfx = (l < 6)
            ? ("LFO " + juce::String(l + 1) + " ")
            : ("Global LFO " + juce::String(l - 5) + " ");

        layout.add(std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID{lfoParamId(l, "wave1"), 1}, pfx + "Wave 1", lfoWaves, lp.wave1));
        layout.add(std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID{lfoParamId(l, "wave2"), 1}, pfx + "Wave 2", lfoWaves, lp.wave2));
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{lfoParamId(l, "morph"), 1}, pfx + "Morph",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), lp.morph));
        layout.add(std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID{lfoParamId(l, "combine"), 1}, pfx + "Combine", lfoCombines, lp.combine));
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{lfoParamId(l, "speed"), 1}, pfx + "Rate",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.002f), lp.speed));
        layout.add(std::make_unique<juce::AudioParameterInt>(
            juce::ParameterID{lfoParamId(l, "sync"), 1}, pfx + "Tempo Sync", 0, 24, lp.sync));
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{lfoParamId(l, "phase"), 1}, pfx + "Phase",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), lp.phase));
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{lfoParamId(l, "delay"), 1}, pfx + "Delay",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), lp.delay));
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{lfoParamId(l, "fade"), 1}, pfx + "Fade-In",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), lp.fadeIn));
    }

    // 16-Row Curved Modulation Matrix
    const auto modSrcs   = makeChoiceArray(35, &zeta::modSourceName);
    const auto modCurves = makeChoiceArray(16, &zeta::modCurveName);
    const auto modCtrls  = makeChoiceArray(21, &zeta::modControlName);
    const auto modDsts   = makeChoiceArray(87, &zeta::modDestName);

    for (int r = 0; r < zeta::kNumModRows; ++r) {
        const auto& mr = init.modRows[static_cast<size_t>(r)];
        const juce::String pfx = "Matrix " + juce::String(r + 1) + " ";

        layout.add(std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID{modParamId(r, "src"), 1}, pfx + "Source", modSrcs, mr.source));
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{modParamId(r, "min"), 1}, pfx + "Min Range",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), mr.minRange));
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{modParamId(r, "amt"), 1}, pfx + "Amount",
            juce::NormalisableRange<float>(-1.0f, 1.0f, 0.005f), mr.amount));
        layout.add(std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID{modParamId(r, "curve"), 1}, pfx + "Curve", modCurves, mr.curve));
        layout.add(std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID{modParamId(r, "ctrl"), 1}, pfx + "Control", modCtrls, mr.control));
        layout.add(std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID{modParamId(r, "dst"), 1}, pfx + "Destination", modDsts, mr.destination));
    }

    // 6-Stage Mastering FX + 7-Band Graphic EQ + 30-Curve Cabinet Simulator
    layout.add(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{"dist_mode", 1}, "Distortion Mode",
        juce::StringArray{"Off", "Soft Drive", "Tube Sat", "Hard Clip", "Heavy Metal", "Decimator", "Wavefold"},
        init.fx.distMode));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"dist_drive", 1}, "Distortion Drive",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), init.fx.distDrive));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"dist_tone", 1}, "Distortion Tone",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), init.fx.distTone));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"dist_level", 1}, "Distortion Level",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), init.fx.distLevel));

    layout.add(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{"mod_mode", 1}, "Modulator Mode",
        juce::StringArray{"Off", "Mono Chorus", "Stereo Chorus", "6-Voice Chorus", "Stereo Flanger", "Quad Phaser"},
        init.fx.modMode));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"mod_rate", 1}, "Modulator Rate",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), init.fx.modRate));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"mod_depth", 1}, "Modulator Depth",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), init.fx.modDepth));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"mod_fbk", 1}, "Modulator Feedback",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), init.fx.modFeedback));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"mod_tone", 1}, "Modulator Tone",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), init.fx.modTone));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"mod_mix", 1}, "Modulator Mix",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), init.fx.modMix));

    layout.add(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{"comp_mode", 1}, "Compressor Mode",
        juce::StringArray{"Off", "Fast", "Medium", "Slow"}, init.fx.compMode));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"comp_thresh", 1}, "Compressor Threshold",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), init.fx.compThreshold));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"comp_ratio", 1}, "Compressor Ratio",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), init.fx.compRatio));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"comp_gain", 1}, "Compressor Gain",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), init.fx.compGain));

    layout.add(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{"dly_mode", 1}, "Delay Mode",
        juce::StringArray{"Off", "Mono", "Stereo", "Ping-Pong", "Cross"}, init.fx.delayMode));
    const juce::StringArray dlyDivs{
        "1/32", "1/16T", "1/16", "1/8T", "1/16D", "1/8", "1/4T", "1/8D",
        "1/4", "1/2T", "1/4D", "1/2", "1/2D", "1/1", "1/8B", "1/8DB"
    };
    layout.add(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{"dly_sync_l", 1}, "Delay Left Sync", dlyDivs, init.fx.delaySyncL));
    layout.add(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{"dly_sync_r", 1}, "Delay Right Sync", dlyDivs, init.fx.delaySyncR));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"dly_fbk", 1}, "Delay Feedback",
        juce::NormalisableRange<float>(0.0f, 0.92f, 0.005f), init.fx.delayFeedback));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"dly_locut", 1}, "Delay Low Cut",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), init.fx.delayLowCut));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"dly_hicut", 1}, "Delay High Cut",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), init.fx.delayHighCut));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"dly_mix", 1}, "Delay Mix",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), init.fx.delayMix));

    layout.add(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{"rev_mode", 1}, "Reverb Mode",
        juce::StringArray{"Off", "Small Room", "Mid Hall", "Big Hall", "Lush Plate"}, init.fx.revMode));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"rev_size", 1}, "Reverb Size",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), init.fx.revSize));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"rev_damp", 1}, "Reverb Damping",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), init.fx.revDamp));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"rev_locut", 1}, "Reverb Low Cut",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), init.fx.revLowCut));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"rev_hicut", 1}, "Reverb High Cut",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), init.fx.revHighCut));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"rev_mix", 1}, "Reverb Mix",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), init.fx.revMix));

    const auto eqModes = makeChoiceArray(13, &zeta::eqModeName);
    const auto cabSims = makeChoiceArray(zeta::kNumCabCurves, &zeta::cabSimName);
    layout.add(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{"eq_mode", 1}, "EQ Mode", eqModes, init.fx.eqMode));
    static constexpr const char* kEqFreqLabels[7] = {
        "EQ 63 Hz", "EQ 160 Hz", "EQ 400 Hz", "EQ 1 kHz", "EQ 2.5 kHz", "EQ 6.3 kHz", "EQ 16 kHz"
    };
    for (int b = 0; b < zeta::kNumEqBands; ++b) {
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{eqBandParamId(b), 1}, kEqFreqLabels[b],
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f),
            init.fx.eqBands[static_cast<size_t>(b)],
            juce::AudioParameterFloatAttributes().withStringFromValueFunction([](float v, int) {
                const float db = (v - 0.5f) * 24.0f;
                return (db >= 0.0f ? "+" : "") + juce::String(db, 1) + " dB";
            })));
    }
    layout.add(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{"cab_sim", 1}, "Cabinet Simulator", cabSims, init.fx.cabSim));

    return layout;
}

void RawParamTable::bind(juce::AudioProcessorValueTreeState& apvts) noexcept {
    polyMode   = apvts.getRawParameterValue("poly_mode");
    maxVoices  = apvts.getRawParameterValue("max_voices");
    glideTime  = apvts.getRawParameterValue("glide_time");
    bendUp     = apvts.getRawParameterValue("bend_up");
    bendDown   = apvts.getRawParameterValue("bend_down");
    xyX        = apvts.getRawParameterValue("xy_x");
    xyY        = apvts.getRawParameterValue("xy_y");
    mainLevel  = apvts.getRawParameterValue("main_level");
    fltRouting = apvts.getRawParameterValue("flt_routing");

    arpOn      = apvts.getRawParameterValue("arp_on");
    arpMode    = apvts.getRawParameterValue("arp_mode");
    arpOctaves = apvts.getRawParameterValue("arp_octaves");
    arpSync    = apvts.getRawParameterValue("arp_sync");
    arpGate    = apvts.getRawParameterValue("arp_gate");
    arpSwing   = apvts.getRawParameterValue("arp_swing");

    for (int o = 0; o < zeta::kNumOscs; ++o) {
        auto& r = oscs[static_cast<size_t>(o)];
        r.wave  = apvts.getRawParameterValue(oscParamId(o, "wave"));
        r.mode  = apvts.getRawParameterValue(oscParamId(o, "mode"));
        r.group = apvts.getRawParameterValue(oscParamId(o, "group"));
        r.oct   = apvts.getRawParameterValue(oscParamId(o, "oct"));
        r.semi  = apvts.getRawParameterValue(oscParamId(o, "semi"));
        r.fine  = apvts.getRawParameterValue(oscParamId(o, "fine"));
        r.phase = apvts.getRawParameterValue(oscParamId(o, "phase"));
        r.bus   = apvts.getRawParameterValue(oscParamId(o, "bus"));
        r.pan   = apvts.getRawParameterValue(oscParamId(o, "pan"));
        r.level = apvts.getRawParameterValue(oscParamId(o, "level"));
        for (int s = 0; s < zeta::kNumShapers; ++s)
            r.shapers[static_cast<size_t>(s)] = apvts.getRawParameterValue(oscShaperParamId(o, s));
    }

    for (int f = 0; f < zeta::kNumFilters; ++f) {
        auto& r = filters[static_cast<size_t>(f)];
        r.type    = apvts.getRawParameterValue(fltParamId(f, "type"));
        r.cutoff  = apvts.getRawParameterValue(fltParamId(f, "cutoff"));
        r.reso    = apvts.getRawParameterValue(fltParamId(f, "reso"));
        r.sep     = apvts.getRawParameterValue(fltParamId(f, "sep"));
        r.pan     = apvts.getRawParameterValue(fltParamId(f, "pan"));
        r.level   = apvts.getRawParameterValue(fltParamId(f, "level"));
        r.limiter = apvts.getRawParameterValue(fltParamId(f, "limiter"));
    }

    for (int e = 0; e < zeta::kNumEgs; ++e) {
        auto& r = egs[static_cast<size_t>(e)];
        r.delay      = apvts.getRawParameterValue(egParamId(e, "delay"));
        r.attack     = apvts.getRawParameterValue(egParamId(e, "attack"));
        r.slopeTime  = apvts.getRawParameterValue(egParamId(e, "slope_time"));
        r.slopeLevel = apvts.getRawParameterValue(egParamId(e, "slope_level"));
        r.decay      = apvts.getRawParameterValue(egParamId(e, "decay"));
        r.sustain    = apvts.getRawParameterValue(egParamId(e, "sustain"));
        r.release    = apvts.getRawParameterValue(egParamId(e, "release"));
        r.amount     = apvts.getRawParameterValue(egParamId(e, "amount"));
        r.curve      = apvts.getRawParameterValue(egParamId(e, "curve"));
    }

    for (int l = 0; l < zeta::kNumLfos; ++l) {
        auto& r = lfos[static_cast<size_t>(l)];
        r.wave1   = apvts.getRawParameterValue(lfoParamId(l, "wave1"));
        r.wave2   = apvts.getRawParameterValue(lfoParamId(l, "wave2"));
        r.morph   = apvts.getRawParameterValue(lfoParamId(l, "morph"));
        r.combine = apvts.getRawParameterValue(lfoParamId(l, "combine"));
        r.speed   = apvts.getRawParameterValue(lfoParamId(l, "speed"));
        r.sync    = apvts.getRawParameterValue(lfoParamId(l, "sync"));
        r.phase   = apvts.getRawParameterValue(lfoParamId(l, "phase"));
        r.delay   = apvts.getRawParameterValue(lfoParamId(l, "delay"));
        r.fade    = apvts.getRawParameterValue(lfoParamId(l, "fade"));
    }

    for (int row = 0; row < zeta::kNumModRows; ++row) {
        auto& r = modRows[static_cast<size_t>(row)];
        r.src      = apvts.getRawParameterValue(modParamId(row, "src"));
        r.minRange = apvts.getRawParameterValue(modParamId(row, "min"));
        r.amount   = apvts.getRawParameterValue(modParamId(row, "amt"));
        r.curve    = apvts.getRawParameterValue(modParamId(row, "curve"));
        r.ctrl     = apvts.getRawParameterValue(modParamId(row, "ctrl"));
        r.dst      = apvts.getRawParameterValue(modParamId(row, "dst"));
    }

    distMode  = apvts.getRawParameterValue("dist_mode");
    distDrive = apvts.getRawParameterValue("dist_drive");
    distTone  = apvts.getRawParameterValue("dist_tone");
    distLevel = apvts.getRawParameterValue("dist_level");

    modMode  = apvts.getRawParameterValue("mod_mode");
    modRate  = apvts.getRawParameterValue("mod_rate");
    modDepth = apvts.getRawParameterValue("mod_depth");
    modFbk   = apvts.getRawParameterValue("mod_fbk");
    modTone  = apvts.getRawParameterValue("mod_tone");
    modMix   = apvts.getRawParameterValue("mod_mix");

    compMode   = apvts.getRawParameterValue("comp_mode");
    compThresh = apvts.getRawParameterValue("comp_thresh");
    compRatio  = apvts.getRawParameterValue("comp_ratio");
    compGain   = apvts.getRawParameterValue("comp_gain");

    dlyMode  = apvts.getRawParameterValue("dly_mode");
    dlySyncL = apvts.getRawParameterValue("dly_sync_l");
    dlySyncR = apvts.getRawParameterValue("dly_sync_r");
    dlyFbk   = apvts.getRawParameterValue("dly_fbk");
    dlyLoCut = apvts.getRawParameterValue("dly_locut");
    dlyHiCut = apvts.getRawParameterValue("dly_hicut");
    dlyMix   = apvts.getRawParameterValue("dly_mix");

    revMode  = apvts.getRawParameterValue("rev_mode");
    revSize  = apvts.getRawParameterValue("rev_size");
    revDamp  = apvts.getRawParameterValue("rev_damp");
    revLoCut = apvts.getRawParameterValue("rev_locut");
    revHiCut = apvts.getRawParameterValue("rev_hicut");
    revMix   = apvts.getRawParameterValue("rev_mix");

    eqMode = apvts.getRawParameterValue("eq_mode");
    for (int b = 0; b < zeta::kNumEqBands; ++b)
        eqBands[static_cast<size_t>(b)] = apvts.getRawParameterValue(eqBandParamId(b));
    cabSim = apvts.getRawParameterValue("cab_sim");

    for (int m = 0; m < suite::ExtendedSettings::kNumMacros; ++m)
        macros[static_cast<size_t>(m)] = apvts.getRawParameterValue(macroParamId(m));
}

void RawParamTable::applyToPatch(zeta::ZetaPatch& p) const noexcept {
    p.polyMode      = loadIntOr(polyMode, 0, 2, p.polyMode);
    p.maxVoices     = loadIntOr(maxVoices, 1, zeta::kMaxPolyVoices, p.maxVoices);
    p.glideTime     = loadOr(glideTime, p.glideTime);
    p.bendUp        = loadIntOr(bendUp, 0, 24, p.bendUp);
    p.bendDown      = loadIntOr(bendDown, 0, 24, p.bendDown);
    p.xyX           = loadOr(xyX, p.xyX);
    p.xyY           = loadOr(xyY, p.xyY);
    p.mainLevel     = loadOr(mainLevel, p.mainLevel);
    p.filterRouting = loadIntOr(fltRouting, 0, 1, p.filterRouting);

    p.arp.enabled = loadOr(arpOn, p.arp.enabled ? 1.0f : 0.0f) >= 0.5f;
    p.arp.mode    = loadIntOr(arpMode, 0, 4, p.arp.mode);
    p.arp.octaves = loadIntOr(arpOctaves, 1, 4, p.arp.octaves);
    p.arp.sync    = loadIntOr(arpSync, 0, 7, p.arp.sync);
    p.arp.gate    = loadOr(arpGate, p.arp.gate);
    p.arp.swing   = loadOr(arpSwing, p.arp.swing);

    for (int o = 0; o < zeta::kNumOscs; ++o) {
        const auto& r = oscs[static_cast<size_t>(o)];
        auto& dst = p.oscs[static_cast<size_t>(o)];
        dst.wave      = loadIntOr(r.wave, 0, zeta::kTotalWaveforms - 1, dst.wave);
        dst.mode      = loadIntOr(r.mode, 0, 7, dst.mode);
        dst.group     = loadIntOr(r.group, 0, 4, dst.group);
        dst.octave    = loadIntOr(r.oct, -5, 5, dst.octave);
        dst.transpose = loadIntOr(r.semi, -12, 12, dst.transpose);
        dst.fine      = loadOr(r.fine, dst.fine);
        dst.phase     = loadOr(r.phase, dst.phase);
        dst.bus       = loadOr(r.bus, dst.bus);
        dst.pan       = loadOr(r.pan, dst.pan);
        dst.level     = loadOr(r.level, dst.level);
        for (int s = 0; s < zeta::kNumShapers; ++s)
            dst.shapers[static_cast<size_t>(s)] = loadOr(r.shapers[static_cast<size_t>(s)], dst.shapers[static_cast<size_t>(s)]);
    }

    for (int f = 0; f < zeta::kNumFilters; ++f) {
        const auto& r = filters[static_cast<size_t>(f)];
        auto& dst = p.filters[static_cast<size_t>(f)];
        dst.type       = loadIntOr(r.type, 0, 10, dst.type);
        dst.cutoff     = loadOr(r.cutoff, dst.cutoff);
        dst.reso       = loadOr(r.reso, dst.reso);
        dst.separation = loadOr(r.sep, dst.separation);
        dst.pan        = loadOr(r.pan, dst.pan);
        dst.level      = loadOr(r.level, dst.level);
        dst.limiter    = loadOr(r.limiter, dst.limiter);
    }

    for (int e = 0; e < zeta::kNumEgs; ++e) {
        const auto& r = egs[static_cast<size_t>(e)];
        auto& dst = p.egs[static_cast<size_t>(e)];
        dst.delay      = loadOr(r.delay, dst.delay);
        dst.attack     = loadOr(r.attack, dst.attack);
        dst.slopeTime  = loadOr(r.slopeTime, dst.slopeTime);
        dst.slopeLevel = loadOr(r.slopeLevel, dst.slopeLevel);
        dst.decay      = loadOr(r.decay, dst.decay);
        dst.sustain    = loadOr(r.sustain, dst.sustain);
        dst.release    = loadOr(r.release, dst.release);
        dst.amount     = loadOr(r.amount, dst.amount);
        dst.curve      = loadIntOr(r.curve, 0, 2, dst.curve);
    }

    for (int l = 0; l < zeta::kNumLfos; ++l) {
        const auto& r = lfos[static_cast<size_t>(l)];
        auto& dst = p.lfos[static_cast<size_t>(l)];
        dst.wave1   = loadIntOr(r.wave1, 0, zeta::kNumFactoryWaves - 1, dst.wave1);
        dst.wave2   = loadIntOr(r.wave2, 0, zeta::kNumFactoryWaves - 1, dst.wave2);
        dst.morph   = loadOr(r.morph, dst.morph);
        dst.combine = loadIntOr(r.combine, 0, 8, dst.combine);
        dst.speed   = loadOr(r.speed, dst.speed);
        dst.sync    = loadIntOr(r.sync, 0, 24, dst.sync);
        dst.phase   = loadOr(r.phase, dst.phase);
        dst.delay   = loadOr(r.delay, dst.delay);
        dst.fadeIn  = loadOr(r.fade, dst.fadeIn);
    }

    for (int row = 0; row < zeta::kNumModRows; ++row) {
        const auto& r = modRows[static_cast<size_t>(row)];
        auto& dst = p.modRows[static_cast<size_t>(row)];
        dst.source      = loadIntOr(r.src, 0, 34, dst.source);
        dst.minRange    = loadOr(r.minRange, dst.minRange);
        dst.amount      = loadOr(r.amount, dst.amount);
        dst.curve       = loadIntOr(r.curve, 0, 15, dst.curve);
        dst.control     = loadIntOr(r.ctrl, 0, 20, dst.control);
        dst.destination = loadIntOr(r.dst, 0, 86, dst.destination);
        dst.enabled     = (dst.source != 0 && dst.destination != 0);
    }

    p.fx.distMode  = loadIntOr(distMode, 0, 6, p.fx.distMode);
    p.fx.distDrive = loadOr(distDrive, p.fx.distDrive);
    p.fx.distTone  = loadOr(distTone, p.fx.distTone);
    p.fx.distLevel = loadOr(distLevel, p.fx.distLevel);

    p.fx.modMode     = loadIntOr(modMode, 0, 5, p.fx.modMode);
    p.fx.modRate     = loadOr(modRate, p.fx.modRate);
    p.fx.modDepth    = loadOr(modDepth, p.fx.modDepth);
    p.fx.modFeedback = loadOr(modFbk, p.fx.modFeedback);
    p.fx.modTone     = loadOr(modTone, p.fx.modTone);
    p.fx.modMix      = loadOr(modMix, p.fx.modMix);

    p.fx.compMode      = loadIntOr(compMode, 0, 3, p.fx.compMode);
    p.fx.compThreshold = loadOr(compThresh, p.fx.compThreshold);
    p.fx.compRatio     = loadOr(compRatio, p.fx.compRatio);
    p.fx.compGain      = loadOr(compGain, p.fx.compGain);

    p.fx.delayMode     = loadIntOr(dlyMode, 0, 4, p.fx.delayMode);
    p.fx.delaySyncL    = loadIntOr(dlySyncL, 0, 15, p.fx.delaySyncL);
    p.fx.delaySyncR    = loadIntOr(dlySyncR, 0, 15, p.fx.delaySyncR);
    p.fx.delayFeedback = loadOr(dlyFbk, p.fx.delayFeedback);
    p.fx.delayLowCut   = loadOr(dlyLoCut, p.fx.delayLowCut);
    p.fx.delayHighCut  = loadOr(dlyHiCut, p.fx.delayHighCut);
    p.fx.delayMix      = loadOr(dlyMix, p.fx.delayMix);

    p.fx.revMode    = loadIntOr(revMode, 0, 4, p.fx.revMode);
    p.fx.revSize    = loadOr(revSize, p.fx.revSize);
    p.fx.revDamp    = loadOr(revDamp, p.fx.revDamp);
    p.fx.revLowCut  = loadOr(revLoCut, p.fx.revLowCut);
    p.fx.revHighCut = loadOr(revHiCut, p.fx.revHighCut);
    p.fx.revMix     = loadOr(revMix, p.fx.revMix);

    p.fx.eqMode = loadIntOr(eqMode, 0, 12, p.fx.eqMode);
    for (int b = 0; b < zeta::kNumEqBands; ++b)
        p.fx.eqBands[static_cast<size_t>(b)] = loadOr(eqBands[static_cast<size_t>(b)], p.fx.eqBands[static_cast<size_t>(b)]);
    p.fx.cabSim = loadIntOr(cabSim, 0, zeta::kNumCabCurves - 1, p.fx.cabSim);
}

void syncApvtsFromPatch(juce::AudioProcessorValueTreeState& apvts,
                        const zeta::ZetaPatch& p,
                        const std::function<bool(const juce::String&)>& isLocked) {
    setParamPlain(apvts, "poly_mode",   static_cast<float>(p.polyMode), isLocked);
    setParamPlain(apvts, "max_voices",  static_cast<float>(p.maxVoices), isLocked);
    setParamPlain(apvts, "glide_time",  p.glideTime, isLocked);
    setParamPlain(apvts, "bend_up",     static_cast<float>(p.bendUp), isLocked);
    setParamPlain(apvts, "bend_down",   static_cast<float>(p.bendDown), isLocked);
    setParamPlain(apvts, "xy_x",        p.xyX, isLocked);
    setParamPlain(apvts, "xy_y",        p.xyY, isLocked);
    setParamPlain(apvts, "main_level",  p.mainLevel, isLocked);
    setParamPlain(apvts, "flt_routing", static_cast<float>(p.filterRouting), isLocked);

    setParamPlain(apvts, "arp_on",      p.arp.enabled ? 1.0f : 0.0f, isLocked);
    setParamPlain(apvts, "arp_mode",    static_cast<float>(p.arp.mode), isLocked);
    setParamPlain(apvts, "arp_octaves", static_cast<float>(p.arp.octaves), isLocked);
    setParamPlain(apvts, "arp_sync",    static_cast<float>(p.arp.sync), isLocked);
    setParamPlain(apvts, "arp_gate",    p.arp.gate, isLocked);
    setParamPlain(apvts, "arp_swing",   p.arp.swing, isLocked);

    for (int o = 0; o < zeta::kNumOscs; ++o) {
        const auto& op = p.oscs[static_cast<size_t>(o)];
        setParamPlain(apvts, oscParamId(o, "wave"),  static_cast<float>(op.wave), isLocked);
        setParamPlain(apvts, oscParamId(o, "mode"),  static_cast<float>(op.mode), isLocked);
        setParamPlain(apvts, oscParamId(o, "group"), static_cast<float>(op.group), isLocked);
        setParamPlain(apvts, oscParamId(o, "oct"),   static_cast<float>(op.octave), isLocked);
        setParamPlain(apvts, oscParamId(o, "semi"),  static_cast<float>(op.transpose), isLocked);
        setParamPlain(apvts, oscParamId(o, "fine"),  op.fine, isLocked);
        setParamPlain(apvts, oscParamId(o, "phase"), op.phase, isLocked);
        setParamPlain(apvts, oscParamId(o, "bus"),   op.bus, isLocked);
        setParamPlain(apvts, oscParamId(o, "pan"),   op.pan, isLocked);
        setParamPlain(apvts, oscParamId(o, "level"), op.level, isLocked);
        for (int s = 0; s < zeta::kNumShapers; ++s)
            setParamPlain(apvts, oscShaperParamId(o, s), op.shapers[static_cast<size_t>(s)], isLocked);
    }

    for (int f = 0; f < zeta::kNumFilters; ++f) {
        const auto& fp = p.filters[static_cast<size_t>(f)];
        setParamPlain(apvts, fltParamId(f, "type"),    static_cast<float>(fp.type), isLocked);
        setParamPlain(apvts, fltParamId(f, "cutoff"),  fp.cutoff, isLocked);
        setParamPlain(apvts, fltParamId(f, "reso"),    fp.reso, isLocked);
        setParamPlain(apvts, fltParamId(f, "sep"),     fp.separation, isLocked);
        setParamPlain(apvts, fltParamId(f, "pan"),     fp.pan, isLocked);
        setParamPlain(apvts, fltParamId(f, "level"),   fp.level, isLocked);
        setParamPlain(apvts, fltParamId(f, "limiter"), fp.limiter, isLocked);
    }

    for (int e = 0; e < zeta::kNumEgs; ++e) {
        const auto& ep = p.egs[static_cast<size_t>(e)];
        setParamPlain(apvts, egParamId(e, "delay"),       ep.delay, isLocked);
        setParamPlain(apvts, egParamId(e, "attack"),      ep.attack, isLocked);
        setParamPlain(apvts, egParamId(e, "slope_time"),  ep.slopeTime, isLocked);
        setParamPlain(apvts, egParamId(e, "slope_level"), ep.slopeLevel, isLocked);
        setParamPlain(apvts, egParamId(e, "decay"),       ep.decay, isLocked);
        setParamPlain(apvts, egParamId(e, "sustain"),     ep.sustain, isLocked);
        setParamPlain(apvts, egParamId(e, "release"),     ep.release, isLocked);
        setParamPlain(apvts, egParamId(e, "amount"),      ep.amount, isLocked);
        setParamPlain(apvts, egParamId(e, "curve"),       static_cast<float>(ep.curve), isLocked);
    }

    for (int l = 0; l < zeta::kNumLfos; ++l) {
        const auto& lp = p.lfos[static_cast<size_t>(l)];
        setParamPlain(apvts, lfoParamId(l, "wave1"),   static_cast<float>(lp.wave1), isLocked);
        setParamPlain(apvts, lfoParamId(l, "wave2"),   static_cast<float>(lp.wave2), isLocked);
        setParamPlain(apvts, lfoParamId(l, "morph"),   lp.morph, isLocked);
        setParamPlain(apvts, lfoParamId(l, "combine"), static_cast<float>(lp.combine), isLocked);
        setParamPlain(apvts, lfoParamId(l, "speed"),   lp.speed, isLocked);
        setParamPlain(apvts, lfoParamId(l, "sync"),    static_cast<float>(lp.sync), isLocked);
        setParamPlain(apvts, lfoParamId(l, "phase"),   lp.phase, isLocked);
        setParamPlain(apvts, lfoParamId(l, "delay"),   lp.delay, isLocked);
        setParamPlain(apvts, lfoParamId(l, "fade"),    lp.fadeIn, isLocked);
    }

    for (int r = 0; r < zeta::kNumModRows; ++r) {
        const auto& mr = p.modRows[static_cast<size_t>(r)];
        setParamPlain(apvts, modParamId(r, "src"),   static_cast<float>(mr.source), isLocked);
        setParamPlain(apvts, modParamId(r, "min"),   mr.minRange, isLocked);
        setParamPlain(apvts, modParamId(r, "amt"),   mr.amount, isLocked);
        setParamPlain(apvts, modParamId(r, "curve"), static_cast<float>(mr.curve), isLocked);
        setParamPlain(apvts, modParamId(r, "ctrl"),  static_cast<float>(mr.control), isLocked);
        setParamPlain(apvts, modParamId(r, "dst"),   static_cast<float>(mr.destination), isLocked);
    }

    setParamPlain(apvts, "dist_mode",  static_cast<float>(p.fx.distMode), isLocked);
    setParamPlain(apvts, "dist_drive", p.fx.distDrive, isLocked);
    setParamPlain(apvts, "dist_tone",  p.fx.distTone, isLocked);
    setParamPlain(apvts, "dist_level", p.fx.distLevel, isLocked);

    setParamPlain(apvts, "mod_mode",  static_cast<float>(p.fx.modMode), isLocked);
    setParamPlain(apvts, "mod_rate",  p.fx.modRate, isLocked);
    setParamPlain(apvts, "mod_depth", p.fx.modDepth, isLocked);
    setParamPlain(apvts, "mod_fbk",   p.fx.modFeedback, isLocked);
    setParamPlain(apvts, "mod_tone",  p.fx.modTone, isLocked);
    setParamPlain(apvts, "mod_mix",   p.fx.modMix, isLocked);

    setParamPlain(apvts, "comp_mode",   static_cast<float>(p.fx.compMode), isLocked);
    setParamPlain(apvts, "comp_thresh", p.fx.compThreshold, isLocked);
    setParamPlain(apvts, "comp_ratio",  p.fx.compRatio, isLocked);
    setParamPlain(apvts, "comp_gain",   p.fx.compGain, isLocked);

    setParamPlain(apvts, "dly_mode",   static_cast<float>(p.fx.delayMode), isLocked);
    setParamPlain(apvts, "dly_sync_l", static_cast<float>(p.fx.delaySyncL), isLocked);
    setParamPlain(apvts, "dly_sync_r", static_cast<float>(p.fx.delaySyncR), isLocked);
    setParamPlain(apvts, "dly_fbk",    p.fx.delayFeedback, isLocked);
    setParamPlain(apvts, "dly_locut",  p.fx.delayLowCut, isLocked);
    setParamPlain(apvts, "dly_hicut",  p.fx.delayHighCut, isLocked);
    setParamPlain(apvts, "dly_mix",    p.fx.delayMix, isLocked);

    setParamPlain(apvts, "rev_mode",  static_cast<float>(p.fx.revMode), isLocked);
    setParamPlain(apvts, "rev_size",  p.fx.revSize, isLocked);
    setParamPlain(apvts, "rev_damp",  p.fx.revDamp, isLocked);
    setParamPlain(apvts, "rev_locut", p.fx.revLowCut, isLocked);
    setParamPlain(apvts, "rev_hicut", p.fx.revHighCut, isLocked);
    setParamPlain(apvts, "rev_mix",   p.fx.revMix, isLocked);

    setParamPlain(apvts, "eq_mode", static_cast<float>(p.fx.eqMode), isLocked);
    for (int b = 0; b < zeta::kNumEqBands; ++b)
        setParamPlain(apvts, eqBandParamId(b), p.fx.eqBands[static_cast<size_t>(b)], isLocked);
    setParamPlain(apvts, "cab_sim", static_cast<float>(p.fx.cabSim), isLocked);
}

} // namespace zeta_plugin
