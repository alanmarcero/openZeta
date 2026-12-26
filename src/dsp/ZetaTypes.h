// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace zeta {

constexpr int kNumOscs = 6;
constexpr int kNumShapers = 14;
constexpr int kNumFactoryWaves = 60; // 0 = OFF, 1..59 = factory single-cycle spectra
constexpr int kNumUserWaves = 6;     // 60..65 = user .wav single-cycle slots 1..6
constexpr int kTotalWaveforms = kNumFactoryWaves + kNumUserWaves;
constexpr int kWaveSize = 2048;
constexpr int kWaveMask = kWaveSize - 1;
constexpr int kHalfBins = kWaveSize / 2; // 1024 harmonic bins
constexpr int kNumMips = 18;             // Half-octave brickwall mips: 1024, 724, 512, 362, ..., 11, 8, 5, 4, 2

constexpr int kNumFilters = 2;
constexpr int kNumEgs = 8;        // 0..5 = EG 1..6, 6 = Amp EG, 7 = Pitch EG
constexpr int kEgAmpIdx = 6;
constexpr int kEgPitchIdx = 7;

constexpr int kNumLocalLfos = 6;  // 0..5 = per-voice LFO 1..6
constexpr int kNumGlobalLfos = 2; // 6..7 = global LFO 7..8
constexpr int kNumLfos = kNumLocalLfos + kNumGlobalLfos;

constexpr int kNumModRows = 16;
constexpr int kNumEqBands = 7;
constexpr int kNumCabCurves = 31; // 0 = Off, 1..30 = 30 stereo cabinet/amp curves
constexpr int kMaxPolyVoices = 32;
constexpr int kMultiSubOscs = 8;  // 4 stereo L/R detuned pairs -> up to 48 saws/voice

// Binary 'z3ta' .fxb / .fxp format constants
constexpr uint32_t kFxbChunkMagic = 0x43636E4Bu; // 'CcnK'
constexpr uint32_t kFxbBankMagic  = 0x46424368u; // 'FBCh'
constexpr uint32_t kFxbProgMagic  = 0x46504368u; // 'FPCh'
constexpr uint32_t kFxbZetaFxId   = 0x7A337461u; // 'z3ta'
constexpr int kFxbNumFloats       = 588;
constexpr int kFxbNumPrograms     = 768;         // 6 banks A..F x 128
constexpr int kFxbBankSize        = 128;
constexpr int kFxbStructBytes     = 4996;
constexpr int32_t kFxbEngineVer   = 15000;

enum class ShaperId : int {
    Warp = 0,
    Twist = 1,
    Multipoint = 2,
    Window = 3,
    Drive = 4,
    Wave = 5,
    Offset = 6,
    Shrink = 7,
    SelfSync = 8,
    BitReduction = 9,
    Symmetry = 10,
    DcAdjust = 11,
    Hpf = 12,
    Lpf = 13
};

enum class OscMode : int {
    NSync = 0,     // Normal Key-Sync
    ISync = 1,     // Inverted Key-Sync
    NFree = 2,     // Normal Free-Running
    IFree = 3,     // Inverted Free-Running
    SMulti = 4,    // 8-Saw Stereo Multi Key-Sync
    FMulti = 5,    // 8-Saw Stereo Multi Free-Running
    FixedSync = 6, // Fixed Pitch Key-Sync
    FixedFree = 7  // Fixed Pitch Free-Running
};

enum class OscGroup : int {
    Add = 0,  // Independent additive output to Filter Bus
    Ring = 1, // Circular Ring Mod (Osc i * Osc next)
    Sync = 2, // Circular Hard Sync (Osc i resets Osc next)
    Pm = 3,   // Circular Phase Modulation (Osc i -> phase of Osc next)
    Fm = 4    // Circular Frequency Modulation (Osc i -> freq of Osc next)
};

enum class FilterType : int {
    Off = 0,
    Lpf12 = 1,
    Lpf24 = 2,
    Lpf36 = 3,
    Hpf12 = 4,
    Hpf24 = 5,
    Bpf12 = 6,
    Bpf24 = 7,
    Brf12 = 8,
    Formant36 = 9,
    ResoComb = 10
};

enum class EgCurve : int {
    Linear = 0,
    Exponential = 1,
    Convex = 2
};

enum class LfoCombine : int {
    TimeMorph = 0,
    Add = 1,
    Sub = 2,
    Mul = 3,
    Min = 4,
    Max = 5,
    Half1 = 6,
    Half2 = 7,
    OneShot = 8
};

enum class VoicePolyMode : int {
    Poly = 0,
    Mono = 1,
    Legato = 2
};

struct OscParams {
    int wave = 0;           // 0 = Off, 1..59 = Factory, 60..65 = User 1..6
    int mode = 0;           // 0..7 (OscMode)
    int group = 0;          // 0..4 (OscGroup)
    int octave = 0;         // -5..+5
    int transpose = 0;      // -12..+12 semitones
    float fine = 0.0f;      // -1.0..+1.0 (+-100 cents)
    float phase = 0.0f;     // 0.0..1.0 initial phase / multi detune spread
    float bus = 0.0f;       // 0.0 = Filter 1 .. 1.0 = Filter 2
    float pan = 0.0f;       // -1.0..+1.0
    float level = 0.75f;    // 0.0..1.0
    std::array<float, kNumShapers> shapers{{
        0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
        0.5f, // Symmetry (0.5 = neutral)
        0.5f, // DC Adjust (0.5 = neutral)
        0.0f, // HPF
        0.0f  // LPF
    }};
};

struct FilterParams {
    int type = 0;           // 0..10 (FilterType)
    float cutoff = 0.5f;    // 0.0..1.0 (log 20 Hz .. 20 kHz)
    float reso = 0.0f;      // 0.0..1.0
    float separation = 0.0f;// -1.0..+1.0 (+-2 octaves secondary/tertiary stage offset)
    float pan = 0.0f;       // -1.0..+1.0
    float level = 0.75f;    // 0.0..1.0
    float limiter = 0.0f;   // 0.0..1.0 soft stage saturation
};

struct EgParams {
    float delay = 0.0f;      // 0..1 (0..5 s)
    float attack = 0.0f;     // 0..1 (0.5 ms .. 8 s)
    float slopeTime = 0.0f;  // 0..1 (0 ms .. 6 s)
    float slopeLevel = 1.0f; // 0..1
    float decay = 0.5f;      // 0..1 (2 ms .. 10 s)
    float sustain = 0.1f;    // 0..1
    float release = 0.2f;    // 0..1 (2 ms .. 12 s)
    float amount = 0.0f;     // -1..+1 on Mod/Pitch EGs; 0..1 on Amp EG
    int curve = 1;           // 0=Linear, 1=Exponential, 2=Convex
};

struct LfoParams {
    int wave1 = 3;           // 0=Off, 1..59 (3=Sine, 1=Saw, 4=Square, etc.)
    int wave2 = 3;
    float morph = 0.5f;      // 0..1 blend between wave1 and wave2
    int combine = 0;         // 0..8 (LfoCombine)
    float speed = 0.35f;     // 0..1 (0.02 Hz .. 40 Hz)
    int sync = 0;            // 0 = Free Hz, 1..24 = Tempo Sync divisions
    float phase = 0.5f;      // 0..1 (0.5 = free, else key-sync phase)
    float delay = 0.0f;      // 0..1 (0..5 s)
    float fadeIn = 0.0f;     // 0..1 (0..5 s)
};

struct ModRow {
    int source = 0;          // 0..34
    bool enabled = true;
    float minRange = 0.0f;   // 0..1
    float amount = 0.0f;     // -1..+1 (or 0..1 when unipolar curve)
    int curve = 0;           // 0..15
    int control = 0;         // 0..24
    int destination = 0;     // 0..86
};

struct FxParams {
    // 1. Distortion / Decimator
    int distMode = 0;        // 0=Off, 1=Soft, 2=Tube, 3=HardClip, 4=HeavyMetal, 5=Decimator, 6=Wavefold
    float distDrive = 0.35f; // 0..1
    float distTone = 0.65f;  // 0..1
    float distLevel = 0.80f; // 0..1

    // 2. 6-Voice Modulator
    int modMode = 0;         // 0=Off, 1=MonoChorus, 2=StereoChorus, 3=6VoiceChorus, 4=Flanger, 5=Phaser
    float modRate = 0.25f;   // 0..1
    float modDepth = 0.40f;  // 0..1
    float modFeedback = 0.20f;// 0..1
    float modTone = 0.60f;   // 0..1
    float modMix = 0.0f;     // 0..1

    // 3. 3-Mode Compressor
    int compMode = 0;        // 0=Off, 1=Fast, 2=Mid, 3=Slow
    float compThreshold = 0.5f; // 0..1 (-36..0 dB)
    float compRatio = 0.4f;     // 0..1 (1:1 .. 12:1)
    float compGain = 0.3f;      // 0..1 (0..+18 dB)

    // 4. Stereo Tempo Delay
    int delayMode = 0;       // 0=Off, 1=Mono, 2=Stereo, 3=PingPong, 4=Cross
    int delaySyncL = 7;      // tempo sync index
    int delaySyncR = 9;      // tempo sync index
    float delayFeedback = 0.35f;
    float delayLowCut = 0.15f;
    float delayHighCut = 0.75f;
    float delayMix = 0.0f;

    // 5. 4-Mode Stereo Reverb
    int revMode = 0;         // 0=Off, 1=SmallRoom, 2=MidHall, 3=BigHall, 4=Plate
    float revSize = 0.65f;
    float revDamp = 0.40f;
    float revLowCut = 0.15f;
    float revHighCut = 0.80f;
    float revMix = 0.0f;

    // 6. 7-Band Graphic EQ + 30-Curve Cabinet Simulator
    int eqMode = 0;          // 0=Off, 1..12 (Wide 1, Wide 2, Wide 3, Half 1, Half 2, Formant, Vintage, Presence, BassTilt, Air, Studio, High)
    std::array<float, kNumEqBands> eqBands{{0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f}}; // 0..1 -> -12..+12 dB
    int cabSim = 0;          // 0=Off, 1..30 = 30 stereo cabinet/amp curves
};

struct ArpParams {
    bool enabled = false;
    int mode = 0;            // 0=Up, 1=Down, 2=UpDown, 3=Random, 4=Chord
    int octaves = 1;         // 1..4
    int sync = 4;            // 0=1/4, 1=1/8, 2=1/8D, 3=1/8T, 4=1/16, 5=1/16D, 6=1/16T, 7=1/32
    float gate = 0.65f;      // 0.05..1.0
    float swing = 0.0f;      // 0.0..0.6
};

struct ZetaPatch {
    char name[24] = "Init Zeta Saw";
    std::array<OscParams, kNumOscs> oscs{};
    std::array<FilterParams, kNumFilters> filters{};
    int filterRouting = 0;   // 0 = Parallel, 1 = Serial/Dual
    std::array<EgParams, kNumEgs> egs{};
    std::array<LfoParams, kNumLfos> lfos{};
    std::array<ModRow, kNumModRows> modRows{};
    FxParams fx{};
    ArpParams arp{};

    int polyMode = 0;        // 0=Poly, 1=Mono, 2=Legato
    int maxVoices = 16;      // 1..32
    float glideTime = 0.0f;  // 0..1
    int bendUp = 2;          // 0..24 st
    int bendDown = 2;        // 0..24 st
    float xyX = 0.5f;        // 0..1
    float xyY = 0.5f;        // 0..1
    float mainLevel = 0.80f; // 0..1

    // Preserves raw 588-float 'z3ta' binary array for lossless round-trip of unmapped legacy fields.
    bool hasRawFxb = false;
    std::array<float, kFxbNumFloats> rawFloats{};

    static ZetaPatch makeInit();
    static ZetaPatch makeEmptySlot();
    static ZetaPatch fromFxbFloats(const float* f588, const char* patchName24);
    void toFxbFloats(float* out588) const noexcept;
};

const char* waveformName(int waveIdx) noexcept;
const char* shaperName(int shaperIdx) noexcept;
const char* oscModeName(int modeIdx) noexcept;
const char* oscGroupName(int groupIdx) noexcept;
const char* filterTypeName(int typeIdx) noexcept;
const char* modSourceName(int srcIdx) noexcept;
const char* modCurveName(int curveIdx) noexcept;
const char* modControlName(int ctrlIdx) noexcept;
const char* modDestName(int dstIdx) noexcept;
const char* eqModeName(int modeIdx) noexcept;
const char* cabSimName(int simIdx) noexcept;
float syncDivToBeats(int syncIdx) noexcept;

} // namespace zeta
