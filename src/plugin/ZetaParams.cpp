// SPDX-License-Identifier: MPL-2.0
#include "plugin/ZetaParams.h"
#include "dsp/ZetaFilter.h"
#include "dsp/ZetaMod.h"
#include "suite/MidiCcMapping.h"

#include <algorithm>
#include <cmath>

namespace zeta_plugin {

namespace {

inline float loadOr(const std::atomic<float>* ptr, float fallback, const MidiCcMapping* cc = nullptr) noexcept {
    if (ptr == nullptr)
        return fallback;
    return (cc != nullptr) ? cc->valueFor(ptr) : ptr->load(std::memory_order_relaxed);
}

inline int loadIntOr(const std::atomic<float>* ptr, int lo, int hi, int fallback, const MidiCcMapping* cc = nullptr) noexcept {
    if (ptr == nullptr)
        return fallback;
    const float raw = (cc != nullptr) ? cc->valueFor(ptr) : ptr->load(std::memory_order_relaxed);
    return std::clamp(static_cast<int>(std::lround(raw)), lo, hi);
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

    auto parseNum = [](const juce::String& s) -> float {
        return s.trim().retainCharacters("0123456789.-+").getFloatValue();
    };
    auto pctAttr = [parseNum](float lo = 0.0f, float hi = 1.0f) {
        return juce::AudioParameterFloatAttributes()
            .withStringFromValueFunction([](float v, int) {
                const float pct = v * 100.0f;
                return (std::abs(pct - std::round(pct)) < 0.05f
                            ? juce::String(juce::roundToInt(pct))
                            : juce::String(pct, 1))
                     + "%";
            })
            .withValueFromStringFunction([parseNum, lo, hi](const juce::String& s) {
                return std::clamp(parseNum(s) * 0.01f, lo, hi);
            });
    };
    auto bipPctAttr = [parseNum](float lo = -1.0f, float hi = 1.0f) {
        return juce::AudioParameterFloatAttributes()
            .withStringFromValueFunction([](float v, int) {
                const float pct = (std::abs(v) < 0.0005f) ? 0.0f : (v * 100.0f);
                const juce::String sign = (pct > 0.05f) ? "+" : "";
                return sign
                     + (std::abs(pct - std::round(pct)) < 0.05f
                            ? juce::String(juce::roundToInt(pct))
                            : juce::String(pct, 1))
                     + "%";
            })
            .withValueFromStringFunction([parseNum, lo, hi](const juce::String& s) {
                return std::clamp(parseNum(s) * 0.01f, lo, hi);
            });
    };
    auto centeredShaperAttr = [parseNum]() {
        return juce::AudioParameterFloatAttributes()
            .withStringFromValueFunction([](float v, int) {
                const float pct = (std::abs(v - 0.5f) < 0.0005f) ? 0.0f : ((v - 0.5f) * 200.0f);
                const juce::String sign = (pct > 0.05f) ? "+" : "";
                return sign
                     + (std::abs(pct - std::round(pct)) < 0.05f
                            ? juce::String(juce::roundToInt(pct))
                            : juce::String(pct, 1))
                     + "%";
            })
            .withValueFromStringFunction([parseNum](const juce::String& s) {
                return std::clamp(0.5f + parseNum(s) / 200.0f, 0.0f, 1.0f);
            });
    };
    auto panAttr = [parseNum]() {
        return juce::AudioParameterFloatAttributes()
            .withStringFromValueFunction([](float v, int) {
                const float p = v * 100.0f;
                if (std::abs(p) < 0.05f) return juce::String("C");
                const float mag = std::abs(p);
                const juce::String num = (std::abs(mag - std::round(mag)) < 0.05f)
                    ? juce::String(juce::roundToInt(mag))
                    : juce::String(mag, 1);
                return num + (p < 0.0f ? "L" : "R");
            })
            .withValueFromStringFunction([parseNum](const juce::String& s) {
                const auto up = s.trim().toUpperCase();
                if (up == "C" || up == "CENTER") return 0.0f;
                const float mag = parseNum(up);
                if (up.endsWithChar('L')) return std::clamp(-std::abs(mag) * 0.01f, -1.0f, 1.0f);
                if (up.endsWithChar('R')) return std::clamp( std::abs(mag) * 0.01f, -1.0f, 1.0f);
                return std::clamp(mag * 0.01f, -1.0f, 1.0f);
            });
    };
    auto timeAttr = [parseNum](float minSec, float maxSec, bool offAtZero = false) {
        return juce::AudioParameterFloatAttributes()
            .withStringFromValueFunction([minSec, maxSec, offAtZero](float v, int) {
                if (offAtZero && v <= 0.0005f)
                    return juce::String("Off");
                const float sec = zeta::ZetaEnvelope::normToSeconds(v, minSec, maxSec);
                if (sec < 0.001f)
                    return juce::String(sec * 1000.0f, 3) + " ms";
                if (sec < 0.1f)
                    return juce::String(sec * 1000.0f, 2) + " ms";
                if (sec < 1.0f)
                    return juce::String(sec * 1000.0f, 1) + " ms";
                return juce::String(sec, 2) + " s";
            })
            .withValueFromStringFunction([parseNum, minSec, maxSec, offAtZero](const juce::String& s) {
                const auto low = s.trim().toLowerCase();
                if (offAtZero && (low == "off" || low == "0 ms" || low == "0"))
                    return 0.0f;
                const float raw = parseNum(low);
                if (low.containsChar('%'))
                    return std::clamp(raw * 0.01f, 0.0f, 1.0f);
                const float sec = low.contains("ms") ? (raw * 0.001f)
                                : low.containsChar('s') ? raw
                                : ((raw > maxSec) ? (raw * 0.001f) : raw);
                if (sec <= minSec)
                    return 0.0f;
                if (minSec > 1e-4f && maxSec > minSec)
                    return std::clamp(std::log(sec / minSec) / std::log(maxSec / minSec), 0.0f, 1.0f);
                return std::clamp(std::sqrt((sec - minSec) / std::max(1e-5f, maxSec - minSec)), 0.0f, 1.0f);
            });
    };

    static constexpr const char* kLfoSyncNames[25] = {
        "Free", "4/1", "3/1", "2/1", "1/1D", "1/1", "1/2D", "1/2", "1/4D", "1/2T",
        "1/4", "1/8D", "1/4T", "1/8", "1/16D", "1/8T", "1/16", "1/32D", "1/16T", "1/32",
        "1/32T", "1/64", "1/8B", "1/16B", "1/32B"
    };

    // 1. Global & Voice
    auto grpGlobal = std::make_unique<juce::AudioProcessorParameterGroup>("grp_global", "Global & Voice", "|");
    grpGlobal->addChild(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{"poly_mode", 1}, "Poly Mode",
        juce::StringArray{"Poly", "Mono", "Legato"}, init.polyMode));
    grpGlobal->addChild(std::make_unique<juce::AudioParameterInt>(
        juce::ParameterID{"max_voices", 1}, "Max Voices", 1, zeta::kMaxPolyVoices, init.maxVoices,
        juce::AudioParameterIntAttributes()
            .withStringFromValueFunction([](int v, int) { return juce::String(v) + "v"; })
            .withValueFromStringFunction([](const juce::String& s) {
                return std::clamp(s.trim().retainCharacters("0123456789").getIntValue(), 1, zeta::kMaxPolyVoices);
            })));
    grpGlobal->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"glide_time", 1}, "Glide Time",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.001f), init.glideTime,
        timeAttr(0.003f, 2.5f, true)));
    grpGlobal->addChild(std::make_unique<juce::AudioParameterInt>(
        juce::ParameterID{"bend_up", 1}, "Pitch Bend Up", 0, 24, init.bendUp,
        juce::AudioParameterIntAttributes()
            .withStringFromValueFunction([](int v, int) { return "+" + juce::String(v) + " st"; })
            .withValueFromStringFunction([](const juce::String& s) {
                return std::clamp(std::abs(s.trim().retainCharacters("0123456789-+").getIntValue()), 0, 24);
            })));
    grpGlobal->addChild(std::make_unique<juce::AudioParameterInt>(
        juce::ParameterID{"bend_down", 1}, "Pitch Bend Down", 0, 24, init.bendDown,
        juce::AudioParameterIntAttributes()
            .withStringFromValueFunction([](int v, int) { return (v == 0 ? "0 st" : ("-" + juce::String(v) + " st")); })
            .withValueFromStringFunction([](const juce::String& s) {
                return std::clamp(std::abs(s.trim().retainCharacters("0123456789-+").getIntValue()), 0, 24);
            })));
    grpGlobal->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"xy_x", 1}, "X-Y Pad X",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.001f), init.xyX, pctAttr()));
    grpGlobal->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"xy_y", 1}, "X-Y Pad Y",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.001f), init.xyY, pctAttr()));
    grpGlobal->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"main_level", 1}, "Voice Main Level",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.001f), init.mainLevel, pctAttr()));
    grpGlobal->addChild(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{"flt_routing", 1}, "Filter Routing",
        juce::StringArray{"Parallel", "Serial"}, init.filterRouting));
    layout.add(std::move(grpGlobal));

    // 2. Arpeggiator
    auto grpArp = std::make_unique<juce::AudioProcessorParameterGroup>("grp_arp", "Arpeggiator", "|");
    grpArp->addChild(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID{"arp_on", 1}, "Arp Enable", init.arp.enabled));
    grpArp->addChild(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{"arp_mode", 1}, "Arp Mode",
        juce::StringArray{"Up", "Down", "Up/Down", "Random", "Chord"}, init.arp.mode));
    grpArp->addChild(std::make_unique<juce::AudioParameterInt>(
        juce::ParameterID{"arp_octaves", 1}, "Arp Octaves", 1, 4, init.arp.octaves,
        juce::AudioParameterIntAttributes()
            .withStringFromValueFunction([](int v, int) { return juce::String(v) + " Oct"; })
            .withValueFromStringFunction([](const juce::String& s) {
                return std::clamp(s.trim().retainCharacters("0123456789").getIntValue(), 1, 4);
            })));
    grpArp->addChild(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{"arp_sync", 1}, "Arp Sync",
        juce::StringArray{"1/4", "1/8", "1/8D", "1/8T", "1/16", "1/16D", "1/16T", "1/32"}, init.arp.sync));
    grpArp->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"arp_gate", 1}, "Arp Gate",
        juce::NormalisableRange<float>(0.05f, 1.0f, 0.005f), init.arp.gate, pctAttr(0.05f, 1.0f)));
    grpArp->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"arp_swing", 1}, "Arp Swing",
        juce::NormalisableRange<float>(0.0f, 0.60f, 0.005f), init.arp.swing, pctAttr(0.0f, 0.60f)));
    layout.add(std::move(grpArp));

    // 3. Built-in Analog Unison group (default Analog 60%)
    layout.add(suite::createAnalogUnisonParamGroup());

    // 4. 8 Performance Macros
    static constexpr const char* kMacroTitles[8] = {
        "Macro 1 Cutoff", "Macro 2 Resonance", "Macro 3 Separation", "Macro 4 Waveshaper",
        "Macro 5 Multi Detune", "Macro 6 Chorus/Mod", "Macro 7 Delay", "Macro 8 Reverb"
    };
    auto grpMacros = std::make_unique<juce::AudioProcessorParameterGroup>("grp_macros", "Performance Macros", "|");
    for (int m = 0; m < suite::ExtendedSettings::kNumMacros; ++m) {
        grpMacros->addChild(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{macroParamId(m), 1}, kMacroTitles[m],
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.001f), 0.0f, pctAttr()));
    }
    layout.add(std::move(grpMacros));

    // 5. 6 Oscillators x (10 core params + 14 Waveshapers)
    const auto waveChoices  = makeChoiceArray(zeta::kTotalWaveforms, &zeta::waveformName);
    const auto modeChoices  = makeChoiceArray(8, &zeta::oscModeName);
    const auto groupChoices = makeChoiceArray(5, &zeta::oscGroupName);

    for (int o = 0; o < zeta::kNumOscs; ++o) {
        const auto& op = init.oscs[static_cast<size_t>(o)];
        const juce::String pfx = "Osc " + juce::String(o + 1) + " ";
        auto grpOsc = std::make_unique<juce::AudioProcessorParameterGroup>(
            "grp_osc_" + juce::String(o + 1), "Oscillator " + juce::String(o + 1), "|");

        grpOsc->addChild(std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID{oscParamId(o, "wave"), 1}, pfx + "Waveform", waveChoices, op.wave));
        grpOsc->addChild(std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID{oscParamId(o, "mode"), 1}, pfx + "Mode", modeChoices, op.mode));
        grpOsc->addChild(std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID{oscParamId(o, "group"), 1}, pfx + "Group", groupChoices, op.group));
        grpOsc->addChild(std::make_unique<juce::AudioParameterInt>(
            juce::ParameterID{oscParamId(o, "oct"), 1}, pfx + "Octave", -5, 5, op.octave,
            juce::AudioParameterIntAttributes()
                .withStringFromValueFunction([](int v, int) { return (v > 0 ? "+" : "") + juce::String(v) + " Oct"; })
                .withValueFromStringFunction([](const juce::String& s) {
                    return std::clamp(s.trim().retainCharacters("0123456789-+").getIntValue(), -5, 5);
                })));
        grpOsc->addChild(std::make_unique<juce::AudioParameterInt>(
            juce::ParameterID{oscParamId(o, "semi"), 1}, pfx + "Transpose", -12, 12, op.transpose,
            juce::AudioParameterIntAttributes()
                .withStringFromValueFunction([](int v, int) { return (v > 0 ? "+" : "") + juce::String(v) + " st"; })
                .withValueFromStringFunction([](const juce::String& s) {
                    return std::clamp(s.trim().retainCharacters("0123456789-+").getIntValue(), -12, 12);
                })));
        grpOsc->addChild(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{oscParamId(o, "fine"), 1}, pfx + "Fine Tune",
            juce::NormalisableRange<float>(-1.0f, 1.0f, 0.005f), op.fine,
            juce::AudioParameterFloatAttributes()
                .withStringFromValueFunction([](float v, int) {
                    const float ct = (std::abs(v) < 0.001f) ? 0.0f : (v * 100.0f);
                    const juce::String sign = (ct > 0.05f) ? "+" : "";
                    return sign
                         + (std::abs(ct - std::round(ct)) < 0.05f
                                ? juce::String(juce::roundToInt(ct))
                                : juce::String(ct, 1))
                         + " ct";
                })
                .withValueFromStringFunction([parseNum](const juce::String& s) {
                    return std::clamp(parseNum(s) * 0.01f, -1.0f, 1.0f);
                })));
        grpOsc->addChild(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{oscParamId(o, "phase"), 1}, pfx + "Phase / Multi Detune",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), op.phase,
            juce::AudioParameterFloatAttributes()
                .withStringFromValueFunction([](float v, int) {
                    const float deg = v * 360.0f;
                    return (std::abs(deg - std::round(deg)) < 0.05f
                                ? juce::String(juce::roundToInt(deg))
                                : juce::String(deg, 1))
                         + " deg";
                })
                .withValueFromStringFunction([parseNum](const juce::String& s) {
                    const float raw = parseNum(s);
                    if (s.containsChar('%')) return std::clamp(raw * 0.01f, 0.0f, 1.0f);
                    return std::clamp(raw / 360.0f, 0.0f, 1.0f);
                })));
        grpOsc->addChild(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{oscParamId(o, "bus"), 1}, pfx + "Filter Bus 1/2",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), op.bus,
            juce::AudioParameterFloatAttributes()
                .withStringFromValueFunction([](float v, int) {
                    const float p = v * 100.0f;
                    if (p <= 0.05f) return juce::String("F1");
                    if (p >= 99.95f) return juce::String("F2");
                    if (std::abs(p - 50.0f) < 0.05f) return juce::String("50/50");
                    const float amt = (p < 50.0f) ? (100.0f - p) : p;
                    const juce::String num = (std::abs(amt - std::round(amt)) < 0.05f)
                        ? juce::String(juce::roundToInt(amt))
                        : juce::String(amt, 1);
                    return (p < 50.0f ? "F1 " : "F2 ") + num;
                })
                .withValueFromStringFunction([parseNum](const juce::String& s) {
                    const auto up = s.trim().toUpperCase();
                    if (up == "F1") return 0.0f;
                    if (up == "F2") return 1.0f;
                    if (up == "50/50") return 0.5f;
                    if (up.startsWith("F1")) return std::clamp(1.0f - parseNum(up.substring(2)) * 0.01f, 0.0f, 1.0f);
                    if (up.startsWith("F2")) return std::clamp(parseNum(up.substring(2)) * 0.01f, 0.0f, 1.0f);
                    return std::clamp(parseNum(up) * 0.01f, 0.0f, 1.0f);
                })));
        grpOsc->addChild(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{oscParamId(o, "pan"), 1}, pfx + "Pan",
            juce::NormalisableRange<float>(-1.0f, 1.0f, 0.005f), op.pan, panAttr()));
        grpOsc->addChild(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{oscParamId(o, "level"), 1}, pfx + "Level",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), op.level, pctAttr()));

        for (int s = 0; s < zeta::kNumShapers; ++s) {
            const bool centered = (s == 10 || s == 11);
            grpOsc->addChild(std::make_unique<juce::AudioParameterFloat>(
                juce::ParameterID{oscShaperParamId(o, s), 1},
                pfx + zeta::shaperName(s),
                juce::NormalisableRange<float>(0.0f, 1.0f, 0.002f),
                op.shapers[static_cast<size_t>(s)],
                centered ? centeredShaperAttr() : pctAttr()));
        }
        layout.add(std::move(grpOsc));
    }

    // 6. Dual 36 dB Multimode Separation Filters
    auto grpFlt = std::make_unique<juce::AudioProcessorParameterGroup>("grp_filters", "Dual Separation Filters", "|");
    const auto fltChoices = makeChoiceArray(11, &zeta::filterTypeName);
    for (int f = 0; f < zeta::kNumFilters; ++f) {
        const auto& fp = init.filters[static_cast<size_t>(f)];
        const juce::String pfx = "Filter " + juce::String(f + 1) + " ";

        grpFlt->addChild(std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID{fltParamId(f, "type"), 1}, pfx + "Type", fltChoices, fp.type));
        grpFlt->addChild(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{fltParamId(f, "cutoff"), 1}, pfx + "Cutoff",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.001f), fp.cutoff,
            juce::AudioParameterFloatAttributes()
                .withStringFromValueFunction([](float v, int) {
                    const float hz = zeta::ZetaStereoFilter::cutoffNormToHz(v, 48000.0f);
                    if (hz >= 1000.0f)
                        return juce::String(hz * 0.001f, 2) + " kHz";
                    return (std::abs(hz - std::round(hz)) < 0.05f
                                ? juce::String(juce::roundToInt(hz))
                                : juce::String(hz, 1))
                         + " Hz";
                })
                .withValueFromStringFunction([parseNum](const juce::String& s) {
                    const auto low = s.trim().toLowerCase();
                    if (low.containsChar('%'))
                        return std::clamp(parseNum(low) * 0.01f, 0.0f, 1.0f);
                    float val = parseNum(low);
                    if (low.contains("khz") || (low.endsWithChar('k') && val <= 25.0f))
                        val *= 1000.0f;
                    const float hz = std::clamp(val, 20.0f, 20000.0f);
                    return std::clamp(std::log(hz / 20.0f) / std::log(1000.0f), 0.0f, 1.0f);
                })));
        grpFlt->addChild(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{fltParamId(f, "reso"), 1}, pfx + "Resonance",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.002f), fp.reso, pctAttr()));
        grpFlt->addChild(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{fltParamId(f, "sep"), 1}, pfx + "Separation",
            juce::NormalisableRange<float>(-1.0f, 1.0f, 0.005f), fp.separation,
            juce::AudioParameterFloatAttributes()
                .withStringFromValueFunction([](float v, int) {
                    const float oct = (std::abs(v) < 0.001f) ? 0.0f : (v * 2.0f);
                    return (oct > 0.001f ? "+" : "") + juce::String(oct, 2) + " Oct";
                })
                .withValueFromStringFunction([parseNum](const juce::String& s) {
                    const float raw = parseNum(s);
                    if (s.containsChar('%')) return std::clamp(raw * 0.01f, -1.0f, 1.0f);
                    return std::clamp(raw * 0.5f, -1.0f, 1.0f);
                })));
        grpFlt->addChild(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{fltParamId(f, "pan"), 1}, pfx + "Pan",
            juce::NormalisableRange<float>(-1.0f, 1.0f, 0.005f), fp.pan, panAttr()));
        grpFlt->addChild(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{fltParamId(f, "level"), 1}, pfx + "Level",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), fp.level, pctAttr()));
        grpFlt->addChild(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{fltParamId(f, "limiter"), 1}, pfx + "Limiter",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), fp.limiter, pctAttr()));
    }
    layout.add(std::move(grpFlt));

    // 7. 8x 6-Stage Sloped Envelopes
    auto grpEgs = std::make_unique<juce::AudioProcessorParameterGroup>("grp_egs", "6-Stage Envelopes", "|");
    static constexpr const char* kEgTitles[8] = {
        "EG 1", "EG 2", "EG 3", "EG 4", "EG 5", "EG 6", "Amp EG", "Pitch EG"
    };
    for (int e = 0; e < zeta::kNumEgs; ++e) {
        const auto& ep = init.egs[static_cast<size_t>(e)];
        const juce::String pfx = juce::String(kEgTitles[e]) + " ";

        grpEgs->addChild(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{egParamId(e, "delay"), 1}, pfx + "Delay",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.002f), ep.delay, timeAttr(0.0f, 4.0f, true)));
        grpEgs->addChild(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{egParamId(e, "attack"), 1}, pfx + "Attack",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.002f), ep.attack, timeAttr(0.0008f, 8.0f, false)));
        grpEgs->addChild(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{egParamId(e, "slope_time"), 1}, pfx + "Slope Time",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.002f), ep.slopeTime, timeAttr(0.001f, 6.0f, true)));
        grpEgs->addChild(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{egParamId(e, "slope_level"), 1}, pfx + "Slope Level",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.002f), ep.slopeLevel, pctAttr()));
        grpEgs->addChild(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{egParamId(e, "decay"), 1}, pfx + "Decay",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.002f), ep.decay, timeAttr(0.002f, 10.0f, false)));
        grpEgs->addChild(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{egParamId(e, "sustain"), 1}, pfx + "Sustain",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.002f), ep.sustain, pctAttr()));
        grpEgs->addChild(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{egParamId(e, "release"), 1}, pfx + "Release",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.002f), ep.release, timeAttr(0.003f, 12.0f, false)));

        const float minAmt = (e == zeta::kEgAmpIdx) ? 0.0f : -1.0f;
        grpEgs->addChild(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{egParamId(e, "amount"), 1}, pfx + "Amount",
            juce::NormalisableRange<float>(minAmt, 1.0f, 0.005f), ep.amount,
            (e == zeta::kEgAmpIdx) ? pctAttr() : bipPctAttr()));
        grpEgs->addChild(std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID{egParamId(e, "curve"), 1}, pfx + "Curve",
            juce::StringArray{"Linear", "Exponential", "Convex"}, ep.curve));
    }
    layout.add(std::move(grpEgs));

    // 8. 8 Dual-Waveform Morphing LFOs
    auto grpLfos = std::make_unique<juce::AudioProcessorParameterGroup>("grp_lfos", "Morphing LFOs", "|");
    const auto lfoWaves = makeChoiceArray(zeta::kNumFactoryWaves, &zeta::waveformName);
    const juce::StringArray lfoCombines{
        "Time Morph", "Add", "Subtract", "Multiply", "Minimum", "Maximum", "Half 1", "Half 2", "One-Shot"
    };
    for (int l = 0; l < zeta::kNumLfos; ++l) {
        const auto& lp = init.lfos[static_cast<size_t>(l)];
        const juce::String pfx = (l < 6)
            ? ("LFO " + juce::String(l + 1) + " ")
            : ("Global LFO " + juce::String(l - 5) + " ");

        grpLfos->addChild(std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID{lfoParamId(l, "wave1"), 1}, pfx + "Wave 1", lfoWaves, lp.wave1));
        grpLfos->addChild(std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID{lfoParamId(l, "wave2"), 1}, pfx + "Wave 2", lfoWaves, lp.wave2));
        grpLfos->addChild(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{lfoParamId(l, "morph"), 1}, pfx + "Morph",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), lp.morph, pctAttr()));
        grpLfos->addChild(std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID{lfoParamId(l, "combine"), 1}, pfx + "Combine", lfoCombines, lp.combine));
        grpLfos->addChild(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{lfoParamId(l, "speed"), 1}, pfx + "Rate",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.002f), lp.speed,
            juce::AudioParameterFloatAttributes()
                .withStringFromValueFunction([](float v, int) {
                    const float hz = zeta::ZetaLfo::speedNormToHz(v);
                    return juce::String(hz, hz < 1.0f ? 3 : (hz < 10.0f ? 2 : 1)) + " Hz";
                })
                .withValueFromStringFunction([parseNum](const juce::String& s) {
                    if (s.containsChar('%'))
                        return std::clamp(parseNum(s) * 0.01f, 0.0f, 1.0f);
                    const float hz = std::clamp(parseNum(s), 0.05f, 32.0f);
                    return std::clamp(std::log(hz / 0.05f) / std::log(640.0f), 0.0f, 1.0f);
                })));
        grpLfos->addChild(std::make_unique<juce::AudioParameterInt>(
            juce::ParameterID{lfoParamId(l, "sync"), 1}, pfx + "Tempo Sync", 0, 24, lp.sync,
            juce::AudioParameterIntAttributes()
                .withStringFromValueFunction([](int v, int) {
                    return juce::String(kLfoSyncNames[std::clamp(v, 0, 24)]);
                })
                .withValueFromStringFunction([](const juce::String& s) {
                    const auto t = s.trim().toLowerCase();
                    for (int i = 0; i <= 24; ++i) {
                        if (juce::String(kLfoSyncNames[i]).toLowerCase() == t)
                            return i;
                    }
                    return std::clamp(t.retainCharacters("0123456789").getIntValue(), 0, 24);
                })));
        grpLfos->addChild(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{lfoParamId(l, "phase"), 1}, pfx + "Phase",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), lp.phase,
            juce::AudioParameterFloatAttributes()
                .withStringFromValueFunction([](float v, int) {
                    if (std::abs(v - 0.5f) < 0.002f)
                        return juce::String("Free");
                    const float deg = v * 360.0f;
                    return (std::abs(deg - std::round(deg)) < 0.05f
                                ? juce::String(juce::roundToInt(deg))
                                : juce::String(deg, 1))
                         + " deg";
                })
                .withValueFromStringFunction([parseNum](const juce::String& s) {
                    const auto low = s.trim().toLowerCase();
                    if (low == "free") return 0.5f;
                    const float raw = parseNum(low);
                    if (low.containsChar('%')) return std::clamp(raw * 0.01f, 0.0f, 1.0f);
                    return std::clamp(raw / 360.0f, 0.0f, 1.0f);
                })));
        grpLfos->addChild(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{lfoParamId(l, "delay"), 1}, pfx + "Delay",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), lp.delay, timeAttr(0.0f, 4.0f, true)));
        grpLfos->addChild(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{lfoParamId(l, "fade"), 1}, pfx + "Fade-In",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), lp.fadeIn, timeAttr(0.0f, 4.0f, true)));
    }
    layout.add(std::move(grpLfos));

    // 9. 16-Row Curved Modulation Matrix
    auto grpMod = std::make_unique<juce::AudioProcessorParameterGroup>("grp_matrix", "Modulation Matrix", "|");
    const auto modSrcs   = makeChoiceArray(35, &zeta::modSourceName);
    const auto modCurves = makeChoiceArray(16, &zeta::modCurveName);
    const auto modCtrls  = makeChoiceArray(21, &zeta::modControlName);
    const auto modDsts   = makeChoiceArray(87, &zeta::modDestName);

    for (int r = 0; r < zeta::kNumModRows; ++r) {
        const auto& mr = init.modRows[static_cast<size_t>(r)];
        const juce::String pfx = "Matrix " + juce::String(r + 1) + " ";

        grpMod->addChild(std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID{modParamId(r, "src"), 1}, pfx + "Source", modSrcs, mr.source));
        grpMod->addChild(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{modParamId(r, "min"), 1}, pfx + "Min Range",
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), mr.minRange, pctAttr()));
        grpMod->addChild(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{modParamId(r, "amt"), 1}, pfx + "Amount",
            juce::NormalisableRange<float>(-1.0f, 1.0f, 0.005f), mr.amount, bipPctAttr()));
        grpMod->addChild(std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID{modParamId(r, "curve"), 1}, pfx + "Curve", modCurves, mr.curve));
        grpMod->addChild(std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID{modParamId(r, "ctrl"), 1}, pfx + "Control", modCtrls, mr.control));
        grpMod->addChild(std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID{modParamId(r, "dst"), 1}, pfx + "Destination", modDsts, mr.destination));
    }
    layout.add(std::move(grpMod));

    // 10. 6-Stage Mastering FX + 7-Band Graphic EQ + 30-Curve Cabinet Simulator
    auto grpFx = std::make_unique<juce::AudioProcessorParameterGroup>("grp_fx", "Mastering Effects & EQ", "|");
    grpFx->addChild(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{"dist_mode", 1}, "Distortion Mode",
        juce::StringArray{"Off", "Soft Drive", "Tube Sat", "Hard Clip", "Heavy Metal", "Decimator", "Wavefold"},
        init.fx.distMode));
    grpFx->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"dist_drive", 1}, "Distortion Drive",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), init.fx.distDrive, pctAttr()));
    grpFx->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"dist_tone", 1}, "Distortion Tone",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), init.fx.distTone, pctAttr()));
    grpFx->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"dist_level", 1}, "Distortion Level",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), init.fx.distLevel, pctAttr()));

    grpFx->addChild(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{"mod_mode", 1}, "Modulator Mode",
        juce::StringArray{"Off", "Mono Chorus", "Stereo Chorus", "6-Voice Chorus", "Stereo Flanger", "Quad Phaser"},
        init.fx.modMode));
    grpFx->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"mod_rate", 1}, "Modulator Rate",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), init.fx.modRate,
        juce::AudioParameterFloatAttributes()
            .withStringFromValueFunction([](float v, int) {
                const float hz = 0.08f + 5.8f * v * v;
                if (v > 0.001f && hz < 0.10f)
                    return juce::String(hz, 4) + " Hz";
                return juce::String(hz, hz < 1.0f ? 3 : 2) + " Hz";
            })
            .withValueFromStringFunction([parseNum](const juce::String& s) {
                if (s.containsChar('%')) return std::clamp(parseNum(s) * 0.01f, 0.0f, 1.0f);
                const float hz = std::clamp(parseNum(s), 0.08f, 5.88f);
                return std::clamp(std::sqrt((hz - 0.08f) / 5.8f), 0.0f, 1.0f);
            })));
    grpFx->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"mod_depth", 1}, "Modulator Depth",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), init.fx.modDepth, pctAttr()));
    grpFx->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"mod_fbk", 1}, "Modulator Feedback",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), init.fx.modFeedback, pctAttr()));
    grpFx->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"mod_tone", 1}, "Modulator Tone",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), init.fx.modTone, pctAttr()));
    grpFx->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"mod_mix", 1}, "Modulator Mix",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), init.fx.modMix, pctAttr()));

    grpFx->addChild(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{"comp_mode", 1}, "Compressor Mode",
        juce::StringArray{"Off", "Fast", "Medium", "Slow"}, init.fx.compMode));
    grpFx->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"comp_thresh", 1}, "Compressor Threshold",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), init.fx.compThreshold,
        juce::AudioParameterFloatAttributes()
            .withStringFromValueFunction([](float v, int) {
                const float db = -34.0f + 32.0f * v;
                return juce::String(db, 1) + " dB";
            })
            .withValueFromStringFunction([parseNum](const juce::String& s) {
                if (s.containsChar('%')) return std::clamp(parseNum(s) * 0.01f, 0.0f, 1.0f);
                return std::clamp((parseNum(s) + 34.0f) / 32.0f, 0.0f, 1.0f);
            })));
    grpFx->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"comp_ratio", 1}, "Compressor Ratio",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), init.fx.compRatio,
        juce::AudioParameterFloatAttributes()
            .withStringFromValueFunction([](float v, int) {
                const float r = 1.5f + 10.5f * v;
                return (std::abs(r * 10.0f - std::round(r * 10.0f)) < 0.05f
                            ? juce::String(r, 1)
                            : juce::String(r, 2))
                     + ":1";
            })
            .withValueFromStringFunction([parseNum](const juce::String& s) {
                if (s.containsChar('%')) return std::clamp(parseNum(s) * 0.01f, 0.0f, 1.0f);
                const auto colon = s.indexOfChar(':');
                const float r = parseNum(colon > 0 ? s.substring(0, colon) : s);
                return std::clamp((r - 1.5f) / 10.5f, 0.0f, 1.0f);
            })));
    grpFx->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"comp_gain", 1}, "Compressor Gain",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), init.fx.compGain,
        juce::AudioParameterFloatAttributes()
            .withStringFromValueFunction([](float v, int) {
                const float db = v * 14.0f;
                return (db > 0.05f ? "+" : "") + juce::String(db < 0.05f ? 0.0f : db, 1) + " dB";
            })
            .withValueFromStringFunction([parseNum](const juce::String& s) {
                if (s.containsChar('%')) return std::clamp(parseNum(s) * 0.01f, 0.0f, 1.0f);
                return std::clamp(parseNum(s) / 14.0f, 0.0f, 1.0f);
            })));

    grpFx->addChild(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{"dly_mode", 1}, "Delay Mode",
        juce::StringArray{"Off", "Mono", "Stereo", "Ping-Pong", "Cross"}, init.fx.delayMode));
    const juce::StringArray dlyDivs{
        "1/32", "1/16T", "1/16", "1/8T", "1/16D", "1/8", "1/4T", "1/8D",
        "1/4", "1/2T", "1/4D", "1/2", "1/2D", "1/1", "1/8B", "1/8DB"
    };
    grpFx->addChild(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{"dly_sync_l", 1}, "Delay Left Sync", dlyDivs, init.fx.delaySyncL));
    grpFx->addChild(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{"dly_sync_r", 1}, "Delay Right Sync", dlyDivs, init.fx.delaySyncR));
    grpFx->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"dly_fbk", 1}, "Delay Feedback",
        juce::NormalisableRange<float>(0.0f, 0.92f, 0.005f), init.fx.delayFeedback, pctAttr(0.0f, 0.92f)));
    grpFx->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"dly_locut", 1}, "Delay Low Cut",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), init.fx.delayLowCut, pctAttr()));
    grpFx->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"dly_hicut", 1}, "Delay High Cut",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), init.fx.delayHighCut, pctAttr()));
    grpFx->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"dly_mix", 1}, "Delay Mix",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), init.fx.delayMix, pctAttr()));

    grpFx->addChild(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{"rev_mode", 1}, "Reverb Mode",
        juce::StringArray{"Off", "Small Room", "Mid Hall", "Big Hall", "Lush Plate"}, init.fx.revMode));
    grpFx->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"rev_size", 1}, "Reverb Size",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), init.fx.revSize, pctAttr()));
    grpFx->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"rev_damp", 1}, "Reverb Damping",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), init.fx.revDamp, pctAttr()));
    grpFx->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"rev_locut", 1}, "Reverb Low Cut",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), init.fx.revLowCut, pctAttr()));
    grpFx->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"rev_hicut", 1}, "Reverb High Cut",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), init.fx.revHighCut, pctAttr()));
    grpFx->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"rev_mix", 1}, "Reverb Mix",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f), init.fx.revMix, pctAttr()));

    const auto eqModes = makeChoiceArray(13, &zeta::eqModeName);
    const auto cabSims = makeChoiceArray(zeta::kNumCabCurves, &zeta::cabSimName);
    grpFx->addChild(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{"eq_mode", 1}, "EQ Mode", eqModes, init.fx.eqMode));
    static constexpr const char* kEqFreqLabels[7] = {
        "EQ 63 Hz", "EQ 160 Hz", "EQ 400 Hz", "EQ 1 kHz", "EQ 2.5 kHz", "EQ 6.3 kHz", "EQ 16 kHz"
    };
    for (int b = 0; b < zeta::kNumEqBands; ++b) {
        grpFx->addChild(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{eqBandParamId(b), 1}, kEqFreqLabels[b],
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f),
            init.fx.eqBands[static_cast<size_t>(b)],
            juce::AudioParameterFloatAttributes()
                .withStringFromValueFunction([](float v, int) {
                    const float db = (std::abs(v - 0.5f) < 0.003f) ? 0.0f : ((v - 0.5f) * 24.0f);
                    return (db > 0.05f ? "+" : "") + juce::String(db, 1) + " dB";
                })
                .withValueFromStringFunction([parseNum](const juce::String& s) {
                    const float raw = parseNum(s);
                    if (s.containsChar('%')) return std::clamp(raw * 0.01f, 0.0f, 1.0f);
                    return std::clamp(0.5f + raw / 24.0f, 0.0f, 1.0f);
                })));
    }
    grpFx->addChild(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID{"cab_sim", 1}, "Cabinet Simulator", cabSims, init.fx.cabSim));
    layout.add(std::move(grpFx));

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

void RawParamTable::applyToPatch(zeta::ZetaPatch& p, const MidiCcMapping* cc) const noexcept {
    auto rd  = [cc](const std::atomic<float>* ptr, float fb) noexcept { return loadOr(ptr, fb, cc); };
    auto rdi = [cc](const std::atomic<float>* ptr, int lo, int hi, int fb) noexcept { return loadIntOr(ptr, lo, hi, fb, cc); };

    p.polyMode      = rdi(polyMode, 0, 2, p.polyMode);
    p.maxVoices     = rdi(maxVoices, 1, zeta::kMaxPolyVoices, p.maxVoices);
    p.glideTime     = rd(glideTime, p.glideTime);
    p.bendUp        = rdi(bendUp, 0, 24, p.bendUp);
    p.bendDown      = rdi(bendDown, 0, 24, p.bendDown);
    p.xyX           = rd(xyX, p.xyX);
    p.xyY           = rd(xyY, p.xyY);
    p.mainLevel     = rd(mainLevel, p.mainLevel);
    p.filterRouting = rdi(fltRouting, 0, 1, p.filterRouting);

    p.arp.enabled = rd(arpOn, p.arp.enabled ? 1.0f : 0.0f) >= 0.5f;
    p.arp.mode    = rdi(arpMode, 0, 4, p.arp.mode);
    p.arp.octaves = rdi(arpOctaves, 1, 4, p.arp.octaves);
    p.arp.sync    = rdi(arpSync, 0, 7, p.arp.sync);
    p.arp.gate    = rd(arpGate, p.arp.gate);
    p.arp.swing   = rd(arpSwing, p.arp.swing);

    for (int o = 0; o < zeta::kNumOscs; ++o) {
        const auto& r = oscs[static_cast<size_t>(o)];
        auto& dst = p.oscs[static_cast<size_t>(o)];
        dst.wave      = rdi(r.wave, 0, zeta::kTotalWaveforms - 1, dst.wave);
        dst.mode      = rdi(r.mode, 0, 7, dst.mode);
        dst.group     = rdi(r.group, 0, 4, dst.group);
        dst.octave    = rdi(r.oct, -5, 5, dst.octave);
        dst.transpose = rdi(r.semi, -12, 12, dst.transpose);
        dst.fine      = rd(r.fine, dst.fine);
        dst.phase     = rd(r.phase, dst.phase);
        dst.bus       = rd(r.bus, dst.bus);
        dst.pan       = rd(r.pan, dst.pan);
        dst.level     = rd(r.level, dst.level);
        for (int s = 0; s < zeta::kNumShapers; ++s)
            dst.shapers[static_cast<size_t>(s)] = rd(r.shapers[static_cast<size_t>(s)], dst.shapers[static_cast<size_t>(s)]);
    }

    for (int f = 0; f < zeta::kNumFilters; ++f) {
        const auto& r = filters[static_cast<size_t>(f)];
        auto& dst = p.filters[static_cast<size_t>(f)];
        dst.type       = rdi(r.type, 0, 10, dst.type);
        dst.cutoff     = rd(r.cutoff, dst.cutoff);
        dst.reso       = rd(r.reso, dst.reso);
        dst.separation = rd(r.sep, dst.separation);
        dst.pan        = rd(r.pan, dst.pan);
        dst.level      = rd(r.level, dst.level);
        dst.limiter    = rd(r.limiter, dst.limiter);
    }

    for (int e = 0; e < zeta::kNumEgs; ++e) {
        const auto& r = egs[static_cast<size_t>(e)];
        auto& dst = p.egs[static_cast<size_t>(e)];
        dst.delay      = rd(r.delay, dst.delay);
        dst.attack     = rd(r.attack, dst.attack);
        dst.slopeTime  = rd(r.slopeTime, dst.slopeTime);
        dst.slopeLevel = rd(r.slopeLevel, dst.slopeLevel);
        dst.decay      = rd(r.decay, dst.decay);
        dst.sustain    = rd(r.sustain, dst.sustain);
        dst.release    = rd(r.release, dst.release);
        dst.amount     = rd(r.amount, dst.amount);
        dst.curve      = rdi(r.curve, 0, 2, dst.curve);
    }

    for (int l = 0; l < zeta::kNumLfos; ++l) {
        const auto& r = lfos[static_cast<size_t>(l)];
        auto& dst = p.lfos[static_cast<size_t>(l)];
        dst.wave1   = rdi(r.wave1, 0, zeta::kNumFactoryWaves - 1, dst.wave1);
        dst.wave2   = rdi(r.wave2, 0, zeta::kNumFactoryWaves - 1, dst.wave2);
        dst.morph   = rd(r.morph, dst.morph);
        dst.combine = rdi(r.combine, 0, 8, dst.combine);
        dst.speed   = rd(r.speed, dst.speed);
        dst.sync    = rdi(r.sync, 0, 24, dst.sync);
        dst.phase   = rd(r.phase, dst.phase);
        dst.delay   = rd(r.delay, dst.delay);
        dst.fadeIn  = rd(r.fade, dst.fadeIn);
    }

    for (int row = 0; row < zeta::kNumModRows; ++row) {
        const auto& r = modRows[static_cast<size_t>(row)];
        auto& dst = p.modRows[static_cast<size_t>(row)];
        dst.source      = rdi(r.src, 0, 34, dst.source);
        dst.minRange    = rd(r.minRange, dst.minRange);
        dst.amount      = rd(r.amount, dst.amount);
        dst.curve       = rdi(r.curve, 0, 15, dst.curve);
        dst.control     = rdi(r.ctrl, 0, 20, dst.control);
        dst.destination = rdi(r.dst, 0, 86, dst.destination);
        dst.enabled     = (dst.source != 0 && dst.destination != 0);
    }

    p.fx.distMode  = rdi(distMode, 0, 6, p.fx.distMode);
    p.fx.distDrive = rd(distDrive, p.fx.distDrive);
    p.fx.distTone  = rd(distTone, p.fx.distTone);
    p.fx.distLevel = rd(distLevel, p.fx.distLevel);

    p.fx.modMode     = rdi(modMode, 0, 5, p.fx.modMode);
    p.fx.modRate     = rd(modRate, p.fx.modRate);
    p.fx.modDepth    = rd(modDepth, p.fx.modDepth);
    p.fx.modFeedback = rd(modFbk, p.fx.modFeedback);
    p.fx.modTone     = rd(modTone, p.fx.modTone);
    p.fx.modMix      = rd(modMix, p.fx.modMix);

    p.fx.compMode      = rdi(compMode, 0, 3, p.fx.compMode);
    p.fx.compThreshold = rd(compThresh, p.fx.compThreshold);
    p.fx.compRatio     = rd(compRatio, p.fx.compRatio);
    p.fx.compGain      = rd(compGain, p.fx.compGain);

    p.fx.delayMode     = rdi(dlyMode, 0, 4, p.fx.delayMode);
    p.fx.delaySyncL    = rdi(dlySyncL, 0, 15, p.fx.delaySyncL);
    p.fx.delaySyncR    = rdi(dlySyncR, 0, 15, p.fx.delaySyncR);
    p.fx.delayFeedback = rd(dlyFbk, p.fx.delayFeedback);
    p.fx.delayLowCut   = rd(dlyLoCut, p.fx.delayLowCut);
    p.fx.delayHighCut  = rd(dlyHiCut, p.fx.delayHighCut);
    p.fx.delayMix      = rd(dlyMix, p.fx.delayMix);

    p.fx.revMode    = rdi(revMode, 0, 4, p.fx.revMode);
    p.fx.revSize    = rd(revSize, p.fx.revSize);
    p.fx.revDamp    = rd(revDamp, p.fx.revDamp);
    p.fx.revLowCut  = rd(revLoCut, p.fx.revLowCut);
    p.fx.revHighCut = rd(revHiCut, p.fx.revHighCut);
    p.fx.revMix     = rd(revMix, p.fx.revMix);

    p.fx.eqMode = rdi(eqMode, 0, 12, p.fx.eqMode);
    for (int b = 0; b < zeta::kNumEqBands; ++b)
        p.fx.eqBands[static_cast<size_t>(b)] = rd(eqBands[static_cast<size_t>(b)], p.fx.eqBands[static_cast<size_t>(b)]);
    p.fx.cabSim = rdi(cabSim, 0, zeta::kNumCabCurves - 1, p.fx.cabSim);

    // 8 Performance Macros (additive offsets when non-zero; 0.0 preserves exact patch state)
    const float mCut   = std::clamp(rd(macros[0], 0.0f), 0.0f, 1.0f);
    const float mRes   = std::clamp(rd(macros[1], 0.0f), 0.0f, 1.0f);
    const float mSep   = std::clamp(rd(macros[2], 0.0f), 0.0f, 1.0f);
    const float mShape = std::clamp(rd(macros[3], 0.0f), 0.0f, 1.0f);
    const float mMulti = std::clamp(rd(macros[4], 0.0f), 0.0f, 1.0f);
    const float mMod   = std::clamp(rd(macros[5], 0.0f), 0.0f, 1.0f);
    const float mDly   = std::clamp(rd(macros[6], 0.0f), 0.0f, 1.0f);
    const float mRev   = std::clamp(rd(macros[7], 0.0f), 0.0f, 1.0f);

    if (mCut > 0.0005f) {
        for (auto& f : p.filters)
            if (f.type > 0) f.cutoff = std::clamp(f.cutoff + mCut * 0.45f, 0.0f, 1.0f);
    }
    if (mRes > 0.0005f) {
        for (auto& f : p.filters)
            if (f.type > 0) f.reso = std::clamp(f.reso + mRes * 0.55f, 0.0f, 1.0f);
    }
    if (mSep > 0.0005f) {
        for (auto& f : p.filters)
            if (f.type > 0) f.separation = std::clamp(f.separation + mSep * 0.65f, -1.0f, 1.0f);
    }
    if (mShape > 0.0005f) {
        for (auto& o : p.oscs) {
            if (o.wave > 0) {
                o.shapers[0] = std::clamp(o.shapers[0] + mShape * 0.55f, 0.0f, 1.0f);
                o.shapers[4] = std::clamp(o.shapers[4] + mShape * 0.45f, 0.0f, 1.0f);
            }
        }
    }
    if (mMulti > 0.0005f) {
        for (auto& o : p.oscs)
            if (o.wave > 0) o.phase = std::clamp(o.phase + mMulti * 0.60f, 0.0f, 1.0f);
    }
    if (mMod > 0.0005f) {
        if (p.fx.modMode == 0) p.fx.modMode = 3;
        p.fx.modMix = std::clamp(p.fx.modMix + mMod * 0.55f, 0.0f, 1.0f);
    }
    if (mDly > 0.0005f) {
        if (p.fx.delayMode == 0) p.fx.delayMode = 3;
        p.fx.delayMix = std::clamp(p.fx.delayMix + mDly * 0.55f, 0.0f, 1.0f);
    }
    if (mRev > 0.0005f) {
        if (p.fx.revMode == 0) p.fx.revMode = 3;
        p.fx.revMix = std::clamp(p.fx.revMix + mRev * 0.60f, 0.0f, 1.0f);
    }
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
