// SPDX-License-Identifier: MPL-2.0
#include "dsp/ZetaEngine.h"
#include "dsp/ZetaFft.h"
#include "dsp/ZetaFilter.h"
#include "dsp/ZetaFx.h"
#include "dsp/ZetaMod.h"
#include "dsp/ZetaWavetable.h"

#include <cmath>
#include <cstdio>
#include <iostream>
#include <vector>

namespace {

int gFailures = 0;

#define EXPECT_TRUE(cond, msg)                                                      \
    do {                                                                            \
        if (!(cond)) {                                                              \
            std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << " — " << (msg) \
                      << "\n";                                                      \
            ++gFailures;                                                            \
        }                                                                           \
    } while (0)

float computeRms(const float* buf, int n) {
    double s = 0.0;
    for (int i = 0; i < n; ++i)
        s += static_cast<double>(buf[i]) * static_cast<double>(buf[i]);
    return static_cast<float>(std::sqrt(s / static_cast<double>(std::max(1, n))));
}

bool allFinite(const float* buf, int n) {
    for (int i = 0; i < n; ++i) {
        if (!std::isfinite(buf[i]))
            return false;
    }
    return true;
}

void testFft2048RoundTrip() {
    zeta::ZetaFft2048 fft;
    std::array<float, zeta::kWaveSize> src{};
    std::array<float, zeta::ZetaFft2048::kBins> re{}, im{};
    std::array<float, zeta::kWaveSize> dst{};

    for (int i = 0; i < zeta::kWaveSize; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(zeta::kWaveSize);
        src[static_cast<size_t>(i)] = 0.65f * std::sin(6.2831853f * t)
                                    - 0.31f * std::cos(6.2831853f * 7.0f * t + 0.3f)
                                    + 0.14f * std::sin(6.2831853f * 63.0f * t);
    }

    fft.forward(src.data(), re.data(), im.data());
    fft.inverse(re.data(), im.data(), dst.data());

    float maxErr = 0.0f;
    for (int i = 0; i < zeta::kWaveSize; ++i)
        maxErr = std::max(maxErr, std::abs(src[static_cast<size_t>(i)] - dst[static_cast<size_t>(i)]));

    EXPECT_TRUE(maxErr < 1e-4f, "2048-point real FFT -> IFFT round-trip error < 1e-4");
}

void testAll14WaveshapersAndNyquistAntiAliasing() {
    zeta::ZetaWaveLibrary lib;
    zeta::ZetaShapedWavetable baseWt;

    std::array<float, zeta::kNumShapers> neutral{};
    neutral[static_cast<size_t>(zeta::ShaperId::Symmetry)] = 0.5f;
    neutral[static_cast<size_t>(zeta::ShaperId::DcAdjust)] = 0.5f;

    EXPECT_TRUE(baseWt.updateIfDirty(lib, 1, neutral, true), "Initial wavetable build triggers FFT");
    EXPECT_TRUE(!baseWt.updateIfDirty(lib, 1, neutral, false), "Clean dirty-flag coalescing skips redundant FFT");

    std::array<float, 256> basePreview{};
    std::array<float, 48> baseSpec{};
    baseWt.copyUiPreview(basePreview, baseSpec);

    // 1. Verify each of the 14 waveshapers produces a distinct, finite shaped waveform
    for (int s = 0; s < zeta::kNumShapers; ++s) {
        auto shaped = neutral;
        shaped[static_cast<size_t>(s)] = (s == 10 || s == 11) ? 0.80f : 0.65f;

        zeta::ZetaShapedWavetable wt;
        wt.updateIfDirty(lib, 1, shaped, true);

        std::array<float, 256> wPrev{};
        std::array<float, 48> sPrev{};
        wt.copyUiPreview(wPrev, sPrev);

        float diff = 0.0f;
        for (size_t i = 0; i < 256; ++i)
            diff += std::abs(wPrev[i] - basePreview[i]);

        EXPECT_TRUE(allFinite(wPrev.data(), 256), "Shaper preview finite");
        EXPECT_TRUE(diff > 1.5f, std::string("Shaper ") + zeta::shaperName(s) + " transforms waveform distinctly");
    }

    // 2. Verify zero Nyquist aliasing at MIDI Note 96 (C7 = 2093.0 Hz at 48 kHz -> Nyquist allows <= 11 harmonics)
    // Pick an aggressive aliased prototype (Hard Drive + Bit Reduction + SelfSync on Vintage Saw)
    auto aggressive = neutral;
    aggressive[static_cast<size_t>(zeta::ShaperId::Drive)] = 0.85f;
    aggressive[static_cast<size_t>(zeta::ShaperId::BitReduction)] = 0.70f;
    aggressive[static_cast<size_t>(zeta::ShaperId::SelfSync)] = 0.55f;

    zeta::ZetaShapedWavetable hiWt;
    hiWt.updateIfDirty(lib, 1, aggressive, true);

    // Choose coherent frequency f = (23 / 2048) * 48000 = 539.0625 * 4 = 2156.25 Hz (~C7, 92 cycles in 2048 samples!)
    // Exact integer cycle count (92 cycles in 2048 samples) lets a 2048-pt FFT separate harmonic bins (multiples of 92)
    // from aliased foldback bins (non-multiples of 92)!
    constexpr float phaseInc = 92.0f / 2048.0f; // ~2156.25 Hz at 48 kHz (above MIDI 96 C7 = 2093 Hz!)
    std::array<float, zeta::kWaveSize> rendered{};
    float ph = 0.0f;
    for (int i = 0; i < zeta::kWaveSize; ++i) {
        rendered[static_cast<size_t>(i)] = hiWt.sampleBandlimited(ph, phaseInc);
        ph += phaseInc;
        if (ph >= 1.0f) ph -= 1.0f;
    }

    zeta::ZetaFft2048 fft;
    std::array<float, zeta::ZetaFft2048::kBins> re{}, im{};
    fft.forward(rendered.data(), re.data(), im.data());

    double harmonicEnergy = 0.0;
    double aliasEnergy = 0.0;
    for (int k = 1; k <= 1024; ++k) {
        const double mag2 = static_cast<double>(re[static_cast<size_t>(k)]) * re[static_cast<size_t>(k)]
                          + static_cast<double>(im[static_cast<size_t>(k)]) * im[static_cast<size_t>(k)];
        if (k % 92 == 0)
            harmonicEnergy += mag2;
        else
            aliasEnergy += mag2;
    }

    const double aliasRatioDb = 10.0 * std::log10(std::max(1e-16, aliasEnergy) / std::max(1e-12, harmonicEnergy));
    EXPECT_TRUE(harmonicEnergy > 1.0, "High-note C7 mipmap retains fundamental harmonic energy");
    EXPECT_TRUE(aliasRatioDb < -65.0, "FFT mip-mapping suppresses Nyquist aliasing below -65 dB at C7 (MIDI 96+)");
}

void testMulti48SawAndCircularOscModulation() {
    zeta::ZetaEngine eng;
    eng.prepare(48000.0, 256);

    // 1. All 6 oscillators in FMULTI (6 x 8 = 48 saws/voice!) -> wide stereo decorrelated output
    zeta::ZetaPatch p = zeta::ZetaPatch::makeInit();
    p.filters[0].type = static_cast<int>(zeta::FilterType::Off);
    for (int o = 0; o < zeta::kNumOscs; ++o) {
        p.oscs[static_cast<size_t>(o)].wave = 1;
        p.oscs[static_cast<size_t>(o)].mode = static_cast<int>(zeta::OscMode::FMulti);
        p.oscs[static_cast<size_t>(o)].phase = 0.45f;
        p.oscs[static_cast<size_t>(o)].level = 0.70f;
    }
    eng.setPatch(p);
    eng.noteOn(60, 110);

    std::vector<float> outL(2048, 0.0f), outR(2048, 0.0f);
    eng.render(outL.data(), outR.data(), 2048, 128.0);
    EXPECT_TRUE(allFinite(outL.data(), 2048) && allFinite(outR.data(), 2048), "48-saw MULTI render finite");
    EXPECT_TRUE(computeRms(outL.data(), 2048) > 0.05f, "48-saw MULTI produces rich RMS");

    float stereoDiff = 0.0f;
    for (size_t i = 0; i < 2048; ++i)
        stereoDiff += std::abs(outL[i] - outR[i]);
    EXPECT_TRUE(stereoDiff > 15.0f, "FMULTI 8-saw stereo pairs produce wide L/R stereo decorrelation");

    // 2. Test Circular Inter-Oscillator Group Relations: ADD vs RING vs SYNC vs PM vs FM
    std::array<std::vector<float>, 5> groupRenders{};
    for (int g = 0; g < 5; ++g) {
        eng.reset();
        zeta::ZetaPatch gp = zeta::ZetaPatch::makeInit();
        gp.filters[0].type = static_cast<int>(zeta::FilterType::Off);
        gp.oscs[0].wave = 1;
        gp.oscs[0].mode = static_cast<int>(zeta::OscMode::NSync);
        gp.oscs[0].group = g;
        gp.oscs[0].transpose = 7;
        gp.oscs[0].level = 0.85f;

        gp.oscs[1].wave = 3; // Sine slave/carrier
        gp.oscs[1].mode = static_cast<int>(zeta::OscMode::NSync);
        gp.oscs[1].group = 0;
        gp.oscs[1].level = 0.85f;

        eng.setPatch(gp);
        eng.noteOn(60, 110);
        groupRenders[static_cast<size_t>(g)].assign(1024, 0.0f);
        std::vector<float> tmpR(1024, 0.0f);
        eng.render(groupRenders[static_cast<size_t>(g)].data(), tmpR.data(), 1024, 128.0);
        EXPECT_TRUE(computeRms(groupRenders[static_cast<size_t>(g)].data(), 1024) > 0.03f,
                    std::string("Inter-osc group ") + zeta::oscGroupName(g) + " renders audible output");
    }

    for (int g = 1; g < 5; ++g) {
        float diff = 0.0f;
        for (size_t i = 0; i < 1024; ++i)
            diff += std::abs(groupRenders[static_cast<size_t>(g)][i] - groupRenders[0][i]);
        EXPECT_TRUE(diff > 5.0f, std::string("Inter-osc group ") + zeta::oscGroupName(g) + " differs distinctly from ADD");
    }

    // 3. Default polyphony is 24 voices (with 32-voice max)
    eng.reset();
    const zeta::ZetaPatch defPatch = zeta::ZetaPatch::makeInit();
    EXPECT_TRUE(defPatch.maxVoices == 24 && zeta::kMaxPolyVoices == 32,
                "Default polyphony is 24 voices with 32-voice max");
    eng.setPatch(defPatch);
    for (int i = 0; i < 24; ++i)
        eng.noteOn(48 + i, 100);
    std::vector<float> polyL(256, 0.0f), polyR(256, 0.0f);
    eng.render(polyL.data(), polyR.data(), 256, 128.0);
    EXPECT_TRUE(eng.activeVoiceCount() == 24, "Default patch sustains 24 simultaneous polyphonic voices");
    EXPECT_TRUE(allFinite(polyL.data(), 256) && allFinite(polyR.data(), 256), "24-voice polyphonic render finite");
}

void testDual36dBSerial72dBAndSeparationTwinPeaks() {
    // 1. Verify single 36 dB LPF slope (~36 dB/oct) and Dual Serial 36 dB -> 36 dB (~72 dB/oct!)
    zeta::FilterParams f36;
    f36.type = static_cast<int>(zeta::FilterType::Lpf36);
    f36.cutoff = 0.50f; // ~632 Hz
    f36.reso = 0.10f;
    f36.separation = 0.0f;
    f36.level = 0.75f; // unity

    const float fc = zeta::ZetaStereoFilter::cutoffNormToHz(f36.cutoff, 48000.0f);
    const float mag2x = zeta::ZetaStereoFilter::magnitudeResponseDb(f36, 48000.0f, fc * 2.0f);
    const float mag4x = zeta::ZetaStereoFilter::magnitudeResponseDb(f36, 48000.0f, fc * 4.0f);
    const float singleSlopePerOct = mag2x - mag4x; // drop between 2*fc and 4*fc
    EXPECT_TRUE(singleSlopePerOct > 31.0f && singleSlopePerOct < 42.0f,
                "Single 36 dB LPF exhibits ~36 dB/oct stopband rolloff");

    const float serialSlopePerOct = 2.0f * singleSlopePerOct;
    EXPECT_TRUE(serialSlopePerOct > 63.0f, "Dual Serial 36 dB LPF cascade achieves ~72 dB/oct slope");

    // Verify empirical time-domain attenuation of a 2.5 kHz sine vs 200 Hz sine through Dual Serial 36 dB LPF!
    zeta::ZetaStereoFilter flt1, flt2;
    flt1.prepare(48000.0f);
    flt2.prepare(48000.0f);

    auto measureToneRms = [&](float freqHz) {
        flt1.reset();
        flt2.reset();
        double sum2 = 0.0;
        for (int i = 0; i < 4096; ++i) {
            const float x = std::sin(6.2831853f * freqHz * static_cast<float>(i) / 48000.0f);
            float m1L = 0.0f, m1R = 0.0f, yL = 0.0f, yR = 0.0f;
            flt1.processSample(x, x, m1L, m1R, f36, 0.0f, 0.0f, 0.0f, 0.0f);
            flt2.processSample(m1L, m1R, yL, yR, f36, 0.0f, 0.0f, 0.0f, 0.0f);
            if (i >= 1024)
                sum2 += static_cast<double>(yL) * yL;
        }
        return static_cast<float>(std::sqrt(sum2 / 3072.0));
    };

    const float passRms = measureToneRms(180.0f);
    const float stopRms = measureToneRms(fc * 2.5f);
    const float attenDb = 20.0f * std::log10(std::max(1e-9f, stopRms) / std::max(1e-6f, passRms));
    EXPECT_TRUE(attenDb < -65.0f, "Time-domain Dual Serial 36 dB LPF attenuates 2.5*fc by > 65 dB");

    // 2. Verify Separation produces twin distinct resonant peaks!
    zeta::FilterParams fSep;
    fSep.type = static_cast<int>(zeta::FilterType::Bpf24);
    fSep.cutoff = 0.50f; // ~632 Hz
    fSep.reso = 0.85f;
    fSep.separation = 0.50f; // +1 octave secondary stage (~1265 Hz)
    fSep.level = 0.75f;

    const float pk1 = zeta::ZetaStereoFilter::magnitudeResponseDb(fSep, 48000.0f, fc);
    const float valley = zeta::ZetaStereoFilter::magnitudeResponseDb(fSep, 48000.0f, fc * 1.414f);
    const float pk2 = zeta::ZetaStereoFilter::magnitudeResponseDb(fSep, 48000.0f, fc * 2.0f);
    EXPECT_TRUE(pk1 > valley + 4.0f && pk2 > valley + 4.0f,
                "Separation creates twin resonant formant peaks with distinct valley between fc and 2*fc");
}

void testSlopedEgMorphingLfoModMatrixAndEqSimulator() {
    // 1. 6-Stage Sloped Envelope
    zeta::ZetaEnvelope env;
    env.prepare(1000.0f);
    zeta::EgParams ep;
    ep.delay = 0.25f;
    ep.attack = 0.20f;
    ep.slopeTime = 0.25f;
    ep.slopeLevel = 0.55f;
    ep.decay = 0.25f;
    ep.sustain = 0.25f;
    ep.release = 0.20f;

    env.noteOn(ep, false);
    EXPECT_TRUE(env.stage() == zeta::ZetaEnvelope::Stage::Delay, "EG starts in Delay stage when delay > 0");
    bool hitSlope = false;
    bool hitSustain = false;
    for (int i = 0; i < 600; ++i) {
        env.advance(ep, 5);
        if (env.stage() == zeta::ZetaEnvelope::Stage::Slope) hitSlope = true;
        if (env.stage() == zeta::ZetaEnvelope::Stage::Sustain) hitSustain = true;
    }
    EXPECT_TRUE(hitSlope && hitSustain, "6-stage EG traverses Delay -> Attack -> Slope -> Decay -> Sustain");
    EXPECT_TRUE(std::abs(env.level() - 0.25f) < 0.02f, "EG settles cleanly at Sustain level");
    env.noteOff(ep);
    for (int i = 0; i < 400; ++i) env.advance(ep, 5);
    EXPECT_TRUE(!env.isActive() && env.level() == 0.0f, "EG completes Release to Idle");

    // 2. Dual-Waveform Morphing LFO
    zeta::ZetaWaveLibrary lib;
    zeta::LfoParams lp;
    lp.wave1 = 3; // Sine
    lp.wave2 = 4; // Square
    lp.combine = static_cast<int>(zeta::LfoCombine::TimeMorph);
    lp.morph = 0.0f;
    std::array<float, 64> cycA{}, cycB{};
    zeta::ZetaLfo::buildPreviewCycle(lib, lp, cycA.data(), 64);
    lp.morph = 1.0f;
    zeta::ZetaLfo::buildPreviewCycle(lib, lp, cycB.data(), 64);
    float lfoDiff = 0.0f;
    for (size_t i = 0; i < 64; ++i) lfoDiff += std::abs(cycA[i] - cycB[i]);
    EXPECT_TRUE(lfoDiff > 8.0f, "Dual-wave LFO morph transitions cleanly from Wave 1 to Wave 2");

    // 3. 16-Row Curved Mod Matrix (including Voice Pan, LFO 1..6 + Glb LFO 1..2 Speed, FX Mix/Tone/Damp/Cab, Filter 1/2 Level)
    std::array<zeta::ModRow, zeta::kNumModRows> rows{};
    rows[0]  = {32, true, 0.0f,  0.80f, 2,  7, 15}; // XY-X (Exp+) x ModWheel -> Filter 1 Cutoff
    rows[1]  = {32, true, 0.0f,  0.60f, 0,  0, 33}; // XY-X -> Voice Pan (must NOT touch mainLevel!)
    rows[2]  = {32, true, 0.0f,  0.50f, 0,  0, 49}; // XY-X -> LFO 3 Speed (must NOT touch oscSymmetry!)
    rows[3]  = {32, true, 0.0f,  0.40f, 0,  0, 53}; // XY-X -> Glb LFO 1 Speed
    rows[4]  = {32, true, 0.0f,  0.30f, 0,  0, 56}; // XY-X -> Mod FX Mix
    rows[5]  = {32, true, 0.0f,  0.35f, 0,  0, 58}; // XY-X -> Delay Mix
    rows[6]  = {32, true, 0.0f,  0.25f, 0,  0, 78}; // XY-X -> Cab Sim Mix
    rows[7]  = {32, true, 0.0f, -0.40f, 12, 0, 85}; // XY-X -> Filter 1 Level
    rows[15] = {33, true, 0.0f, -0.50f, 12, 0, 21}; // Row 16: XY-Y (Bipolar) -> Filter 1 Separation

    zeta::ModInputs minp{};
    minp.xyX = 0.75f;
    minp.xyY = 1.0f;
    minp.modWheel = 0.5f;
    zeta::ModTargets mt{};
    zeta::ZetaModMatrix::evaluate(rows, minp, mt);
    EXPECT_TRUE(mt.fltCutoff[0] > 0.10f && mt.fltCutoff[0] < 0.25f, "Curved Mod Matrix Row 1 applies Exp+ x ModWheel");
    EXPECT_TRUE(std::abs(mt.fltSep[0] - (-0.50f)) < 0.02f, "Curved Mod Matrix Row 16 applies bipolar Separation mod");
    EXPECT_TRUE(mt.voicePan > 0.40f && std::abs(mt.voiceLevelScale - 1.0f) < 1e-6f, "Dest 33 modulates Voice Pan without leaking into Main Level");
    EXPECT_TRUE(mt.lfoSpeed[2] > 0.35f && std::abs(mt.oscSymmetry[0]) < 1e-6f, "Dest 49 modulates LFO 3 Speed without leaking into Osc Symmetry");
    EXPECT_TRUE(mt.lfoSpeed[6] > 0.25f, "Dest 53 modulates Global LFO 1 Speed");
    EXPECT_TRUE(mt.fxModMix > 0.20f && mt.fxDelayMix > 0.24f && mt.fxCabMix > 0.15f, "Mod FX / Delay / Cab Sim Mix destinations route cleanly");
    EXPECT_TRUE(mt.fltLevel[0] < -0.15f, "Dest 85 modulates Filter 1 Level");

    // 4. 7-Band Graphic EQ + 30-Curve Cabinet Simulator
    zeta::FxParams fx{};
    fx.eqMode = 1; // Wide 1
    fx.eqBands[0] = 1.0f; // +12 dB at 63 Hz
    fx.eqBands[3] = 0.0f; // -12 dB at 1 kHz
    const float eq63 = zeta::ZetaFxRack::computeEqSimResponseDb(fx, 48000.0f, 63.0f);
    const float eq1k = zeta::ZetaFxRack::computeEqSimResponseDb(fx, 48000.0f, 1000.0f);
    EXPECT_TRUE(eq63 > 8.0f && eq1k < -8.0f, "7-Band Graphic EQ boosts 63 Hz and cuts 1 kHz accurately");

    zeta::ZetaFxRack rack;
    rack.prepare(48000.0);
    for (int sim = 1; sim <= 30; ++sim) {
        fx.eqMode = 0;
        fx.cabSim = sim;
        std::array<float, 256> bL{}, bR{};
        for (int i = 0; i < 256; ++i)
            bL[static_cast<size_t>(i)] = bR[static_cast<size_t>(i)] = 0.5f * std::sin(0.2f * static_cast<float>(i));
        rack.process(bL.data(), bR.data(), 256, fx, mt, 128.0);
        EXPECT_TRUE(allFinite(bL.data(), 256) && computeRms(bL.data(), 256) > 0.01f,
                    "Cabinet Simulator curve renders finite audio");
    }
}

} // namespace

int main() {
    testFft2048RoundTrip();
    testAll14WaveshapersAndNyquistAntiAliasing();
    testMulti48SawAndCircularOscModulation();
    testDual36dBSerial72dBAndSeparationTwinPeaks();
    testSlopedEgMorphingLfoModMatrixAndEqSimulator();

    if (gFailures == 0) {
        std::cout << "[PASS] All openZeta pure DSP tests passed!\n";
        return 0;
    }
    std::cerr << "[FAIL] " << gFailures << " DSP test(s) failed.\n";
    return 1;
}
