// SPDX-License-Identifier: MPL-2.0
#include "dsp/ZetaTypes.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace zeta {

namespace {

constexpr const char* kWaveNames[kTotalWaveforms] = {
    "Off",
    "Vintage Saw 1",     "Vintage Saw 2",     "Pure Sine",         "Pure Square",
    "Vintage Square",    "Triangle",          "Pulse 25%",         "Pulse 12%",
    "Super Harmonic 1",  "Super Harmonic 2",  "Warm Tri-Saw",      "Bright Ramp",
    "Hollow Pulse",      "Double Saw",        "Octave Saw",        "Sync Sweep 1",
    "Sync Sweep 2",      "Sync Bite",         "FM Bell 1",         "FM Bell 2",
    "FM Metallic",       "FM Tine EP",        "FM Bass Bite",      "Digital Glass",
    "Formant A",         "Formant E",         "Formant I",         "Formant O",
    "Formant U",         "Reso Peak 1",       "Reso Peak 2",       "Reso Comb",
    "Parabolic",         "Staircase 8",       "Harmonic Fold",     "Drawbar Full",
    "Drawbar Jazz",      "Drawbar Perc",      "Drawbar Hollow",    "Pipe Flute",
    "Reed Oboe",         "Clarinet Odd",      "Brass Harmonic",    "String Ensemble",
    "Vocal Choir 1",     "Vocal Choir 2",     "Throat Formant",    "Clav Pulse",
    "Harpsi Pluck",      "Metallic Chime",    "Bell Cluster",      "Fifths Stack",
    "Sub Sine + Oct",    "Sub Saw + Oct",     "Sub Pulse",         "AcidReso Saw",
    "AcidReso Sqr",      "Filtered Noise",    "White Noise",
    "User Wave 1",       "User Wave 2",       "User Wave 3",
    "User Wave 4",       "User Wave 5",       "User Wave 6"
};

constexpr const char* kShaperNames[kNumShapers] = {
    "Warp", "Twist", "Multipoint", "Window", "Drive", "Wave", "Offset",
    "Shrink", "SelfSync", "Bit Crush", "Symmetry", "DC Adjust", "Spectral HPF", "Spectral LPF"
};

constexpr const char* kOscModeNames[8] = {
    "NSYNC", "ISYNC", "NFREE", "IFREE", "SMULTI", "FMULTI", "FIX SYNC", "FIX FREE"
};

constexpr const char* kOscGroupNames[5] = {
    "ADD", "RING", "SYNC", "PM", "FM"
};

constexpr const char* kFilterTypeNames[11] = {
    "Off", "12dB LPF", "24dB LPF", "36dB LPF",
    "12dB HPF", "24dB HPF", "12dB BPF", "24dB BPF",
    "12dB Notch", "36dB Formant", "Reso Comb"
};

constexpr const char* kModSourceNames[35] = {
    "Off",
    "LFO 1", "LFO 2", "LFO 3", "LFO 4", "LFO 5", "LFO 6", "Global LFO 1",
    "EG 1", "EG 2", "EG 3", "EG 4", "EG 5", "EG 6", "Amp EG", "Pitch EG",
    "Global LFO 2", "Note Keytrack", "Velocity", "Release Vel", "Aftertouch",
    "Pitch Bend", "Mod Wheel", "Breath CC2", "Foot CC4", "Expression",
    "Unison Index", "Voice Random", "Alt Flip", "Audio Env", "Arp Gate",
    "Gate On", "X-Y Pad X", "X-Y Pad Y", "On (Unity)"
};

constexpr const char* kModCurveNames[16] = {
    "Linear +", "Linear -", "Exp +", "Exp -",
    "Log +", "Log -", "S-Curve +", "S-Curve -",
    "Quad +", "Pitch Fine", "Pitch Oct +", "Pitch Oct -",
    "Bipolar", "Step 4", "Step 8", "Step 12"
};

constexpr const char* kModControlNames[21] = {
    "Off", "Velocity", "Keytrack", "Aftertouch", "Pitch Bend",
    "Breath CC2", "Foot CC4", "Mod Wheel", "Expression", "X-Y Pad X",
    "X-Y Pad Y", "LFO 1", "LFO 2", "EG 1", "EG 2",
    "Amp EG", "Pitch EG", "Unison Idx", "Random", "ModWheel Inv", "Vel Inv"
};

constexpr const char* kModDestNames[87] = {
    "Off",
    "Osc 1 Pitch", "Osc 2 Pitch", "Osc 3 Pitch", "Osc 4 Pitch", "Osc 5 Pitch", "Osc 6 Pitch",
    "All Osc Pitch",
    "Osc 1 Level", "Osc 2 Level", "Osc 3 Level", "Osc 4 Level", "Osc 5 Level", "Osc 6 Level",
    "All Osc Level",
    "Filter 1 Cutoff", "Filter 2 Cutoff", "Both Flt Cutoff",
    "Filter 1 Reso", "Filter 2 Reso", "Both Flt Reso",
    "Filter 1 Sep", "Filter 2 Sep", "Both Flt Sep",
    "Osc 1 Pan", "Osc 2 Pan", "Osc 3 Pan", "Osc 4 Pan", "Osc 5 Pan", "Osc 6 Pan",
    "Main Level", "Filter 1 Pan", "Filter 2 Pan", "Voice Pan",
    "Osc 1 Bus", "Osc 2 Bus", "Osc 3 Bus", "Osc 4 Bus", "Osc 5 Bus", "Osc 6 Bus",
    "Osc 1 Symmetry", "Osc 2 Symmetry", "Osc 3 Symmetry", "Osc 4 Symmetry", "Osc 5 Symmetry", "Osc 6 Symmetry",
    "All Symmetry",
    "LFO 1 Speed", "LFO 2 Speed", "LFO 3 Speed", "LFO 4 Speed", "LFO 5 Speed", "LFO 6 Speed",
    "Glb LFO 1 Spd", "Glb LFO 2 Spd",
    "Dist Drive", "Mod FX Mix", "Mod FX Rate", "Delay Mix", "Delay Fbk", "Delay Tone",
    "Osc 1 Warp", "Osc 2 Warp", "Osc 3 Warp", "Osc 4 Warp", "Osc 5 Warp", "Osc 6 Warp",
    "All Osc Warp",
    "Osc 1 SelfSync", "Osc 2 SelfSync", "Osc 3 SelfSync", "Osc 4 SelfSync",
    "Reverb Mix", "Reverb Size", "Reverb Damp", "FX Master Mix", "EQ High Gain", "EQ Low Gain", "Cab Sim Mix",
    "Osc 1 Drive", "Osc 2 Drive", "Osc 3 Drive", "Osc 1 LPF", "Osc 2 LPF", "Osc 3 LPF",
    "Filter 1 Level", "Filter 2 Level"
};

constexpr const char* kEqModeNames[13] = {
    "Off", "Wide 1", "Wide 2", "Wide 3", "Half 1", "Half 2", "Half 3",
    "Formant", "Warm Tilt", "Presence", "Sub Focus", "Air Sheen", "High Shift"
};

constexpr const char* kCabSimNames[kNumCabCurves] = {
    "Off",
    "4x12 Modern Closed", "4x12 Vintage Green", "4x12 Tight Lead", "4x12 Scoop Stack", "4x12 Dark Heavy",
    "2x12 Open Combo",    "2x12 Brit Class-A",  "2x12 Clean Twin",  "2x12 Warm Alnico", "2x12 Bright Chime",
    "1x12 Boutique",      "1x12 Small Tweed",   "1x10 Studio Box",  "1x15 Deep Jazz",   "1x8 Vintage Champ",
    "8x10 Arena Bass",    "4x10 Punch Bass",    "1x15 Sub Reflex",  "2x10 Horn Bass",   "Folded Sub Horn",
    "Rotary Horn Fast",   "Rotary Drum Warm",   "Tape Console Sat", "Tube Preamp Body", "Vinyl Lo-Fi Box",
    "AM Radio Speaker",   "Telephone Band",     "Megaphone Cone",   "Hollow Acoustic",  "Wide Stereo Stage"
};

inline float clamp01(float v) noexcept {
    return std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : 0.0f;
}

int mapFxbControlToInternal(float rawVal) noexcept {
    const int c = std::clamp(static_cast<int>(std::lround(clamp01(rawVal) * 138.0f)), 0, 138);
    if (c == 0) return 0;   // Off
    if (c == 1) return 1;   // Velocity
    if (c == 2) return 2;   // Keytrack
    if (c == 3) return 3;   // Aftertouch
    if (c == 4) return 4;   // Pitch Bend
    if (c == 7) return 7;   // Mod Wheel (CC1 / legacy slot 7)
    if (c == 10) return 9;  // XY-X
    if (c == 11) return 10; // XY-Y
    if (c == 19) return 19; // Mod Wheel Inverted / Breath
    if (c <= 20) return c;
    return 7; // High MIDI CC numbers gracefully map to ModWheel/Expression scaler
}

float mapInternalControlToFxb(int ctrl) noexcept {
    if (ctrl <= 0) return 0.0f;
    if (ctrl == 1) return 1.0f / 138.0f;
    if (ctrl == 7) return 7.0f / 138.0f;
    if (ctrl == 9) return 10.0f / 138.0f;
    if (ctrl == 10) return 11.0f / 138.0f;
    if (ctrl == 19) return 19.0f / 138.0f;
    return std::clamp(static_cast<float>(ctrl) / 138.0f, 0.0f, 1.0f);
}

} // namespace

const char* waveformName(int waveIdx) noexcept {
    if (waveIdx < 0 || waveIdx >= kTotalWaveforms)
        return "Off";
    return kWaveNames[waveIdx];
}

const char* shaperName(int shaperIdx) noexcept {
    if (shaperIdx < 0 || shaperIdx >= kNumShapers)
        return "Warp";
    return kShaperNames[shaperIdx];
}

const char* oscModeName(int modeIdx) noexcept {
    return kOscModeNames[std::clamp(modeIdx, 0, 7)];
}

const char* oscGroupName(int groupIdx) noexcept {
    return kOscGroupNames[std::clamp(groupIdx, 0, 4)];
}

const char* filterTypeName(int typeIdx) noexcept {
    return kFilterTypeNames[std::clamp(typeIdx, 0, 10)];
}

const char* modSourceName(int srcIdx) noexcept {
    return kModSourceNames[std::clamp(srcIdx, 0, 34)];
}

const char* modCurveName(int curveIdx) noexcept {
    return kModCurveNames[std::clamp(curveIdx, 0, 15)];
}

const char* modControlName(int ctrlIdx) noexcept {
    return kModControlNames[std::clamp(ctrlIdx, 0, 20)];
}

const char* modDestName(int dstIdx) noexcept {
    return kModDestNames[std::clamp(dstIdx, 0, 86)];
}

const char* eqModeName(int modeIdx) noexcept {
    return kEqModeNames[std::clamp(modeIdx, 0, 12)];
}

const char* cabSimName(int simIdx) noexcept {
    return kCabSimNames[std::clamp(simIdx, 0, kNumCabCurves - 1)];
}

float syncDivToBeats(int syncIdx) noexcept {
    // Musical beat divisions from 4 bars down to 1/64
    static constexpr float kBeats[25] = {
        1.0f,   // 0: 1/4 default
        16.0f,  // 1: 4/1
        12.0f,  // 2: 3/1
        8.0f,   // 3: 2/1
        6.0f,   // 4: 1/1D
        4.0f,   // 5: 1/1
        3.0f,   // 6: 1/2D
        2.0f,   // 7: 1/2
        1.5f,   // 8: 1/4D
        1.3333f,// 9: 1/2T
        1.0f,   // 10: 1/4
        0.75f,  // 11: 1/8D
        0.6667f,// 12: 1/4T
        0.5f,   // 13: 1/8
        0.375f, // 14: 1/16D
        0.3333f,// 15: 1/8T
        0.25f,  // 16: 1/16
        0.1875f,// 17: 1/32D
        0.1667f,// 18: 1/16T
        0.125f, // 19: 1/32
        0.0833f,// 20: 1/32T
        0.0625f,// 21: 1/64
        0.5f, 0.25f, 0.125f
    };
    return kBeats[std::clamp(syncIdx, 0, 24)];
}

ZetaPatch ZetaPatch::makeInit() {
    ZetaPatch p;
    std::snprintf(p.name, sizeof(p.name), "Init Zeta Saw");

    p.oscs[0].wave = 1; // Vintage Saw 1
    p.oscs[0].mode = static_cast<int>(OscMode::NSync);
    p.oscs[0].bus = 0.50f;
    p.oscs[0].level = 0.80f;
    for (int i = 1; i < kNumOscs; ++i) {
        p.oscs[static_cast<size_t>(i)].wave = 0; // Off
        p.oscs[static_cast<size_t>(i)].bus = 0.50f;
        p.oscs[static_cast<size_t>(i)].level = 0.75f;
    }

    p.filters[0].type = static_cast<int>(FilterType::Lpf24);
    p.filters[0].cutoff = 0.82f;
    p.filters[0].reso = 0.12f;
    p.filters[0].level = 0.85f;

    p.filters[1].type = static_cast<int>(FilterType::Off);
    p.filters[1].cutoff = 0.50f;
    p.filters[1].reso = 0.0f;
    p.filters[1].level = 0.75f;
    p.filterRouting = 1; // Serial

    for (int e = 0; e < kNumEgs; ++e) {
        auto& eg = p.egs[static_cast<size_t>(e)];
        eg.delay = 0.0f;
        eg.attack = 0.005f;
        eg.slopeTime = 0.0f;
        eg.slopeLevel = 1.0f;
        eg.decay = 0.42f;
        eg.sustain = (e == kEgAmpIdx) ? 1.0f : 0.20f;
        eg.release = 0.22f;
        eg.amount = (e == kEgAmpIdx) ? 1.0f : 0.0f;
        eg.curve = 1;
    }

    // Default helpful ModWheel vibrato & XY filter control
    p.modRows[0] = {1, true, 0.0f, 0.25f, 12, 7, 7}; // LFO 1 x ModWheel -> All Pitch
    p.xyX = 0.5f;
    p.xyY = 0.5f;
    return p;
}

ZetaPatch ZetaPatch::makeEmptySlot() {
    ZetaPatch p = makeInit();
    std::snprintf(p.name, sizeof(p.name), "---");
    p.oscs[0].wave = 0;
    p.filters[0].type = 0;
    p.filters[0].cutoff = 0.5f;
    p.filters[0].reso = 0.0f;
    p.filters[0].level = 0.75f;
    p.filterRouting = 0;
    p.modRows[0] = {};
    return p;
}

ZetaPatch ZetaPatch::fromFxbFloats(const float* f, const char* patchName24) {
    ZetaPatch p;
    if (patchName24 != nullptr) {
        std::strncpy(p.name, patchName24, sizeof(p.name) - 1);
        p.name[sizeof(p.name) - 1] = '\0';
    }
    if (f == nullptr)
        return p;

    p.hasRawFxb = true;
    for (int i = 0; i < kFxbNumFloats; ++i)
        p.rawFloats[static_cast<size_t>(i)] = std::isfinite(f[i]) ? f[i] : 0.0f;

    // 1. 6 Oscillators (F[1..54]) + 14 Waveshapers (F[431..514])
    // In 'z3ta' .fxb, F[7..12] is Phase / MULTI stereo spread, and F[13..18] is continuous Filter 1..2 Bus (0.5 = 50/50).
    for (int i = 0; i < kNumOscs; ++i) {
        auto& o = p.oscs[static_cast<size_t>(i)];
        o.fine = std::clamp((clamp01(f[1 + i]) - 0.5f) * 2.0f, -1.0f, 1.0f);
        o.phase = clamp01(f[7 + i]); // Phase & MULTI 8-saw stereo detune spread
        o.bus = clamp01(f[13 + i]);  // Continuous Filter 1..2 Bus (0.0 = Flt 1, 0.5 = Both, 1.0 = Flt 2)
        o.pan = 0.0f;                // Stereo placement handled via Dual Filter Pan F[69..70] & MULTI spread
        o.level = clamp01(f[19 + i]);
        o.wave = std::clamp(static_cast<int>(std::lround(clamp01(f[25 + i]) * 59.0f)), 0, 59);
        o.transpose = std::clamp(static_cast<int>(std::lround((clamp01(f[31 + i]) - 0.5f) * 24.0f)), -12, 12);
        // F[37..42] init=0.46 / 0.50 -> 0 oct, 0.40 -> -1, 0.60 -> +1, 0.70 -> +2
        o.octave = std::clamp(static_cast<int>(std::lround((clamp01(f[37 + i]) - 0.48f) * 10.0f)), -5, 5);
        o.mode = std::clamp(static_cast<int>(std::lround(clamp01(f[43 + i]) * 7.0f)), 0, 7);
        o.group = std::clamp(static_cast<int>(std::lround(clamp01(f[49 + i]) * 4.0f)), 0, 4);

        for (int s = 0; s < kNumShapers; ++s)
            o.shapers[static_cast<size_t>(s)] = clamp01(f[431 + s * 6 + i]);
    }

    // 2. Global Voice & Pitch Bend (F[55..62])
    const float polyRaw = clamp01(f[55]);
    p.polyMode = (polyRaw > 0.65f) ? 2 : ((polyRaw > 0.20f) ? 1 : 0);
    p.glideTime = clamp01(f[56]);
    p.bendUp = std::clamp(static_cast<int>(std::lround( std::abs(clamp01(f[58]) - 0.5f) * 24.0f )), 0, 24);
    p.bendDown = std::clamp(static_cast<int>(std::lround( std::abs(0.5f - clamp01(f[59])) * 24.0f )), 0, 24);
    if (p.bendUp == 0 && std::abs(f[58] - 0.583333f) < 0.02f) p.bendUp = 2;
    if (p.bendDown == 0 && std::abs(f[59] - 0.416667f) < 0.02f) p.bendDown = 2;

    // 3. Dual Multimode Filters (F[63..75], F[527..529])
    for (int fi = 0; fi < kNumFilters; ++fi) {
        auto& flt = p.filters[static_cast<size_t>(fi)];
        flt.type = std::clamp(static_cast<int>(std::lround(clamp01(f[63 + fi]) * 10.0f)), 0, 10);
        flt.cutoff = clamp01(f[65 + fi]);
        flt.reso = clamp01(f[67 + fi]);
        flt.pan = std::clamp((clamp01(f[69 + fi]) - 0.5f) * 2.0f, -1.0f, 1.0f);
        flt.level = clamp01(f[71 + fi]);
        flt.limiter = clamp01(f[73 + fi]);
        flt.separation = std::clamp(f[528 + fi], -1.0f, 1.0f);
    }
    // Legacy 'z3ta' 1.x banks pan Filter 1 & Filter 2 Left/Right in Parallel even when F[527] == 1.0 (KeyFollow/Link).
    const bool stereoSplitDualFilters = (p.filters[0].type != 0 && p.filters[1].type != 0)
        && (std::abs(p.filters[0].pan) > 0.05f || std::abs(p.filters[1].pan) > 0.05f);
    p.filterRouting = (f[527] >= 0.5f && !stereoSplitDualFilters) ? 1 : 0;

    // 4. 6 Local LFOs (F[77..130]) + 2 Global LFOs (F[131..139])
    for (int l = 0; l < kNumLocalLfos; ++l) {
        auto& lfo = p.lfos[static_cast<size_t>(l)];
        lfo.wave1 = std::clamp(static_cast<int>(std::lround(clamp01(f[77 + l]) * 59.0f)), 0, 59);
        lfo.wave2 = std::clamp(static_cast<int>(std::lround(clamp01(f[83 + l]) * 59.0f)), 0, 59);
        if (lfo.wave1 == 0) lfo.wave1 = 3; // Sine default when uninitialized
        if (lfo.wave2 == 0) lfo.wave2 = lfo.wave1;
        if (f[107 + l] > 0.005f) {
            lfo.sync = std::clamp(static_cast<int>(std::lround(clamp01(f[89 + l]) * 24.0f)), 0, 24);
            lfo.speed = clamp01(f[107 + l]);
        } else {
            lfo.sync = 0;
            lfo.speed = clamp01(f[89 + l]);
        }
        lfo.combine = std::clamp(static_cast<int>(std::lround(clamp01(f[95 + l]) * 8.0f)), 0, 8);
        lfo.phase = clamp01(f[101 + l]);
        lfo.delay = clamp01(f[113 + l]);
        lfo.fadeIn = clamp01(f[119 + l]);
        lfo.morph = clamp01(f[125 + l]);
    }
    for (int g = 0; g < kNumGlobalLfos; ++g) {
        auto& lfo = p.lfos[static_cast<size_t>(kNumLocalLfos + g)];
        lfo.wave1 = 3;
        lfo.wave2 = 3;
        lfo.speed = clamp01(f[135 + g]);
        lfo.morph = clamp01(f[137 + g]);
    }

    // 5. 8 Multi-Stage Sloped Envelopes (F[140..203])
    for (int e = 0; e < kNumEgs; ++e) {
        auto& eg = p.egs[static_cast<size_t>(e)];
        const int base = 140 + e * 8;
        if (e == kEgPitchIdx) {
            eg.delay = 0.0f;
            eg.attack = clamp01(f[base + 1]);
            eg.slopeTime = clamp01(f[base + 2]);
            eg.slopeLevel = clamp01(f[base + 3]);
            eg.decay = clamp01(f[base + 4]);
            eg.sustain = 0.0f;
            eg.release = clamp01(f[base + 5]);
            eg.amount = std::clamp((clamp01(f[base + 0]) - 0.5f) * 2.0f, -1.0f, 1.0f);
            eg.curve = 1;
            continue;
        }
        eg.attack = clamp01(f[base + 0]);
        eg.slopeTime = clamp01(f[base + 1]);
        eg.slopeLevel = clamp01(f[base + 2]);
        eg.decay = clamp01(f[base + 3]);
        eg.sustain = clamp01(f[base + 4]);
        eg.release = clamp01(f[base + 5]);
        if (e == kEgAmpIdx)
            eg.amount = clamp01(f[base + 6]);
        else
            eg.amount = std::clamp((clamp01(f[base + 6]) - 0.5f) * 2.0f, -1.0f, 1.0f);
        eg.delay = clamp01(f[base + 7]);
        eg.curve = 1;
    }

    // 6. 16-Row Modulation Matrix (F[227..338])
    for (int r = 0; r < kNumModRows; ++r) {
        auto& row = p.modRows[static_cast<size_t>(r)];
        row.source = std::clamp(static_cast<int>(std::lround(clamp01(f[227 + r]) * 34.0f)), 0, 34);
        row.enabled = (f[243 + r] < 0.5f); // 0.0 = active in z3ta+
        row.minRange = clamp01(f[259 + r]);
        row.amount = std::clamp(f[275 + r], -1.0f, 1.0f);
        row.curve = std::clamp(static_cast<int>(std::lround(clamp01(f[291 + r]) * 15.0f)), 0, 15);
        row.control = mapFxbControlToInternal(f[307 + r]);
        row.destination = std::clamp(static_cast<int>(std::lround(clamp01(f[323 + r]) * 86.0f)), 0, 86);
    }

    // 7. 6-Stage Mastering FX + 7-Band EQ + Simulator (F[339..406])
    // Note: in legacy 'z3ta' 1.x banks, F[340] stores global voice allocation when drive (F[345]/F[342]) is 0,
    // while F[347] stores Distortion Mode (k / 9.0). Only enable Distortion when drive > 0.005!
    p.fx.distLevel = (f[339] > 0.01f) ? clamp01(f[339]) : 0.80f;
    p.fx.distDrive = std::max(clamp01(f[345]), clamp01(f[342]));
    if (p.fx.distDrive > 0.005f) {
        const int rawDistType = (f[347] > 0.01f)
            ? static_cast<int>(std::lround(clamp01(f[347]) * 9.0f))
            : static_cast<int>(std::lround(clamp01(f[340]) * 11.0f));
        p.fx.distMode = std::clamp(std::max(1, rawDistType), 1, 6);
    } else {
        p.fx.distMode = 0;
    }
    p.fx.distTone = (f[346] > 0.01f) ? clamp01(f[346]) : 0.65f;

    p.fx.modTone = clamp01(f[356]);
    p.fx.modMode = std::clamp(static_cast<int>(std::lround(clamp01(f[357]) * 5.0f)), 0, 5);
    p.fx.modRate = clamp01(f[358]);
    p.fx.modDepth = clamp01(f[359]);
    p.fx.modMix = clamp01(f[360]);
    if (p.fx.modMix > 0.02f && p.fx.modMode == 0)
        p.fx.modMode = 3; // 6-Voice Chorus active when mix > 0

    p.fx.delayMode = std::clamp(static_cast<int>(std::lround(clamp01(f[372]) * 4.0f)), 0, 4);
    p.fx.delayMix = (f[377] > 0.005f) ? clamp01(f[377]) : clamp01(f[373]);
    p.fx.delayLowCut = clamp01(f[368]);
    p.fx.delayHighCut = (f[369] > 0.01f) ? clamp01(f[369]) : 0.75f;
    p.fx.delayFeedback = (f[371] > 0.005f) ? clamp01(f[371]) : clamp01(f[376]);
    if (p.fx.delayMix > 0.02f && p.fx.delayMode == 0)
        p.fx.delayMode = 3; // Ping-Pong Stereo Delay active when mix > 0

    for (int b = 0; b < kNumEqBands; ++b)
        p.fx.eqBands[static_cast<size_t>(b)] = clamp01(f[378 + b]);
    p.fx.eqMode = std::clamp(static_cast<int>(std::lround(clamp01(f[385]) * 12.0f)), 0, 12);
    p.fx.cabSim = std::clamp(static_cast<int>(std::lround(clamp01(f[386]) * 73.0f)), 0, kNumCabCurves - 1);

    p.fx.compMode = (f[387] >= 0.5f) ? std::max(1, std::clamp(static_cast<int>(std::lround(clamp01(f[390]) * 3.0f)), 1, 3)) : 0;
    p.fx.compThreshold = (f[388] > 0.0f) ? clamp01(f[388]) : 0.5f;
    p.fx.compGain = clamp01(f[389]);

    p.fx.revSize = clamp01(f[396]);
    p.fx.revLowCut = clamp01(f[397]);
    p.fx.revDamp = clamp01(f[398]);
    p.fx.revHighCut = (f[399] > 0.01f) ? clamp01(f[399]) : 0.80f;
    p.fx.revMix = clamp01(f[400]);
    p.fx.revMode = std::clamp(static_cast<int>(std::lround(clamp01(f[401]) * 4.0f)), 0, 4);
    if (p.fx.revMix > 0.02f && p.fx.revMode == 0)
        p.fx.revMode = 2; // Mid Hall active when mix > 0

    // 8. Arpeggiator & XY Pad (F[407..430])
    p.arp.enabled = (f[417] >= 0.45f);
    p.arp.mode = std::clamp(static_cast<int>(std::lround(clamp01(f[416]) * 4.0f)), 0, 4);
    p.arp.sync = std::clamp(static_cast<int>(std::lround(clamp01(f[415]) * 7.0f)), 0, 7);
    p.arp.gate = (f[413] > 0.05f) ? clamp01(f[413]) : 0.65f;
    p.xyX = clamp01(f[429]);
    p.xyY = clamp01(f[430]);
    p.mainLevel = 0.80f;

    return p;
}

void ZetaPatch::toFxbFloats(float* out) const noexcept {
    if (out == nullptr)
        return;

    if (hasRawFxb) {
        std::memcpy(out, rawFloats.data(), sizeof(float) * kFxbNumFloats);
    } else {
        std::memset(out, 0, sizeof(float) * kFxbNumFloats);
        out[58] = 14.0f / 24.0f;
        out[59] = 10.0f / 24.0f;
        out[61] = 0.5f;
        out[62] = 0.5f;
        out[132] = 0.5f;
        out[134] = 0.5f;
        out[351] = 0.5f;
        out[352] = 0.1f;
        out[353] = 0.3f;
        out[354] = 0.3f;
        out[365] = 0.3f;
        out[366] = 0.3f;
        out[367] = 0.5f;
        out[530] = 1.0f;
        out[531] = 2.0f;
    }

    for (int i = 0; i < kNumOscs; ++i) {
        const auto& o = oscs[static_cast<size_t>(i)];
        out[1 + i]  = clamp01(0.5f + 0.5f * o.fine);
        out[7 + i]  = clamp01(o.phase);
        out[13 + i] = clamp01(o.bus);
        out[19 + i] = clamp01(o.level);
        out[25 + i] = clamp01(static_cast<float>(std::clamp(o.wave, 0, 59)) / 59.0f);
        out[31 + i] = clamp01(0.5f + static_cast<float>(std::clamp(o.transpose, -12, 12)) / 24.0f);
        out[37 + i] = (o.octave == 0 && !hasRawFxb)
            ? 0.46f
            : clamp01(0.48f + static_cast<float>(std::clamp(o.octave, -5, 5)) * 0.10f);
        out[43 + i] = clamp01(static_cast<float>(std::clamp(o.mode, 0, 7)) / 7.0f);
        out[49 + i] = clamp01(static_cast<float>(std::clamp(o.group, 0, 4)) / 4.0f);

        for (int s = 0; s < kNumShapers; ++s)
            out[431 + s * 6 + i] = clamp01(o.shapers[static_cast<size_t>(s)]);
    }

    out[55] = (polyMode == 2) ? 1.0f : ((polyMode == 1) ? 0.5f : 0.0f);
    out[56] = clamp01(glideTime);
    out[58] = clamp01(0.5f + static_cast<float>(std::clamp(bendUp, 0, 24)) / 24.0f);
    out[59] = clamp01(0.5f - static_cast<float>(std::clamp(bendDown, 0, 24)) / 24.0f);

    for (int fi = 0; fi < kNumFilters; ++fi) {
        const auto& flt = filters[static_cast<size_t>(fi)];
        out[63 + fi]  = clamp01(static_cast<float>(std::clamp(flt.type, 0, 10)) / 10.0f);
        out[65 + fi]  = clamp01(flt.cutoff);
        out[67 + fi]  = clamp01(flt.reso);
        out[69 + fi]  = clamp01(0.5f + 0.5f * flt.pan);
        out[71 + fi]  = clamp01(flt.level);
        out[73 + fi]  = clamp01(flt.limiter);
        out[528 + fi] = std::clamp(flt.separation, -1.0f, 1.0f);
    }
    out[527] = (filterRouting != 0) ? 1.0f : 0.0f;

    for (int l = 0; l < kNumLocalLfos; ++l) {
        const auto& lfo = lfos[static_cast<size_t>(l)];
        out[77 + l]  = clamp01(static_cast<float>(std::clamp(lfo.wave1, 0, 59)) / 59.0f);
        out[83 + l]  = clamp01(static_cast<float>(std::clamp(lfo.wave2, 0, 59)) / 59.0f);
        out[89 + l]  = clamp01(static_cast<float>(std::clamp(lfo.sync, 0, 24)) / 24.0f);
        out[95 + l]  = clamp01(static_cast<float>(std::clamp(lfo.combine, 0, 8)) / 8.0f);
        out[101 + l] = clamp01(lfo.phase);
        out[107 + l] = clamp01(lfo.speed);
        out[113 + l] = clamp01(lfo.delay);
        out[119 + l] = clamp01(lfo.fadeIn);
        out[125 + l] = clamp01(lfo.morph);
    }
    for (int g = 0; g < kNumGlobalLfos; ++g) {
        const auto& lfo = lfos[static_cast<size_t>(kNumLocalLfos + g)];
        out[135 + g] = clamp01(lfo.speed);
        out[137 + g] = clamp01(lfo.morph);
    }

    for (int e = 0; e < kNumEgs; ++e) {
        const auto& eg = egs[static_cast<size_t>(e)];
        const int base = 140 + e * 8;
        if (e == kEgPitchIdx) {
            out[base + 0] = ( std::abs(eg.amount) < 1e-4f && !hasRawFxb ) ? 0.0f : clamp01(0.5f + 0.5f * eg.amount);
            out[base + 1] = clamp01(eg.attack);
            out[base + 2] = clamp01(eg.slopeTime);
            out[base + 3] = ( std::abs(eg.amount) < 1e-4f && !hasRawFxb ) ? 0.0f : clamp01(eg.slopeLevel);
            out[base + 4] = clamp01(eg.decay);
            out[base + 5] = clamp01(eg.release);
            continue;
        }
        out[base + 0] = clamp01(eg.attack);
        out[base + 1] = clamp01(eg.slopeTime);
        out[base + 2] = clamp01(eg.slopeLevel);
        out[base + 3] = clamp01(eg.decay);
        out[base + 4] = clamp01(eg.sustain);
        out[base + 5] = clamp01(eg.release);
        out[base + 6] = (e == kEgAmpIdx) ? clamp01(eg.amount) : clamp01(0.5f + 0.5f * eg.amount);
        out[base + 7] = clamp01(eg.delay);
    }

    for (int r = 0; r < kNumModRows; ++r) {
        const auto& row = modRows[static_cast<size_t>(r)];
        out[227 + r] = clamp01(static_cast<float>(std::clamp(row.source, 0, 34)) / 34.0f);
        out[243 + r] = row.enabled ? 0.0f : 1.0f;
        out[259 + r] = clamp01(row.minRange);
        out[275 + r] = std::clamp(row.amount, -1.0f, 1.0f);
        out[291 + r] = clamp01(static_cast<float>(std::clamp(row.curve, 0, 15)) / 15.0f);
        out[307 + r] = hasRawFxb ? out[307 + r] : mapInternalControlToFxb(row.control);
        if (!hasRawFxb || mapFxbControlToInternal(out[307 + r]) != row.control)
            out[307 + r] = mapInternalControlToFxb(row.control);
        out[323 + r] = clamp01(static_cast<float>(std::clamp(row.destination, 0, 86)) / 86.0f);
    }

    out[339] = clamp01(fx.distLevel);
    out[340] = clamp01(static_cast<float>(std::clamp(fx.distMode, 0, 6)) / 6.0f);
    out[345] = clamp01(fx.distDrive);
    out[346] = clamp01(fx.distTone);

    out[356] = clamp01(fx.modTone);
    out[357] = clamp01(static_cast<float>(std::clamp(fx.modMode, 0, 5)) / 5.0f);
    out[358] = clamp01(fx.modRate);
    out[359] = clamp01(fx.modDepth);
    out[360] = clamp01(fx.modMix);

    out[368] = clamp01(fx.delayLowCut);
    out[369] = clamp01(fx.delayHighCut);
    out[372] = clamp01(static_cast<float>(std::clamp(fx.delayMode, 0, 4)) / 4.0f);
    out[373] = clamp01(fx.delayMix);
    out[376] = clamp01(fx.delayFeedback);

    for (int b = 0; b < kNumEqBands; ++b)
        out[378 + b] = clamp01(fx.eqBands[static_cast<size_t>(b)]);
    out[385] = clamp01(static_cast<float>(std::clamp(fx.eqMode, 0, 12)) / 12.0f);
    out[386] = clamp01(static_cast<float>(std::clamp(fx.cabSim, 0, kNumCabCurves - 1)) / 73.0f);

    out[387] = (fx.compMode > 0) ? 1.0f : 0.0f;
    out[388] = clamp01(fx.compThreshold);
    out[389] = clamp01(fx.compGain);
    out[390] = (fx.compMode > 0) ? clamp01(static_cast<float>(fx.compMode) / 3.0f) : 0.0f;

    out[396] = clamp01(fx.revSize);
    out[397] = clamp01(fx.revLowCut);
    out[398] = clamp01(fx.revDamp);
    out[399] = clamp01(fx.revHighCut);
    out[400] = clamp01(fx.revMix);
    out[401] = clamp01(static_cast<float>(std::clamp(fx.revMode, 0, 4)) / 4.0f);

    out[413] = clamp01(arp.gate);
    out[415] = clamp01(static_cast<float>(std::clamp(arp.sync, 0, 7)) / 7.0f);
    out[416] = clamp01(static_cast<float>(std::clamp(arp.mode, 0, 4)) / 4.0f);
    out[417] = arp.enabled ? 1.0f : 0.0f;
    out[429] = clamp01(xyX);
    out[430] = clamp01(xyY);
    out[586] = 1.5f;
}

} // namespace zeta
