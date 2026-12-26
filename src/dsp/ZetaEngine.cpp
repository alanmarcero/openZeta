// SPDX-License-Identifier: MPL-2.0
#include "dsp/ZetaEngine.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace zeta {

namespace {

// 8-saw stereo MULTI detune offsets in cents (4 balanced L/R pairs)
constexpr float kMultiDetuneCents[kMultiSubOscs] = {
    -23.5f, +23.5f,
    -15.2f, +15.2f,
     -8.1f,  +8.1f,
     -2.7f,  +2.7f
};

// Staggered key-sync initial phases so SMULTI punches cleanly without an ugly 8x Dirac spike
constexpr float kMultiSyncPhases[kMultiSubOscs] = {
    0.00f, 0.13f, 0.29f, 0.43f, 0.59f, 0.71f, 0.83f, 0.93f
};

constexpr float kMultiPanOffsets[kMultiSubOscs] = {
    -0.88f, +0.88f, -0.62f, +0.62f, -0.36f, +0.36f, -0.14f, +0.14f
};

} // namespace

ZetaEngine::ZetaEngine()
    : voices_(std::make_unique<std::array<Voice, kMaxPolyVoices>>()) {
    patch_ = ZetaPatch::makeInit();
    unisonParams_.enabled = false;
    unisonParams_.model = 1; // Analog 60% default
    unisonParams_.voices = 4;
    unisonParams_.detuneCents = 14.0f;
    unisonParams_.spread = 0.75f;
    unisonParams_.body = 1.0f;
    unisonParams_.vintage = 1.0f;
    refreshOscTables(nullptr);
}

void ZetaEngine::prepare(double sampleRate, int /*maxBlockSize*/) noexcept {
    sr_ = (std::isfinite(sampleRate) && sampleRate >= 8000.0) ? static_cast<float>(sampleRate) : 48000.0f;
    invSr_ = 1.0f / sr_;

    for (auto& v : *voices_) {
        for (auto& f : v.filters) f.prepare(sr_);
        for (auto& e : v.egs) e.prepare(sr_);
        for (auto& l : v.lfos) l.prepare(sr_);
    }
    for (auto& gl : globalLfos_)
        gl.prepare(sr_);

    arp_.prepare(sampleRate);
    analogUnison_.prepare(sampleRate);
    fxRack_.prepare(sampleRate);
    reset();
}

void ZetaEngine::reset() noexcept {
    for (int vi = 0; vi < kMaxPolyVoices; ++vi) {
        auto& v = (*voices_)[static_cast<size_t>(vi)];
        v.active = false;
        v.keyDown = false;
        v.sustained = false;
        v.prevOsc6Sample = 0.0f;
        v.prevOsc6Wrapped = false;
        v.prevAmpEnv = 0.0f;
        v.curAmpEnv = 0.0f;
        for (int o = 0; o < kNumOscs; ++o) {
            for (int s = 0; s < kMultiSubOscs; ++s) {
                rng_ = rng_ * 1664525u + 1013904223u;
                v.phases[static_cast<size_t>(o)][static_cast<size_t>(s)] =
                    static_cast<float>(rng_ >> 8) * (1.0f / 16777216.0f);
            }
        }
        for (auto& f : v.filters) f.reset();
        for (auto& e : v.egs) e.reset();
        for (int l = 0; l < kNumLocalLfos; ++l)
            v.lfos[static_cast<size_t>(l)].reset(0.17f * static_cast<float>(l));
    }
    for (int g = 0; g < kNumGlobalLfos; ++g)
        globalLfos_[static_cast<size_t>(g)].reset(0.25f * static_cast<float>(g));
    globalLfoSpeedMod_.fill(0.0f);

    arp_.reset();
    analogUnison_.reset();
    fxRack_.reset();
    sustainDown_ = false;
    hasLastMonoNote_ = false;
    lastActiveVoices_ = 0;
}

void ZetaEngine::setPatch(const ZetaPatch& patch) noexcept {
    patch_ = patch;
    if (!patch_.arp.enabled && prevArpEnabled_) {
        arp_.releaseActive([this](int n) { triggerVoiceNoteOff(n, 64); });
        arp_.reset();
    }
    prevArpEnabled_ = patch_.arp.enabled;
    refreshOscTables(nullptr);
}

void ZetaEngine::loadUserWave(int slot0to5, const float* samples, int numSamples) noexcept {
    waveLib_.setUserWave(slot0to5, samples, numSamples);
    for (int o = 0; o < kNumOscs; ++o) {
        if (patch_.oscs[static_cast<size_t>(o)].wave == kNumFactoryWaves + slot0to5) {
            oscTables_[static_cast<size_t>(o)].updateIfDirty(
                waveLib_, patch_.oscs[static_cast<size_t>(o)].wave,
                patch_.oscs[static_cast<size_t>(o)].shapers, true);
        }
    }
}

void ZetaEngine::copyOscPreview(int oscIdx,
                                std::array<float, ZetaShapedWavetable::kPreviewPoints>& outWave,
                                std::array<float, ZetaShapedWavetable::kSpectrumBars>& outSpec) noexcept {
    const int idx = std::clamp(oscIdx, 0, kNumOscs - 1);
    oscTables_[static_cast<size_t>(idx)].updateIfDirty(
        waveLib_, patch_.oscs[static_cast<size_t>(idx)].wave,
        patch_.oscs[static_cast<size_t>(idx)].shapers, false);
    oscTables_[static_cast<size_t>(idx)].copyUiPreview(outWave, outSpec);
}

void ZetaEngine::refreshOscTables(const ModTargets* activeMod) noexcept {
    for (int o = 0; o < kNumOscs; ++o) {
        const auto& op = patch_.oscs[static_cast<size_t>(o)];
        auto effShapers = op.shapers;
        if (activeMod != nullptr) {
            const size_t oi = static_cast<size_t>(o);
            effShapers[static_cast<size_t>(ShaperId::Symmetry)] =
                std::clamp(effShapers[static_cast<size_t>(ShaperId::Symmetry)] + activeMod->oscSymmetry[oi], 0.02f, 0.98f);
            effShapers[static_cast<size_t>(ShaperId::Warp)] =
                std::clamp(effShapers[static_cast<size_t>(ShaperId::Warp)] + activeMod->oscWarp[oi], 0.0f, 1.0f);
            effShapers[static_cast<size_t>(ShaperId::SelfSync)] =
                std::clamp(effShapers[static_cast<size_t>(ShaperId::SelfSync)] + activeMod->oscSelfSync[oi], 0.0f, 1.0f);
            effShapers[static_cast<size_t>(ShaperId::Drive)] =
                std::clamp(effShapers[static_cast<size_t>(ShaperId::Drive)] + activeMod->oscDrive[oi], 0.0f, 1.0f);
            effShapers[static_cast<size_t>(ShaperId::Lpf)] =
                std::clamp(effShapers[static_cast<size_t>(ShaperId::Lpf)] + activeMod->oscLpf[oi], 0.0f, 1.0f);
        }
        oscTables_[static_cast<size_t>(o)].updateIfDirty(waveLib_, op.wave, effShapers, false);
    }
}

void ZetaEngine::noteOn(int midiNote, int velocity) noexcept {
    if (midiNote < 0 || midiNote > 127)
        return;
    if (velocity <= 0) {
        noteOff(midiNote, 64);
        return;
    }
    if (patch_.arp.enabled) {
        arp_.noteOn(midiNote, velocity);
        return;
    }
    triggerVoiceNoteOn(midiNote, velocity);
}

void ZetaEngine::noteOff(int midiNote, int releaseVelocity) noexcept {
    if (midiNote < 0 || midiNote > 127)
        return;
    if (patch_.arp.enabled) {
        arp_.noteOff(midiNote);
        return;
    }
    triggerVoiceNoteOff(midiNote, releaseVelocity);
}

void ZetaEngine::setSustainPedal(bool down) noexcept {
    if (sustainDown_ == down)
        return;
    sustainDown_ = down;
    if (!sustainDown_) {
        for (auto& v : *voices_) {
            if (v.active && v.sustained && !v.keyDown) {
                v.sustained = false;
                for (int e = 0; e < kNumEgs; ++e)
                    v.egs[static_cast<size_t>(e)].noteOff(patch_.egs[static_cast<size_t>(e)]);
            }
        }
    }
}

void ZetaEngine::setPitchBend(float normBipolar) noexcept {
    pitchBend_ = std::clamp(normBipolar, -1.0f, 1.0f);
}

void ZetaEngine::setModWheel(float norm01) noexcept {
    modWheel_ = std::clamp(norm01, 0.0f, 1.0f);
}

void ZetaEngine::setAftertouch(float norm01) noexcept {
    aftertouch_ = std::clamp(norm01, 0.0f, 1.0f);
}

void ZetaEngine::setBreath(float norm01) noexcept {
    breath_ = std::clamp(norm01, 0.0f, 1.0f);
}

void ZetaEngine::setExpression(float norm01) noexcept {
    expression_ = std::clamp(norm01, 0.0f, 1.0f);
}

void ZetaEngine::allNotesOff() noexcept {
    sustainDown_ = false;
    arp_.reset();
    for (auto& v : *voices_) {
        if (v.active) {
            v.keyDown = false;
            v.sustained = false;
            for (int e = 0; e < kNumEgs; ++e)
                v.egs[static_cast<size_t>(e)].noteOff(patch_.egs[static_cast<size_t>(e)]);
        }
    }
}

void ZetaEngine::allSoundOff() noexcept {
    sustainDown_ = false;
    arp_.reset();
    for (auto& v : *voices_) {
        v.active = false;
        v.keyDown = false;
        v.sustained = false;
        for (auto& f : v.filters) f.reset();
        for (auto& e : v.egs) e.forceKill();
    }
    analogUnison_.reset();
    fxRack_.reset();
    lastActiveVoices_ = 0;
}

int ZetaEngine::allocateVoice(int midiNote) noexcept {
    auto& voices = *voices_;
    const int limit = (patch_.polyMode != static_cast<int>(VoicePolyMode::Poly))
        ? 1
        : std::clamp(patch_.maxVoices, 1, kMaxPolyVoices);

    if (limit == 1)
        return 0;

    // 1. Re-use same note if already playing (prevents stacked phase cancellation on fast repeats)
    for (int i = 0; i < limit; ++i) {
        if (voices[static_cast<size_t>(i)].active && voices[static_cast<size_t>(i)].midiNote == midiNote)
            return i;
    }

    // 2. Free idle voice
    for (int i = 0; i < limit; ++i) {
        if (!voices[static_cast<size_t>(i)].active)
            return i;
    }

    // 3. Steal quietest releasing voice first, otherwise oldest voice
    int bestRelease = -1;
    float lowestLvl = 2.0f;
    int oldestIdx = 0;
    uint64_t oldestAge = UINT64_MAX;

    for (int i = 0; i < limit; ++i) {
        const auto& v = voices[static_cast<size_t>(i)];
        if (!v.keyDown && !v.sustained) {
            const float lvl = v.egs[kEgAmpIdx].level();
            if (lvl < lowestLvl) {
                lowestLvl = lvl;
                bestRelease = i;
            }
        }
        if (v.age < oldestAge) {
            oldestAge = v.age;
            oldestIdx = i;
        }
    }

    return (bestRelease >= 0) ? bestRelease : oldestIdx;
}

void ZetaEngine::triggerVoiceNoteOn(int midiNote, int velocity) noexcept {
    const int vIdx = allocateVoice(midiNote);
    auto& v = (*voices_)[static_cast<size_t>(vIdx)];

    const bool wasActive = v.active && v.egs[kEgAmpIdx].isActive();
    const bool isLegato = (patch_.polyMode == static_cast<int>(VoicePolyMode::Legato)) && wasActive && v.keyDown;

    v.active = true;
    v.keyDown = true;
    v.sustained = false;
    v.midiNote = midiNote;
    v.targetNote = static_cast<float>(midiNote);
    if (patch_.glideTime > 0.005f && hasLastMonoNote_)
        v.currentNote = isLegato ? v.currentNote : lastMonoNote_;
    else
        v.currentNote = v.targetNote;

    lastMonoNote_ = v.targetNote;
    hasLastMonoNote_ = true;

    v.velocity = std::clamp(static_cast<float>(velocity) / 127.0f, 0.01f, 1.0f);
    v.age = ++voiceCounter_;
    altToggle_ = -altToggle_;
    v.altFlip = altToggle_;
    rng_ = rng_ * 1664525u + 1013904223u;
    v.voiceRandom = static_cast<float>(rng_ >> 8) * (2.0f / 16777216.0f) - 1.0f;

    if (!isLegato) {
        if (!wasActive) {
            v.prevAmpEnv = 0.0f;
            v.curAmpEnv = 0.0f;
            for (auto& f : v.filters)
                f.reset();
        }
        for (int o = 0; o < kNumOscs; ++o) {
            const auto& op = patch_.oscs[static_cast<size_t>(o)];
            const auto mode = static_cast<OscMode>(std::clamp(op.mode, 0, 7));
            if (mode == OscMode::NSync || mode == OscMode::ISync || mode == OscMode::FixedSync) {
                v.phases[static_cast<size_t>(o)][0] = std::clamp(op.phase, 0.0f, 0.999f);
            } else if (mode == OscMode::SMulti) {
                for (int s = 0; s < kMultiSubOscs; ++s) {
                    const float p = kMultiSyncPhases[s] + op.phase;
                    v.phases[static_cast<size_t>(o)][static_cast<size_t>(s)] = p - std::floor(p);
                }
            }
        }
        for (int l = 0; l < kNumLocalLfos; ++l)
            v.lfos[static_cast<size_t>(l)].noteOn(patch_.lfos[static_cast<size_t>(l)]);
    }

    for (int e = 0; e < kNumEgs; ++e)
        v.egs[static_cast<size_t>(e)].noteOn(patch_.egs[static_cast<size_t>(e)], isLegato);
}

void ZetaEngine::triggerVoiceNoteOff(int midiNote, int releaseVelocity) noexcept {
    const float relVel = std::clamp(static_cast<float>(releaseVelocity) / 127.0f, 0.0f, 1.0f);
    for (auto& v : *voices_) {
        if (!v.active || v.midiNote != midiNote || !v.keyDown)
            continue;
        v.keyDown = false;
        v.releaseVel = relVel;
        if (sustainDown_) {
            v.sustained = true;
        } else {
            for (int e = 0; e < kNumEgs; ++e)
                v.egs[static_cast<size_t>(e)].noteOff(patch_.egs[static_cast<size_t>(e)]);
        }
    }
}

void ZetaEngine::render(float* outL, float* outR, int numSamples, double hostBpm) noexcept {
    if (outL == nullptr || numSamples <= 0)
        return;
    if (outR == nullptr)
        outR = outL;

    std::memset(outL, 0, sizeof(float) * static_cast<size_t>(numSamples));
    if (outR != outL)
        std::memset(outR, 0, sizeof(float) * static_cast<size_t>(numSamples));

    const double safeBpm = (std::isfinite(hostBpm) && hostBpm >= 30.0 && hostBpm <= 300.0) ? hostBpm : 128.0;
    const int voiceLimit = (patch_.polyMode != static_cast<int>(VoicePolyMode::Poly))
        ? 1
        : std::clamp(patch_.maxVoices, 1, kMaxPolyVoices);

    const float bendSemis = (pitchBend_ >= 0.0f)
        ? (pitchBend_ * static_cast<float>(patch_.bendUp))
        : (pitchBend_ * static_cast<float>(patch_.bendDown));
    const float glideCoeff = (patch_.glideTime > 0.002f)
        ? (1.0f - std::exp(-1.0f / std::max(1.0f, ZetaEnvelope::normToSeconds(patch_.glideTime, 0.003f, 2.5f) * sr_)))
        : 1.0f;

    ModTargets latestVoiceMod{};
    bool hasLatestVoice = false;
    uint64_t latestAge = 0;

    int offset = 0;
    while (offset < numSamples) {
        const int chunk = std::min(kInternalChunk, numSamples - offset);

        // 1. Advance Arpeggiator at chunk granularity
        if (patch_.arp.enabled) {
            arp_.advance(chunk, patch_.arp, safeBpm,
                         [this](int n, int vel) { triggerVoiceNoteOn(n, vel); },
                         [this](int n) { triggerVoiceNoteOff(n, 64); });
        }

        // 2. Advance Global LFOs (applying previous chunk's Glb LFO 1/2 Speed mod)
        std::array<float, kNumGlobalLfos> glfoVals{};
        for (int g = 0; g < kNumGlobalLfos; ++g) {
            glfoVals[static_cast<size_t>(g)] = globalLfos_[static_cast<size_t>(g)].advance(
                waveLib_, patch_.lfos[static_cast<size_t>(kNumLocalLfos + g)], safeBpm,
                globalLfoSpeedMod_[static_cast<size_t>(g)], chunk);
        }

        // 3. Control-rate Mod Matrix update per active voice
        int activeCount = 0;
        for (int vi = 0; vi < voiceLimit; ++vi) {
            auto& v = (*voices_)[static_cast<size_t>(vi)];
            if (!v.active)
                continue;
            if (!v.egs[kEgAmpIdx].isActive()) {
                v.active = false;
                continue;
            }
            ++activeCount;

            ModInputs minp{};
            for (int l = 0; l < kNumLocalLfos; ++l) {
                minp.lfos[static_cast<size_t>(l)] = v.lfos[static_cast<size_t>(l)].advance(
                    waveLib_, patch_.lfos[static_cast<size_t>(l)], safeBpm,
                    v.mod.lfoSpeed[static_cast<size_t>(l)], chunk);
            }
            minp.lfos[6] = glfoVals[0];
            minp.lfos[7] = glfoVals[1];

            v.prevAmpEnv = v.curAmpEnv;
            for (int e = 0; e < kNumEgs; ++e) {
                const float rawLvl = v.egs[static_cast<size_t>(e)].advance(patch_.egs[static_cast<size_t>(e)], chunk);
                if (e == kEgAmpIdx) {
                    minp.egs[e] = rawLvl * std::clamp(patch_.egs[e].amount, 0.0f, 1.0f);
                    v.curAmpEnv = minp.egs[e];
                } else if (e == kEgPitchIdx) {
                    minp.egs[e] = rawLvl * patch_.egs[e].amount;
                } else {
                    // Mod EGs scale by positive magnitude when amount != 0, or raw envelope if amount == 0
                    const float amt = patch_.egs[static_cast<size_t>(e)].amount;
                    minp.egs[static_cast<size_t>(e)] = (std::abs(amt) > 0.01f) ? (rawLvl * amt) : rawLvl;
                }
            }

            minp.noteKeytrack = std::clamp((v.currentNote - 24.0f) / 84.0f, 0.0f, 1.0f);
            minp.velocity = v.velocity;
            minp.releaseVel = v.releaseVel;
            minp.aftertouch = aftertouch_;
            minp.pitchBend = pitchBend_;
            minp.modWheel = modWheel_;
            minp.breath = breath_;
            minp.foot = foot_;
            minp.expression = expression_;
            minp.voiceRandom = v.voiceRandom;
            minp.altFlip = v.altFlip;
            minp.arpGate = (!patch_.arp.enabled || arp_.isGateOpen()) ? 1.0f : 0.0f;
            minp.xyX = patch_.xyX;
            minp.xyY = patch_.xyY;

            ZetaModMatrix::evaluate(patch_.modRows, minp, v.mod);

            if (v.age >= latestAge) {
                latestAge = v.age;
                latestVoiceMod = v.mod;
                hasLatestVoice = true;
            }
        }
        globalLfoSpeedMod_[0] = hasLatestVoice ? latestVoiceMod.lfoSpeed[6] : 0.0f;
        globalLfoSpeedMod_[1] = hasLatestVoice ? latestVoiceMod.lfoSpeed[7] : 0.0f;
        lastActiveVoices_ = activeCount;

        // Refresh FFT bandlimited waveshaper mipmaps if modulated or edited
        refreshOscTables(hasLatestVoice ? &latestVoiceMod : nullptr);

        // 4. Audio-rate voice synthesis for [offset .. offset + chunk)
        for (int vi = 0; vi < voiceLimit; ++vi) {
            auto& v = (*voices_)[static_cast<size_t>(vi)];
            if (!v.active)
                continue;

            const float pitchEgSemis = v.egs[kEgPitchIdx].level() * patch_.egs[kEgPitchIdx].amount * 24.0f;

            // Precompute per-oscillator base phase increment, level, pan, and MULTI gains for this 64-sample sub-block
            std::array<bool, kNumOscs> oscOn{};
            std::array<bool, kNumOscs> oscMulti{};
            std::array<float, kNumOscs> oscPolarity{};
            std::array<float, kNumOscs> oscBaseInc{};
            std::array<float, kNumOscs> oscGain{};
            std::array<float, kNumOscs> oscPan{};
            std::array<float, kNumOscs> oscBus{};
            std::array<OscGroup, kNumOscs> oscGroup{};
            std::array<std::array<float, kMultiSubOscs>, kNumOscs> multiRatio{};

            v.currentNote += glideCoeff * (v.targetNote - v.currentNote);

            for (int o = 0; o < kNumOscs; ++o) {
                const size_t oi = static_cast<size_t>(o);
                const auto& op = patch_.oscs[oi];
                const float lvl = std::clamp(op.level + v.mod.oscLevel[oi], 0.0f, 1.25f);
                if (op.wave <= 0 || lvl <= 1e-5f) {
                    oscOn[oi] = false;
                    continue;
                }
                oscOn[oi] = true;

                const auto mode = static_cast<OscMode>(std::clamp(op.mode, 0, 7));
                oscMulti[oi] = (mode == OscMode::SMulti || mode == OscMode::FMulti);
                oscPolarity[oi] = (mode == OscMode::ISync || mode == OscMode::IFree) ? -1.0f : 1.0f;
                oscGroup[oi] = static_cast<OscGroup>(std::clamp(op.group, 0, 4));
                oscGain[oi] = lvl;
                oscPan[oi] = std::clamp(op.pan + v.mod.oscPan[oi], -1.0f, 1.0f);
                oscBus[oi] = std::clamp(op.bus + v.mod.oscBus[oi], 0.0f, 1.0f);

                const bool fixedPitch = (mode == OscMode::FixedSync || mode == OscMode::FixedFree);
                float baseNote = v.currentNote;
                if (useCustomTuning_ && !fixedPitch) {
                    const float clampedN = std::clamp(v.currentNote, 0.0f, 127.0f);
                    const int n0 = std::clamp(static_cast<int>(std::floor(clampedN)), 0, 126);
                    const float frac = clampedN - static_cast<float>(n0);
                    baseNote = tuningNotes_[static_cast<size_t>(n0)]
                             + frac * (tuningNotes_[static_cast<size_t>(n0 + 1)] - tuningNotes_[static_cast<size_t>(n0)]);
                }
                const float baseMidi = fixedPitch ? 60.0f : (baseNote + bendSemis + pitchEgSemis);
                const float oscMidi = baseMidi
                                    + static_cast<float>(op.octave * 12 + op.transpose)
                                    + op.fine
                                    + v.mod.oscPitchSemis[oi];
                const float freqHz = std::clamp(a4Hz_ * std::exp2((oscMidi - 69.0f) / 12.0f), 8.0f, 0.47f * sr_);
                oscBaseInc[oi] = freqHz * invSr_;

                if (oscMulti[oi]) {
                    const float detuneScale = 0.55f + 0.95f * op.phase;
                    for (int s = 0; s < kMultiSubOscs; ++s)
                        multiRatio[oi][static_cast<size_t>(s)] = std::exp2((kMultiDetuneCents[s] * detuneScale) / 1200.0f);
                }
            }

            // Per-sample synthesis inside 64-sample chunk
            const float invChunk = 1.0f / static_cast<float>(chunk);
            for (int s = 0; s < chunk; ++s) {
                float bus1L = 0.0f, bus1R = 0.0f;
                float bus2L = 0.0f, bus2R = 0.0f;

                // Circular inter-oscillator carries from previous oscillator (initialized from Osc 6 feedback!)
                const auto grp6 = oscGroup[5];
                const bool osc6Active = oscOn[5];
                float inPm   = (osc6Active && grp6 == OscGroup::Pm)   ? (v.prevOsc6Sample * 0.65f) : 0.0f;
                float inFm   = (osc6Active && grp6 == OscGroup::Fm)   ? (v.prevOsc6Sample * 1.85f) : 0.0f;
                float inRing = (osc6Active && grp6 == OscGroup::Ring) ? v.prevOsc6Sample : 1.0f;
                bool hasRing = (osc6Active && grp6 == OscGroup::Ring);
                bool inSync  = (osc6Active && grp6 == OscGroup::Sync && v.prevOsc6Wrapped);

                float curOsc6Sample = 0.0f;
                bool curOsc6Wrapped = false;

                for (int o = 0; o < kNumOscs; ++o) {
                    const size_t oi = static_cast<size_t>(o);
                    if (!oscOn[oi]) {
                        inPm = 0.0f;
                        inFm = 0.0f;
                        inRing = 1.0f;
                        hasRing = false;
                        inSync = false;
                        continue;
                    }

                    const auto& table = oscTables_[oi];
                    const float inc = std::clamp(oscBaseInc[oi] * (1.0f + inFm), 0.0f, 0.48f);
                    float sigL = 0.0f;
                    float sigR = 0.0f;
                    float monoSample = 0.0f;
                    bool wrapped = false;

                    if (!oscMulti[oi]) {
                        if (inSync)
                            v.phases[oi][0] = 0.0f;

                        const float readPh = v.phases[oi][0] + inPm;
                        const float raw = table.sampleBandlimited(readPh, inc) * oscPolarity[oi];

                        v.phases[oi][0] += inc;
                        if (v.phases[oi][0] >= 1.0f) {
                            v.phases[oi][0] -= std::floor(v.phases[oi][0]);
                            wrapped = true;
                        }

                        monoSample = raw * oscGain[oi];
                        if (hasRing)
                            monoSample *= inRing;

                        const float ang = (oscPan[oi] + 1.0f) * 0.78539816f;
                        sigL = monoSample * std::cos(ang) * 1.41421356f;
                        sigR = monoSample * std::sin(ang) * 1.41421356f;
                    } else {
                        // 8-Saw Stereo MULTI Mode (up to 48 saws per voice across 6 oscillators!)
                        constexpr float kMultiNorm = 0.375f; // ~1/sqrt(8) level-matched normalization
                        float sumMono = 0.0f;
                        for (int sub = 0; sub < kMultiSubOscs; ++sub) {
                            const size_t si = static_cast<size_t>(sub);
                            if (inSync)
                                v.phases[oi][si] = kMultiSyncPhases[sub] * 0.15f;

                            const float subInc = std::clamp(inc * multiRatio[oi][si], 0.0f, 0.48f);
                            const float subVal = table.sampleBandlimited(v.phases[oi][si] + inPm, subInc) * oscPolarity[oi];

                            v.phases[oi][si] += subInc;
                            if (v.phases[oi][si] >= 1.0f) {
                                v.phases[oi][si] -= std::floor(v.phases[oi][si]);
                                if (sub == 0)
                                    wrapped = true;
                            }

                            const float subPan = std::clamp(oscPan[oi] + kMultiPanOffsets[sub] * 0.85f, -1.0f, 1.0f);
                            sigL += subVal * (0.5f * (1.0f - subPan));
                            sigR += subVal * (0.5f * (1.0f + subPan));
                            sumMono += subVal;
                        }
                        const float g = oscGain[oi] * kMultiNorm * 1.414f;
                        sigL *= g;
                        sigR *= g;
                        monoSample = sumMono * oscGain[oi] * kMultiNorm;
                        if (hasRing) {
                            sigL *= inRing;
                            sigR *= inRing;
                            monoSample *= inRing;
                        }
                    }

                    if (o == 5) {
                        curOsc6Sample = monoSample;
                        curOsc6Wrapped = wrapped;
                    }

                    const auto grp = oscGroup[oi];
                    const int nextOsc = (o + 1) % kNumOscs;
                    const bool nextIsActive = oscOn[static_cast<size_t>(nextOsc)];

                    if (grp == OscGroup::Add || !nextIsActive) {
                        const float busPos = oscBus[oi];
                        if (patch_.filterRouting == 0) {
                            // Equal-power Parallel Dual-Filter Bus (0.0 = Filter 1, 0.5 = -3 dB Both, 1.0 = Filter 2)
                            const float busAng = busPos * 1.57079633f;
                            const float b1 = std::cos(busAng);
                            const float b2 = std::sin(busAng);
                            bus1L += sigL * b1;
                            bus1R += sigR * b1;
                            bus2L += sigL * b2;
                            bus2R += sigR * b2;
                        } else {
                            // Serial cascade: 0..0.5 feeds 100% into Filter 1 -> Filter 2; >0.5 crossfades into Filter 2
                            const float b2 = (busPos > 0.5f) ? ((busPos - 0.5f) * 2.0f) : 0.0f;
                            const float b1 = 1.0f - b2;
                            bus1L += sigL * b1;
                            bus1R += sigR * b1;
                            bus2L += sigL * b2;
                            bus2R += sigR * b2;
                        }

                        inPm = 0.0f;
                        inFm = 0.0f;
                        inRing = 1.0f;
                        hasRing = false;
                        inSync = false;
                    } else if (grp == OscGroup::Ring) {
                        inRing = monoSample;
                        hasRing = true;
                        inPm = 0.0f;
                        inFm = 0.0f;
                        inSync = false;
                    } else if (grp == OscGroup::Sync) {
                        inSync = wrapped;
                        inPm = 0.0f;
                        inFm = 0.0f;
                        inRing = 1.0f;
                        hasRing = false;
                    } else if (grp == OscGroup::Pm) {
                        inPm = monoSample * 0.65f;
                        inFm = 0.0f;
                        inRing = 1.0f;
                        hasRing = false;
                        inSync = false;
                    } else { // FM
                        inFm = monoSample * 1.85f;
                        inPm = 0.0f;
                        inRing = 1.0f;
                        hasRing = false;
                        inSync = false;
                    }
                }

                v.prevOsc6Sample = curOsc6Sample;
                v.prevOsc6Wrapped = curOsc6Wrapped;

                // Dual 36 dB Multimode Separation Filters (Parallel vs Serial/Dual)
                float vOutL = 0.0f;
                float vOutR = 0.0f;
                const bool f1On = (patch_.filters[0].type != static_cast<int>(FilterType::Off));
                const bool f2On = (patch_.filters[1].type != static_cast<int>(FilterType::Off));

                if (!f1On && !f2On) {
                    vOutL = bus1L + bus2L;
                    vOutR = bus1R + bus2R;
                } else if (patch_.filterRouting != 0) {
                    // Serial / Dual routing: Bus 1 -> Filter 1 -> (+ Bus 2) -> Filter 2
                    // When both filters run in series, keep Filter 1 centered so opposing L/R pans never cancel.
                    float midL = bus1L + (f2On ? 0.0f : bus2L);
                    float midR = bus1R + (f2On ? 0.0f : bus2R);
                    if (f1On) {
                        FilterParams f1Serial = patch_.filters[0];
                        f1Serial.level = std::clamp(f1Serial.level + v.mod.fltLevel[0], 0.0f, 1.5f);
                        if (f2On)
                            f1Serial.pan = 0.0f;
                        v.filters[0].processSample(midL, midR, midL, midR, f1Serial,
                                                   v.mod.fltCutoff[0], v.mod.fltReso[0],
                                                   v.mod.fltSep[0], f2On ? 0.0f : v.mod.fltPan[0]);
                    }
                    const float in2L = midL + (f2On ? bus2L : 0.0f);
                    const float in2R = midR + (f2On ? bus2R : 0.0f);
                    if (f2On) {
                        FilterParams f2Serial = patch_.filters[1];
                        f2Serial.level = std::clamp(f2Serial.level + v.mod.fltLevel[1], 0.0f, 1.5f);
                        if (f1On)
                            f2Serial.pan = std::clamp(0.5f * (patch_.filters[0].pan + patch_.filters[1].pan), -1.0f, 1.0f);
                        v.filters[1].processSample(in2L, in2R, vOutL, vOutR, f2Serial,
                                                   v.mod.fltCutoff[1], v.mod.fltReso[1],
                                                   v.mod.fltSep[1], v.mod.fltPan[1]);
                    } else {
                        vOutL = in2L;
                        vOutR = in2R;
                    }
                } else {
                    // Parallel routing: Bus 1 -> Filter 1, Bus 2 -> Filter 2
                    float f1L = 0.0f, f1R = 0.0f;
                    float f2L = 0.0f, f2R = 0.0f;
                    if (f1On) {
                        FilterParams f1Par = patch_.filters[0];
                        f1Par.level = std::clamp(f1Par.level + v.mod.fltLevel[0], 0.0f, 1.5f);
                        v.filters[0].processSample(bus1L, bus1R, f1L, f1R, f1Par,
                                                   v.mod.fltCutoff[0], v.mod.fltReso[0],
                                                   v.mod.fltSep[0], v.mod.fltPan[0]);
                    }
                    if (f2On) {
                        FilterParams f2Par = patch_.filters[1];
                        f2Par.level = std::clamp(f2Par.level + v.mod.fltLevel[1], 0.0f, 1.5f);
                        v.filters[1].processSample(bus2L, bus2R, f2L, f2R, f2Par,
                                                   v.mod.fltCutoff[1], v.mod.fltReso[1],
                                                   v.mod.fltSep[1], v.mod.fltPan[1]);
                    }
                    vOutL = f1L + f2L;
                    vOutR = f1R + f2R;
                }

                // Voice Amp EG (de-zippered across chunk) + Velocity / Mod Matrix Voice Level & Pan
                const float ampEnv = v.prevAmpEnv + (v.curAmpEnv - v.prevAmpEnv) * (static_cast<float>(s + 1) * invChunk);
                const float velGain = (0.35f + 0.65f * v.velocity) * v.mod.voiceLevelScale * expression_;
                const float vGain = ampEnv * velGain * patch_.mainLevel * 0.36f;

                if (std::abs(v.mod.voicePan) > 0.005f) {
                    const float vp = std::clamp(v.mod.voicePan, -1.0f, 1.0f);
                    const float ang = (vp + 1.0f) * 0.78539816f;
                    vOutL *= std::cos(ang) * 1.41421356f;
                    vOutR *= std::sin(ang) * 1.41421356f;
                }

                outL[offset + s] += vOutL * vGain;
                outR[offset + s] += vOutR * vGain;
            }
        }

        offset += chunk;
    }

    // 5. Built-in Analog Unison Ensemble (Analog 60% default model, ZDF 210 Hz Body center anchor, Hermite drift)
    analogUnison_.process(outL, outR, numSamples, unisonParams_);

    // 6. 6-Stage Mastering FX Rack + 7-Band Graphic EQ + 30-Curve Cabinet Simulator
    fxRack_.process(outL, outR, numSamples, patch_.fx, latestVoiceMod, safeBpm);
}

} // namespace zeta
