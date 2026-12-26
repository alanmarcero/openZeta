// SPDX-License-Identifier: MPL-2.0
#include "plugin/PluginProcessor.h"
#include "plugin/PluginEditor.h"
#include "ZetaBinaryData.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <random>

namespace zeta_plugin {

ProcessorOptions& OpenZetaProcessor::globalDefaultOptions() noexcept {
    static ProcessorOptions kOpts;
    return kOpts;
}

OpenZetaProcessor::OpenZetaProcessor()
    : OpenZetaProcessor(globalDefaultOptions()) {}

OpenZetaProcessor::OpenZetaProcessor(const ProcessorOptions& opts)
    : juce::AudioProcessor(BusesProperties().withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      opts_(opts),
      apvts_(*this, nullptr, "OpenZetaState", createParameterLayout()),
      midiCc_(apvts_),
      patchManager_("openZeta") {
    rawParams_.bind(apvts_);
    unisonRefs_.bind(apvts_);

    // Register all APVTS parameters with listener
    for (auto* param : getParameters()) {
        if (auto* pWithId = dynamic_cast<juce::AudioProcessorParameterWithID*>(param)) {
            registeredParamIds_.push_back(pWithId->paramID);
            apvts_.addParameterListener(pWithId->paramID, this);
        }
    }

    patchManager_.setDatabaseFile(appDataDir().getChildFile("patch-db.json"));
    const auto settingsFile = appDataDir().getChildFile("settings.xml");
    if (settingsFile.existsAsFile())
        settings_.loadDefaults("openZeta", settingsFile);
    rtSettingsBuf_.publish(settings_.rt);

    limiter_.setMode(suite::SafetyLimiter::Mode::SoftClip);
    limiter_.setMasterVolumeDb(0.0f);

    // Cold-boot immediately onto Alan M Bank A Patch 001 (SUITE-035)
    initBanksAndDefaultPatch();

    // Seed A/B slots and initial UI snapshot
    const auto initState = captureAbState();
    abSlots_.captureCurrentIntoActive(initState);
    undo_.reset(initState);

    UiSnapshot snap{};
    for (int o = 0; o < zeta::kNumOscs; ++o)
        engine_.copyOscPreview(o, snap.oscWaves[static_cast<size_t>(o)], snap.oscSpecs[static_cast<size_t>(o)]);
    snapshotBuf_.publish(snap);

    if (!opts_.disableLastSession) {
        lastSession_ = std::make_unique<suite::LastSessionState>(*this, "openZeta");
        lastSession_->initialize();
    }
}

OpenZetaProcessor::~OpenZetaProcessor() {
    if (lastSession_ != nullptr)
        lastSession_->shutdown();
    for (const auto& pid : registeredParamIds_)
        apvts_.removeParameterListener(pid, this);
}

juce::File OpenZetaProcessor::appDataDir() const {
    if (opts_.isolatedDataDir != juce::File())
        return opts_.isolatedDataDir;
    return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
        .getChildFile("openZeta");
}

void OpenZetaProcessor::initBanksAndDefaultPatch() {
    std::vector<zeta::ZetaPatch> bankAPatches;
    juce::String err;
    if (!zeta::ZetaFxb::loadFromMemory(ZetaBinaryData::Alan_M_Zeta_Bank_A_fxb,
                                       static_cast<size_t>(ZetaBinaryData::Alan_M_Zeta_Bank_A_fxbSize),
                                       bankAPatches, err)
        || bankAPatches.empty()) {
        bankAPatches = zeta::ZetaFxb::buildAlanMBankA();
    }

    {
        std::lock_guard<std::mutex> lk(bankMutex_);
        banks_.clear();
        StoredBank factory;
        factory.id = "alan_m_bank_a";
        factory.name = "Alan M Bank A";
        factory.kind = suite::BankKind::Factory;
        factory.readOnly = true;
        factory.patches = std::move(bankAPatches);
        banks_.push_back(std::move(factory));

        // Load persisted user bank if present on disk
        const juce::File userFxb = appDataDir().getChildFile("UserBanks").getChildFile("User_Bank.fxb");
        if (userFxb.existsAsFile()) {
            std::vector<zeta::ZetaPatch> uPatches;
            if (zeta::ZetaFxb::loadFromFile(userFxb, uPatches, err) && !uPatches.empty()) {
                StoredBank ub;
                ub.id = "user_bank";
                ub.name = "User Bank";
                ub.kind = suite::BankKind::User;
                ub.readOnly = false;
                ub.sourceFile = userFxb;
                ub.patches = std::move(uPatches);
                banks_.push_back(std::move(ub));
            }
        }

        currentBankId_ = "alan_m_bank_a";
        currentPatchIdx_ = 0;
        basePatch_ = banks_[0].patches[0];
    }

    rebuildPatchManager();
    applyPatchOnMessageThread(basePatch_, true, false);
}

void OpenZetaProcessor::rebuildPatchManager() {
    std::vector<suite::BankRecord> records;
    {
        std::lock_guard<std::mutex> lk(bankMutex_);
        int bIdx = 0;
        for (const auto& b : banks_) {
            suite::BankRecord rec;
            rec.id = b.id;
            rec.name = b.name;
            rec.kind = b.kind;
            rec.readOnly = b.readOnly;
            rec.originalIndex = bIdx;
            rec.folderPath = b.sourceFile;

            for (size_t i = 0; i < b.patches.size(); ++i) {
                const auto& p = b.patches[i];
                suite::PatchRecord pr;
                pr.uri = b.id + "::" + juce::String(static_cast<int>(i));
                pr.bankId = b.id;
                pr.bankIndex = bIdx;
                pr.slotIndex = static_cast<int>(i);
                pr.name = juce::String::fromUTF8(p.name).trim();
                if (pr.name.isEmpty())
                    pr.name = "---";
                pr.stdCategory = suite::mapNativeCategoryToStandard({}, pr.name);
                std::array<float, zeta::kFxbNumFloats> f588{};
                p.toFxbFloats(f588.data());
                pr.contentHash = suite::fnv1a64(f588.data(), sizeof(f588));
                pr.readOnly = b.readOnly;
                pr.sourceFile = b.sourceFile;
                rec.patches.push_back(std::move(pr));
            }
            records.push_back(std::move(rec));
            ++bIdx;
        }
    }
    patchManager_.setBanks(std::move(records));
}

void OpenZetaProcessor::applyPatchOnMessageThread(const zeta::ZetaPatch& p, bool markClean, bool recordUndo) {
    if (recordUndo)
        pushUndoSnapshot("Patch Load");

    suppressListener_.store(true, std::memory_order_release);
    syncApvtsFromPatch(apvts_, p, [this](const juce::String& id) { return midiCc_.isLocked(id); });
    suppressListener_.store(false, std::memory_order_release);

    zeta::ZetaPatch effective = p;
    rawParams_.applyToPatch(effective);
    basePatch_ = effective;
    engine_.setPatch(effective);
    patchDirty_.store(!markClean, std::memory_order_release);
}

void OpenZetaProcessor::parameterChanged(const juce::String&, float) {
    if (suppressListener_.load(std::memory_order_acquire))
        return;
    patchDirty_.store(true, std::memory_order_relaxed);
    if (lastSession_ != nullptr)
        lastSession_->markDirty();
}

void OpenZetaProcessor::prepareToPlay(double sampleRate, int samplesPerBlock) {
    sampleRate_ = (std::isfinite(sampleRate) && sampleRate >= 8000.0) ? sampleRate : 48000.0;
    engine_.prepare(sampleRate_, samplesPerBlock);
    postFx_.prepare(sampleRate_);
    limiter_.prepare(sampleRate_);

    zeta::ZetaPatch p = basePatch_;
    rawParams_.applyToPatch(p);
    engine_.setPatch(p);
    engine_.setUnisonParams(unisonRefs_.read());
    setLatencySamples(limiter_.latencySamples());
}

void OpenZetaProcessor::releaseResources() {}

bool OpenZetaProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const {
    const auto out = layouts.getMainOutputChannelSet();
    return out == juce::AudioChannelSet::stereo() || out == juce::AudioChannelSet::mono();
}

void OpenZetaProcessor::processBlockBypassed(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) {
    juce::ScopedNoDenormals noDenormals;
    midiMessages.clear();
    engine_.allNotesOff();
    buffer.clear();
}

void OpenZetaProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) {
    juce::ScopedNoDenormals noDenormals;
    const double t0 = juce::Time::getMillisecondCounterHiRes();

    // Sync lock-free APVTS parameter state into ZetaEngine
    zeta::ZetaPatch curPatch = engine_.patch();
    std::strncpy(curPatch.name, basePatch_.name, sizeof(curPatch.name) - 1);
    rawParams_.applyToPatch(curPatch);
    engine_.setPatch(curPatch);
    engine_.setUnisonParams(unisonRefs_.read());

    const auto& rts = rtSettingsBuf_.read();
    engine_.setTuningA4Hz(static_cast<float>(rts.masterTuneA4Hz * std::pow(2.0, rts.masterTuneCents / 1200.0)));

    // 1. Always drain UI queue & process incoming MIDI even when numSamples == 0 (SUITE-007!)
    drainUiCommandsRt();
    for (const auto meta : midiMessages)
        processMidiEventRt(meta.getMessage());

    const int numSamples = buffer.getNumSamples();
    if (numSamples <= 0)
        return;

    double bpm = 128.0;
    if (auto* ph = getPlayHead()) {
        if (const auto pos = ph->getPosition()) {
            if (const auto hostBpm = pos->getBpm())
                bpm = *hostBpm;
        }
    }

    float* left = buffer.getWritePointer(0);
    float* right = (buffer.getNumChannels() > 1) ? buffer.getWritePointer(1) : left;

    // 2. Synthesize stereo audio (chunked zero-allocation inside engine_)
    engine_.render(left, right, numSamples, bpm);

    // 3. Optional Suite Post-FX Rack + Safety Limiter
    postFx_.process(left, right, numSamples, rts.postFx, bpm);
    limiter_.setMode(suite::SafetyLimiter::effectiveMode(rts.limiterMode, rts.zeroLatencyMode));
    limiter_.process(left, right, numSamples);

    const double elapsedMs = juce::Time::getMillisecondCounterHiRes() - t0;
    const double budgetMs = (static_cast<double>(numSamples) / sampleRate_) * 1000.0;
    const float cpuPct = (budgetMs > 0.01) ? static_cast<float>((elapsedMs / budgetMs) * 100.0) : 0.0f;

    publishSnapshotRt(left, right, numSamples, cpuPct);
}

void OpenZetaProcessor::drainUiCommandsRt() noexcept {
    UiCmd cmd;
    while (uiQueue_.pop(cmd)) {
        switch (cmd.type) {
            case UiCmd::Type::NoteOn:
                updateHeldBitmaskRt(cmd.a, true);
                engine_.noteOn(cmd.a, cmd.b);
                break;
            case UiCmd::Type::NoteOff:
                updateHeldBitmaskRt(cmd.a, false);
                engine_.noteOff(cmd.a, 64);
                break;
            case UiCmd::Type::PitchBend:
                rtPitchBend14_ = std::clamp(static_cast<int>(cmd.v16), 0, 16383);
                engine_.setPitchBend((static_cast<float>(rtPitchBend14_) - 8192.0f) / 8192.0f);
                break;
            case UiCmd::Type::ModWheel:
                rtModWheel7_ = std::clamp(static_cast<int>(cmd.a), 0, 127);
                engine_.setModWheel(static_cast<float>(rtModWheel7_) / 127.0f);
                break;
            case UiCmd::Type::Sustain:
                rtSustain_ = (cmd.a != 0);
                engine_.setSustainPedal(rtSustain_);
                break;
            case UiCmd::Type::Panic:
                rtHeldLo_ = 0u;
                rtHeldHi_ = 0u;
                rtSustain_ = false;
                engine_.allSoundOff();
                postFx_.reset();
                limiter_.reset();
                break;
        }
    }
}

void OpenZetaProcessor::processMidiEventRt(const juce::MidiMessage& msg) noexcept {
    const auto& rts = rtSettingsBuf_.read();
    if (rts.midiChannelFilter > 0 && msg.getChannel() > 0 && msg.getChannel() != rts.midiChannelFilter)
        return;

    if (msg.isNoteOn()) {
        int note = msg.getNoteNumber();
        if (rts.scaleLockType != static_cast<int>(suite::ScaleLockType::Off))
            note = suite::applyScaleLock(note, rts.scaleLockRoot, static_cast<suite::ScaleLockType>(rts.scaleLockType));
        const int shapedVel = suite::shapeVelocity127(msg.getVelocity(), rts.velocityCurve);
        updateHeldBitmaskRt(note, true);
        engine_.noteOn(note, shapedVel);
    } else if (msg.isNoteOff()) {
        const int note = msg.getNoteNumber();
        updateHeldBitmaskRt(note, false);
        engine_.noteOff(note, msg.getVelocity());
    } else if (msg.isAllSoundOff()) {
        rtHeldLo_ = 0u;
        rtHeldHi_ = 0u;
        rtSustain_ = false;
        engine_.allSoundOff();
    } else if (msg.isAllNotesOff()) {
        rtHeldLo_ = 0u;
        rtHeldHi_ = 0u;
        rtSustain_ = false;
        engine_.allNotesOff();
    } else if (msg.isSustainPedalOn() || msg.isSustainPedalOff()) {
        bool down = msg.isSustainPedalOn();
        if (rts.sustainInverted)
            down = !down;
        rtSustain_ = down;
        engine_.setSustainPedal(down);
    } else if (msg.isPitchWheel()) {
        rtPitchBend14_ = msg.getPitchWheelValue();
        engine_.setPitchBend((static_cast<float>(rtPitchBend14_) - 8192.0f) / 8192.0f);
    } else if (msg.isChannelPressure()) {
        engine_.setAftertouch(static_cast<float>(msg.getChannelPressureValue()) / 127.0f);
    } else if (msg.isAftertouch()) {
        engine_.setAftertouch(static_cast<float>(msg.getAfterTouchValue()) / 127.0f);
    } else if (msg.isController()) {
        const int cc = msg.getControllerNumber();
        const int val = msg.getControllerValue();
        if (cc == 1) {
            rtModWheel7_ = val;
            engine_.setModWheel(static_cast<float>(val) / 127.0f);
        } else if (cc == 2) {
            engine_.setBreath(static_cast<float>(val) / 127.0f);
        } else if (cc == 11) {
            engine_.setExpression(static_cast<float>(val) / 127.0f);
        } else if (cc == 120) {
            rtHeldLo_ = 0u;
            rtHeldHi_ = 0u;
            engine_.allSoundOff();
        } else if (cc == 123) {
            rtHeldLo_ = 0u;
            rtHeldHi_ = 0u;
            engine_.allNotesOff();
        }
        midiCc_.applyCc(cc, val);
    } else if (msg.isProgramChange() && !rts.ignoreProgramChange) {
        pendingProgramChange_.store(msg.getProgramChangeNumber(), std::memory_order_release);
    }
}

void OpenZetaProcessor::updateHeldBitmaskRt(int note, bool down) noexcept {
    if (note < 0 || note > 127)
        return;
    if (note < 64) {
        const uint64_t mask = 1ull << static_cast<uint64_t>(note);
        if (down) rtHeldLo_ |= mask; else rtHeldLo_ &= ~mask;
    } else {
        const uint64_t mask = 1ull << static_cast<uint64_t>(note - 64);
        if (down) rtHeldHi_ |= mask; else rtHeldHi_ &= ~mask;
    }
}

void OpenZetaProcessor::publishSnapshotRt(const float* outL, const float* outR, int numSamples, float cpuPct) noexcept {
    if (showcaseFrozen_)
        return;

    for (int i = 0; i < numSamples; i += 2) {
        rtScopeRing_[static_cast<size_t>(rtScopeWrite_)] = 0.5f * (outL[i] + outR[i]);
        rtScopeWrite_ = (rtScopeWrite_ + 1) & 255;
    }

    UiSnapshot snap{};
    snap.peakL = limiter_.peakL();
    snap.peakR = limiter_.peakR();
    snap.grDb = limiter_.gainReductionDb();
    snap.clipped = limiter_.clipped();
    snap.activeVoices = engine_.activeVoiceCount();
    snap.cpuPct = cpuPct;
    snap.heldNotesLo = rtHeldLo_;
    snap.heldNotesHi = rtHeldHi_;
    snap.pitchBend14 = rtPitchBend14_;
    snap.modWheel7 = rtModWheel7_;
    snap.sustainDown = rtSustain_;

    for (int i = 0; i < 256; ++i)
        snap.outputScope[static_cast<size_t>(i)] = rtScopeRing_[static_cast<size_t>((rtScopeWrite_ + i) & 255)];

    for (int o = 0; o < zeta::kNumOscs; ++o)
        engine_.copyOscPreview(o, snap.oscWaves[static_cast<size_t>(o)], snap.oscSpecs[static_cast<size_t>(o)]);

    snapshotBuf_.publish(snap);
}

void OpenZetaProcessor::setShowcaseState(uint64_t heldLo, uint64_t heldHi, int bend14, int mod7) {
    showcaseFrozen_ = true;
    patchDirty_.store(false, std::memory_order_release);
    UiSnapshot snap{};
    snap.peakL = 0.62f;
    snap.peakR = 0.66f;
    snap.activeVoices = 5;
    snap.cpuPct = 3.0f;
    snap.heldNotesLo = heldLo;
    snap.heldNotesHi = heldHi;
    snap.pitchBend14 = bend14;
    snap.modWheel7 = mod7;
    for (int i = 0; i < 256; ++i) {
        const float t = static_cast<float>(i) / 256.0f;
        snap.outputScope[static_cast<size_t>(i)] =
            0.55f * std::sin(t * 25.1327f) + 0.28f * std::sin(t * 50.2655f + 0.6f);
    }
    for (int o = 0; o < zeta::kNumOscs; ++o)
        engine_.copyOscPreview(o, snap.oscWaves[static_cast<size_t>(o)], snap.oscSpecs[static_cast<size_t>(o)]);
    snapshotBuf_.publish(snap);
}

// ============================================================================
// UI MIDI Queue Pushers
// ============================================================================

void OpenZetaProcessor::sendUiNoteOn(int midiNote, int velocity) noexcept {
    uiQueue_.push({UiCmd::Type::NoteOn, static_cast<uint8_t>(std::clamp(midiNote, 0, 127)),
                   static_cast<uint8_t>(std::clamp(velocity, 1, 127)), 0});
}

void OpenZetaProcessor::sendUiNoteOff(int midiNote) noexcept {
    uiQueue_.push({UiCmd::Type::NoteOff, static_cast<uint8_t>(std::clamp(midiNote, 0, 127)), 64, 0});
}

void OpenZetaProcessor::sendUiPitchBend(int value14) noexcept {
    uiQueue_.push({UiCmd::Type::PitchBend, 0, 0, static_cast<int16_t>(std::clamp(value14, 0, 16383))});
}

void OpenZetaProcessor::sendUiModWheel(int value7) noexcept {
    uiQueue_.push({UiCmd::Type::ModWheel, static_cast<uint8_t>(std::clamp(value7, 0, 127)), 0, 0});
}

void OpenZetaProcessor::sendUiSustain(bool down) noexcept {
    uiQueue_.push({UiCmd::Type::Sustain, static_cast<uint8_t>(down ? 1 : 0), 0, 0});
}

void OpenZetaProcessor::triggerPanic() noexcept {
    limiter_.clearClip();
    uiQueue_.push({UiCmd::Type::Panic, 0, 0, 0});
}

// ============================================================================
// Preset, Bank & User Wave Operations
// ============================================================================

int OpenZetaProcessor::getNumPrograms() {
    std::lock_guard<std::mutex> lk(bankMutex_);
    for (const auto& b : banks_) {
        if (b.id == currentBankId_)
            return std::max(1, static_cast<int>(b.patches.size()));
    }
    return 128;
}

int OpenZetaProcessor::getCurrentProgram() {
    return currentPatchIdx_;
}

void OpenZetaProcessor::setCurrentProgram(int index) {
    selectBankPatch(currentBankId(), index);
}

const juce::String OpenZetaProcessor::getProgramName(int index) {
    std::lock_guard<std::mutex> lk(bankMutex_);
    for (const auto& b : banks_) {
        if (b.id == currentBankId_ && index >= 0 && static_cast<size_t>(index) < b.patches.size())
            return juce::String::fromUTF8(b.patches[static_cast<size_t>(index)].name);
    }
    return "Init Zeta Saw";
}

void OpenZetaProcessor::changeProgramName(int /*index*/, const juce::String& newName) {
    std::strncpy(basePatch_.name, newName.toRawUTF8(), sizeof(basePatch_.name) - 1);
    basePatch_.name[sizeof(basePatch_.name) - 1] = '\0';
}

zeta::ZetaPatch OpenZetaProcessor::currentPatchSnapshot() const {
    zeta::ZetaPatch p = basePatch_;
    rawParams_.applyToPatch(p);
    return p;
}

juce::String OpenZetaProcessor::currentPatchName() const {
    const juce::String nm = juce::String::fromUTF8(basePatch_.name).trim();
    return nm.isNotEmpty() ? nm : juce::String("Init Zeta Saw");
}

juce::String OpenZetaProcessor::currentBankId() const {
    std::lock_guard<std::mutex> lk(bankMutex_);
    return currentBankId_;
}

void OpenZetaProcessor::selectBankPatch(const juce::String& bankId, int slotIdx) {
    zeta::ZetaPatch chosen = zeta::ZetaPatch::makeInit();
    bool found = false;
    {
        std::lock_guard<std::mutex> lk(bankMutex_);
        for (const auto& b : banks_) {
            if (b.id == bankId && !b.patches.empty()) {
                const int clamped = std::clamp(slotIdx, 0, static_cast<int>(b.patches.size()) - 1);
                currentBankId_ = b.id;
                currentPatchIdx_ = clamped;
                chosen = b.patches[static_cast<size_t>(clamped)];
                found = true;
                break;
            }
        }
    }
    if (found) {
        patchManager_.recordRecent(bankId + "::" + juce::String(currentPatchIdx_));
        applyPatchOnMessageThread(chosen, true, true);
    }
}

void OpenZetaProcessor::stepPatch(int delta) {
    juce::String bid;
    int nextIdx = 0;
    {
        std::lock_guard<std::mutex> lk(bankMutex_);
        bid = currentBankId_;
        for (const auto& b : banks_) {
            if (b.id != bid || b.patches.empty())
                continue;
            const int n = static_cast<int>(b.patches.size());
            int candidate = currentPatchIdx_;
            // Skip '---' empty slots when stepping Prev/Next!
            for (int tries = 0; tries < n; ++tries) {
                candidate = (candidate + (delta >= 0 ? 1 : -1) + n) % n;
                const auto nm = juce::String::fromUTF8(b.patches[static_cast<size_t>(candidate)].name).trim();
                if (!suite::isInitPatchName(nm))
                    break;
            }
            nextIdx = candidate;
            break;
        }
    }
    selectBankPatch(bid, nextIdx);
}

void OpenZetaProcessor::loadInitPatch() {
    applyPatchOnMessageThread(zeta::ZetaPatch::makeInit(), false, true);
}

void OpenZetaProcessor::revertCurrentPatch() {
    selectBankPatch(currentBankId(), currentPatchIdx_);
}

void OpenZetaProcessor::loadMutatedPatch(float amount01) {
    zeta::ZetaPatch p = currentPatchSnapshot();
    std::mt19937 rng(static_cast<uint32_t>(juce::Time::getMillisecondCounter()));
    std::uniform_real_distribution<float> bi(-amount01 * 0.25f, amount01 * 0.25f);

    for (int o = 0; o < 3; ++o) {
        auto& op = p.oscs[static_cast<size_t>(o)];
        if (op.wave > 0) {
            op.fine = std::clamp(op.fine + bi(rng) * 0.5f, -1.0f, 1.0f);
            op.shapers[0] = std::clamp(op.shapers[0] + bi(rng), 0.0f, 0.8f);
            op.shapers[10] = std::clamp(op.shapers[10] + bi(rng) * 0.5f, 0.15f, 0.85f);
        }
    }
    p.filters[0].cutoff = std::clamp(p.filters[0].cutoff + bi(rng), 0.1f, 0.95f);
    p.filters[0].reso = std::clamp(p.filters[0].reso + bi(rng), 0.0f, 0.85f);
    p.filters[0].separation = std::clamp(p.filters[0].separation + bi(rng), -0.8f, 0.8f);
    applyPatchOnMessageThread(p, false, true);
}

bool OpenZetaProcessor::saveCurrentPatchToUserBank(const juce::String& patchName,
                                                   const juce::String& /*category*/,
                                                   bool saveAsNew) {
    zeta::ZetaPatch p = currentPatchSnapshot();
    const juce::String cleanName = patchName.trim().isNotEmpty() ? patchName.trim() : currentPatchName();
    std::memset(p.name, 0, sizeof(p.name));
    std::strncpy(p.name, cleanName.toRawUTF8(), sizeof(p.name) - 1);

    const juce::File userDir = appDataDir().getChildFile("UserBanks");
    userDir.createDirectory();
    const juce::File userFxb = userDir.getChildFile("User_Bank.fxb");

    std::vector<zeta::ZetaPatch> toWrite;
    int newSlot = 0;
    {
        std::lock_guard<std::mutex> lk(bankMutex_);
        StoredBank* ub = nullptr;
        for (auto& b : banks_) {
            if (b.id == "user_bank") {
                ub = &b;
                break;
            }
        }
        if (ub == nullptr) {
            StoredBank created;
            created.id = "user_bank";
            created.name = "User Bank";
            created.kind = suite::BankKind::User;
            created.readOnly = false;
            created.sourceFile = userFxb;
            banks_.push_back(std::move(created));
            ub = &banks_.back();
        }
        if (!saveAsNew && currentBankId_ == "user_bank"
            && currentPatchIdx_ >= 0 && static_cast<size_t>(currentPatchIdx_) < ub->patches.size()) {
            ub->patches[static_cast<size_t>(currentPatchIdx_)] = p;
            newSlot = currentPatchIdx_;
        } else {
            ub->patches.push_back(p);
            newSlot = static_cast<int>(ub->patches.size()) - 1;
        }
        currentBankId_ = "user_bank";
        currentPatchIdx_ = newSlot;
        toWrite = ub->patches;
    }

    basePatch_ = p;
    patchDirty_.store(false, std::memory_order_release);
    rebuildPatchManager();

    juce::MemoryBlock mb;
    juce::String err;
    if (zeta::ZetaFxb::saveBankFxb(toWrite, mb, err))
        return userFxb.replaceWithData(mb.getData(), mb.getSize());
    return false;
}

bool OpenZetaProcessor::importPresetOrBankFile(const juce::File& file, juce::String& outMessage) {
    std::vector<zeta::ZetaPatch> loaded;
    juce::String err;
    if (!zeta::ZetaFxb::loadFromFile(file, loaded, err) || loaded.empty()) {
        outMessage = err.isNotEmpty() ? err : "Failed to import preset bank";
        return false;
    }

    const juce::String baseName = file.getFileNameWithoutExtension().trim();
    const juce::String bankId = "ext_" + juce::String::toHexString(
        suite::fnv1a64(file.getFullPathName().toRawUTF8(), static_cast<size_t>(file.getFullPathName().getNumBytesAsUTF8())));

    int firstActiveIdx = 0;
    for (size_t i = 0; i < loaded.size(); ++i) {
        if (!suite::isInitPatchName(juce::String::fromUTF8(loaded[i].name))) {
            firstActiveIdx = static_cast<int>(i);
            break;
        }
    }

    {
        std::lock_guard<std::mutex> lk(bankMutex_);
        bool replaced = false;
        for (auto& b : banks_) {
            if (b.id == bankId) {
                b.patches = loaded;
                replaced = true;
                break;
            }
        }
        if (!replaced) {
            StoredBank nb;
            nb.id = bankId;
            nb.name = baseName.isNotEmpty() ? baseName : "Imported Zeta Bank";
            nb.kind = suite::BankKind::User;
            nb.readOnly = false;
            nb.sourceFile = file;
            nb.patches = loaded;
            banks_.push_back(std::move(nb));
        }
    }

    rebuildPatchManager();
    selectBankPatch(bankId, firstActiveIdx);
    outMessage = "Loaded " + juce::String(loaded.size()) + " slots from " + file.getFileName();
    return true;
}

bool OpenZetaProcessor::exportCurrentBankFxb(const juce::File& file, juce::String& outMessage) const {
    std::vector<zeta::ZetaPatch> patches;
    {
        std::lock_guard<std::mutex> lk(bankMutex_);
        for (const auto& b : banks_) {
            if (b.id == currentBankId_) {
                patches = b.patches;
                break;
            }
        }
    }
    if (patches.empty())
        patches.push_back(currentPatchSnapshot());

    juce::MemoryBlock mb;
    if (!zeta::ZetaFxb::saveBankFxb(patches, mb, outMessage))
        return false;
    if (!file.replaceWithData(mb.getData(), mb.getSize())) {
        outMessage = "Failed to write .fxb file";
        return false;
    }
    outMessage = "Saved Zeta .fxb bank to " + file.getFileName();
    return true;
}

bool OpenZetaProcessor::exportCurrentPatchFxp(const juce::File& file, juce::String& outMessage) const {
    juce::MemoryBlock mb;
    if (!zeta::ZetaFxb::saveSingleFxp(currentPatchSnapshot(), mb, outMessage))
        return false;
    if (!file.replaceWithData(mb.getData(), mb.getSize())) {
        outMessage = "Failed to write .fxp file";
        return false;
    }
    outMessage = "Saved Zeta .fxp preset to " + file.getFileName();
    return true;
}

bool OpenZetaProcessor::loadUserWavFile(int slot0to5, const juce::File& wavFile, juce::String& outMessage) {
    if (slot0to5 < 0 || slot0to5 >= zeta::kNumUserWaves) {
        outMessage = "Invalid user wave slot";
        return false;
    }
    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader(fm.createReaderFor(wavFile));
    if (reader == nullptr || reader->lengthInSamples < 4) {
        outMessage = "Unsupported or empty audio file";
        return false;
    }

    const int numToRead = static_cast<int>(std::min<juce::int64>(reader->lengthInSamples, 65536));
    juce::AudioBuffer<float> buf(static_cast<int>(std::min<unsigned int>(reader->numChannels, 2u)), numToRead);
    reader->read(&buf, 0, numToRead, 0, true, true);

    std::vector<float> mono(static_cast<size_t>(numToRead), 0.0f);
    const float* ch0 = buf.getReadPointer(0);
    const float* ch1 = (buf.getNumChannels() > 1) ? buf.getReadPointer(1) : ch0;
    for (int i = 0; i < numToRead; ++i)
        mono[static_cast<size_t>(i)] = 0.5f * (ch0[i] + ch1[i]);

    engine_.loadUserWave(slot0to5, mono.data(), numToRead);
    outMessage = "Loaded " + wavFile.getFileName() + " into User Wave " + juce::String(slot0to5 + 1);
    return true;
}

// ============================================================================
// A/B, Undo/Redo, Master, Settings & Drag-to-DAW Renderers
// ============================================================================

juce::MemoryBlock OpenZetaProcessor::captureAbState() const {
    juce::MemoryBlock mb;
    juce::String err;
    zeta::ZetaFxb::saveSingleFxp(currentPatchSnapshot(), mb, err);
    return mb;
}

void OpenZetaProcessor::restoreAbState(const juce::MemoryBlock& mb) {
    std::vector<zeta::ZetaPatch> parsed;
    juce::String err;
    if (zeta::ZetaFxb::loadFromMemory(mb.getData(), mb.getSize(), parsed, err) && !parsed.empty())
        applyPatchOnMessageThread(parsed[0], false, false);
}

void OpenZetaProcessor::selectAbSlot(int slot) {
    abSlots_.selectSlot(slot,
                        [this]() { return captureAbState(); },
                        [this](const juce::MemoryBlock& next) { restoreAbState(next); });
}

void OpenZetaProcessor::copyAbSlot() {
    abSlots_.copyActiveToOther([this]() { return captureAbState(); });
}

void OpenZetaProcessor::pushUndoSnapshot(const juce::String& label) {
    undo_.pushSnapshot(captureAbState(), label);
}

void OpenZetaProcessor::undoEdit() {
    juce::MemoryBlock prev;
    if (undo_.undo(prev))
        restoreAbState(prev);
}

void OpenZetaProcessor::redoEdit() {
    juce::MemoryBlock next;
    if (undo_.redo(next))
        restoreAbState(next);
}

void OpenZetaProcessor::setMasterVolumeDb(float db) {
    limiter_.setMasterVolumeDb(db);
}

void OpenZetaProcessor::setLimiterMode(int mode) {
    settings_.rt.limiterMode = std::clamp(mode, 0, 3);
    limiter_.setMode(suite::SafetyLimiter::effectiveMode(settings_.rt.limiterMode, settings_.rt.zeroLatencyMode));
    rtSettingsBuf_.publish(settings_.rt);
    setLatencySamples(limiter_.latencySamples());
}

void OpenZetaProcessor::applyExtendedSettings(const suite::ExtendedSettings& s) {
    settings_ = s;
    limiter_.setMode(suite::SafetyLimiter::effectiveMode(settings_.rt.limiterMode, settings_.rt.zeroLatencyMode));
    rtSettingsBuf_.publish(settings_.rt);
    setLatencySamples(limiter_.latencySamples());
}

void OpenZetaProcessor::saveDefaultSettings() {
    const auto f = appDataDir().getChildFile("settings.xml");
    settings_.saveDefaults("openZeta", f);
}

juce::File OpenZetaProcessor::renderPreviewWavClip() {
    const juce::File outFile = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                   .getChildFile("openZeta_Preview.wav");
    outFile.deleteFile();

    constexpr double sr = 48000.0;
    constexpr int totalSamples = 96000; // 2.0 s C-minor9 chord preview
    zeta::ZetaEngine previewEng;
    previewEng.prepare(sr, 512);
    previewEng.setPatch(currentPatchSnapshot());
    previewEng.setUnisonParams(unisonRefs_.read());

    static constexpr int kChord[4] = {48, 55, 63, 67};
    for (int n : kChord)
        previewEng.noteOn(n, 108);

    juce::AudioBuffer<float> buf(2, totalSamples);
    previewEng.render(buf.getWritePointer(0), buf.getWritePointer(1), 64000, 128.0);
    for (int n : kChord)
        previewEng.noteOff(n, 64);
    previewEng.render(buf.getWritePointer(0) + 64000, buf.getWritePointer(1) + 64000, totalSamples - 64000, 128.0);

    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> fos(outFile.createOutputStream());
    if (fos == nullptr)
        return {};
    const auto opts = juce::AudioFormatWriterOptions{}
                          .withSampleRate(sr)
                          .withNumChannels(2)
                          .withBitsPerSample(16);
    std::unique_ptr<juce::AudioFormatWriter> writer(wav.createWriterFor(fos, opts));
    if (writer == nullptr)
        return {};
    writer->writeFromAudioSampleBuffer(buf, 0, totalSamples);
    return outFile;
}

juce::File OpenZetaProcessor::renderPreviewMidiClip() {
    const juce::File outFile = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                   .getChildFile("openZeta_Arp.mid");
    outFile.deleteFile();

    juce::MidiMessageSequence seq;
    static constexpr int kNotes[8] = {48, 55, 60, 63, 67, 63, 60, 55};
    for (int i = 0; i < 8; ++i) {
        const double t0 = static_cast<double>(i) * 240.0;
        const double t1 = t0 + 180.0;
        seq.addEvent(juce::MidiMessage::noteOn(1, kNotes[i], static_cast<juce::uint8>(104)), t0);
        seq.addEvent(juce::MidiMessage::noteOff(1, kNotes[i]), t1);
    }
    seq.updateMatchedPairs();

    juce::MidiFile mf;
    mf.setTicksPerQuarterNote(960);
    mf.addTrack(seq);
    juce::FileOutputStream fos(outFile);
    if (fos.openedOk())
        mf.writeTo(fos);
    return outFile;
}

// ============================================================================
// State Serialization
// ============================================================================

void OpenZetaProcessor::getStateInformation(juce::MemoryBlock& destData) {
    auto stateTree = apvts_.copyState();
    midiCc_.writeState(stateTree);

    std::unique_ptr<juce::XmlElement> root(new juce::XmlElement("OpenZetaPluginState"));
    root->setAttribute("version", 1);
    root->setAttribute("patchName", currentPatchName());
    root->setAttribute("bankId", currentBankId());
    root->setAttribute("patchIdx", currentPatchIdx_);
    root->setAttribute("masterDb", static_cast<double>(limiter_.masterVolumeDb()));
    root->setAttribute("limiterMode", static_cast<int>(limiter_.mode()));
    root->setAttribute("masterLocked", isMasterLocked());
    root->setAttribute("keyboardVisible", isKeyboardVisible());
    root->setAttribute("activeTab", activeTab());

    if (auto apvtsXml = stateTree.createXml())
        root->addChildElement(apvtsXml.release());
    if (auto abXml = abSlots_.toXml())
        root->addChildElement(abXml.release());

    copyXmlToBinary(*root, destData);
}

void OpenZetaProcessor::setStateInformation(const void* data, int sizeInBytes) {
    if (lastSession_ != nullptr && lastSession_->shouldIgnoreIncomingState())
        return;

    std::unique_ptr<juce::XmlElement> root(getXmlFromBinary(data, sizeInBytes));
    if (root == nullptr || !root->hasTagName("OpenZetaPluginState"))
        return;

    const juce::String pName = root->getStringAttribute("patchName", "Init Zeta Saw");
    std::memset(basePatch_.name, 0, sizeof(basePatch_.name));
    std::strncpy(basePatch_.name, pName.toRawUTF8(), sizeof(basePatch_.name) - 1);

    {
        std::lock_guard<std::mutex> lk(bankMutex_);
        currentBankId_ = root->getStringAttribute("bankId", "alan_m_bank_a");
        currentPatchIdx_ = root->getIntAttribute("patchIdx", 0);
    }

    if (!isMasterLocked()) {
        setMasterVolumeDb(static_cast<float>(root->getDoubleAttribute("masterDb", 0.0)));
        setLimiterMode(root->getIntAttribute("limiterMode", 1));
    }
    setMasterLocked(root->getBoolAttribute("masterLocked", isMasterLocked()));
    setKeyboardVisible(root->getBoolAttribute("keyboardVisible", true));
    setActiveTab(root->getIntAttribute("activeTab", 0));

    suppressListener_.store(true, std::memory_order_release);
    if (const auto* apvtsXml = root->getChildByName(apvts_.state.getType())) {
        const auto vt = juce::ValueTree::fromXml(*apvtsXml);
        apvts_.replaceState(vt);
        suite::resetMissingUnisonParams(apvts_, apvtsXml);
        for (auto* p : getParameters())
            if (auto* b = dynamic_cast<juce::AudioParameterBool*>(p))
                p->setValue(b->get() ? 1.0f : 0.0f);
        midiCc_.restoreState(vt);
    }
    suppressListener_.store(false, std::memory_order_release);

    if (const auto* abXml = root->getChildByName("OpenAMAbCompare"))
        abSlots_.fromXml(abXml);

    rawParams_.applyToPatch(basePatch_);
    engine_.setPatch(basePatch_);
    engine_.setUnisonParams(unisonRefs_.read());

    if (lastSession_ != nullptr)
        lastSession_->onExternalStateRestored();
}

} // namespace zeta_plugin

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() {
    return new zeta_plugin::OpenZetaProcessor();
}
