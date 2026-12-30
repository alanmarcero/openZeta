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
    settings_.theme = suite::UiTheme::DarkGraphite;
    const auto settingsFile = appDataDir().getChildFile("settings.xml");
    if (settingsFile.existsAsFile())
        settings_.loadDefaults("openZeta", settingsFile);
    clearActiveNoteMapRt();
    applyExtendedSettings(settings_);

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

juce::File OpenZetaProcessor::userBanksRoot() const {
    if (opts_.isolatedDataDir != juce::File())
        return opts_.isolatedDataDir.getChildFile("UserBanks");
    if (settings_.userLibraryDir.isNotEmpty() && juce::File(settings_.userLibraryDir).isDirectory())
        return juce::File(settings_.userLibraryDir);
    return appDataDir().getChildFile("UserBanks");
}

const OpenZetaProcessor::StoredBank* OpenZetaProcessor::findBank(const juce::String& id) const noexcept {
    for (const auto& b : banks_) {
        if (b.id == id)
            return &b;
    }
    return nullptr;
}

OpenZetaProcessor::StoredBank* OpenZetaProcessor::findBankMut(const juce::String& id) noexcept {
    for (auto& b : banks_) {
        if (b.id == id)
            return &b;
    }
    return nullptr;
}

void OpenZetaProcessor::scanDiskUserBanks() {
    banks_.erase(std::remove_if(banks_.begin(), banks_.end(),
                                [](const StoredBank& b) { return b.fromDiskScan; }),
                 banks_.end());

    const auto zipCache = patchManager_.zipCacheDirectory();
    auto scanTarget = [&](const juce::String& bankIdPrefix,
                          const juce::String& fallbackName,
                          const juce::File& target,
                          bool readOnly) {
        auto files = suite::PatchBankManager::collectPatchFiles(target, ".fxb;.fxp", zipCache, true);
        if (target.existsAsFile() && files.empty())
            files.push_back(target);

        std::vector<zeta::ZetaPatch> looseFxps;
        std::vector<juce::File> looseFiles;

        for (const auto& f : files) {
            const auto ext = f.getFileExtension().toLowerCase();
            std::vector<zeta::ZetaPatch> loaded;
            juce::String err;
            if (!zeta::ZetaFxb::loadFromFile(f, loaded, err) || loaded.empty())
                continue;
            if (ext == ".fxp" && loaded.size() == 1u) {
                looseFxps.push_back(std::move(loaded[0]));
                looseFiles.push_back(f);
                continue;
            }
            const juce::String bid = bankIdPrefix + "_" + juce::String::toHexString(
                static_cast<juce::int64>(suite::fnv1a64(f.getFullPathName().toRawUTF8(),
                                                        static_cast<size_t>(f.getFullPathName().getNumBytesAsUTF8()))));
            if (findBank(bid) != nullptr)
                continue;
            StoredBank sb;
            sb.id = bid;
            sb.name = f.getFileNameWithoutExtension().trim();
            if (sb.name.isEmpty())
                sb.name = fallbackName;
            sb.kind = suite::BankKind::User;
            sb.readOnly = readOnly;
            sb.fromDiskScan = true;
            sb.sourceFile = f;
            sb.patches = std::move(loaded);
            sb.patchFiles.assign(sb.patches.size(), f);
            banks_.push_back(std::move(sb));
        }

        if (!looseFxps.empty() && findBank(bankIdPrefix + "_fxps") == nullptr) {
            StoredBank sb;
            sb.id = bankIdPrefix + "_fxps";
            sb.name = fallbackName;
            sb.kind = suite::BankKind::User;
            sb.readOnly = readOnly;
            sb.fromDiskScan = true;
            sb.sourceFile = target;
            sb.patches = std::move(looseFxps);
            sb.patchFiles = std::move(looseFiles);
            banks_.push_back(std::move(sb));
        }
    };

    const auto root = userBanksRoot();
    if (root.isDirectory())
        scanTarget("user_root", "User Presets", root, false);

    for (const auto& src : patchManager_.externalSources()) {
        if (!src.enabled)
            continue;
        const juce::File target(src.path);
        if (!target.exists())
            continue;
        scanTarget("ext_" + src.id, target.getFileNameWithoutExtension(), target, true);
    }
}

void OpenZetaProcessor::rescanUserBanks() {
    {
        std::lock_guard<std::mutex> lk(bankMutex_);
        scanDiskUserBanks();
    }
    rebuildPatchManager();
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

        scanDiskUserBanks();

        currentBankId_ = "alan_m_bank_a";
        currentPatchIdx_ = 0;
        basePatch_ = banks_[0].patches[0];
    }

    rebuildPatchManager();

    const auto defUri = patchManager_.defaultPatchUri();
    if (defUri.isNotEmpty()) {
        if (const auto* defRec = patchManager_.findByUri(defUri)) {
            std::lock_guard<std::mutex> lk(bankMutex_);
            if (const auto* b = findBank(defRec->bankId)) {
                if (defRec->slotIndex >= 0 && static_cast<size_t>(defRec->slotIndex) < b->patches.size()) {
                    currentBankId_ = b->id;
                    currentPatchIdx_ = defRec->slotIndex;
                    basePatch_ = b->patches[static_cast<size_t>(defRec->slotIndex)];
                }
            }
        }
    }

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
                pr.sourceFile = (i < b.patchFiles.size() && b.patchFiles[i] != juce::File())
                    ? b.patchFiles[i]
                    : b.sourceFile;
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

void OpenZetaProcessor::clearActiveNoteMapRt() noexcept {
    for (auto& ch : rtActiveNoteMap_)
        ch.fill(-1);
}

void OpenZetaProcessor::prepareToPlay(double sampleRate, int samplesPerBlock) {
    sampleRate_ = (std::isfinite(sampleRate) && sampleRate >= 8000.0) ? sampleRate : 48000.0;
    clearActiveNoteMapRt();
    bypassReleased_ = false;
    engine_.prepare(sampleRate_, samplesPerBlock);
    postFx_.prepare(sampleRate_);
    limiter_.prepare(sampleRate_);

    zeta::ZetaPatch p = basePatch_;
    rawParams_.applyToPatch(p, &midiCc_);
    engine_.setPatch(p);
    engine_.setUnisonParams(unisonRefs_.readWithCc(midiCc_));
    setLatencySamples(limiter_.latencySamples());
}

void OpenZetaProcessor::releaseResources() {
    clearActiveNoteMapRt();
    rtHeldLo_ = 0u;
    rtHeldHi_ = 0u;
    rtSustain_ = false;
    engine_.allSoundOff();
    postFx_.reset();
    limiter_.reset();
}

bool OpenZetaProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const {
    if (!layouts.getMainInputChannelSet().isDisabled())
        return false;
    const auto out = layouts.getMainOutputChannelSet();
    return out == juce::AudioChannelSet::stereo() || out == juce::AudioChannelSet::mono();
}

void OpenZetaProcessor::processBlockBypassed(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) {
    juce::ScopedNoDenormals noDenormals;
    juce::ignoreUnused(midiMessages);
    buffer.clear();
    UiCmd dropped;
    while (uiQueue_.pop(dropped)) {}
    if (!bypassReleased_) {
        bypassReleased_ = true;
        rtHeldLo_ = 0u;
        rtHeldHi_ = 0u;
        rtSustain_ = false;
        clearActiveNoteMapRt();
        engine_.allSoundOff();
        postFx_.reset();
        limiter_.reset();
        static constexpr float kZero = 0.0f;
        publishSnapshotRt(&kZero, &kZero, 0, 0.0f);
    }
}

void OpenZetaProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) {
    juce::ScopedNoDenormals noDenormals;
    bypassReleased_ = false;
    const double t0 = juce::Time::getMillisecondCounterHiRes();

    const auto& rts = rtSettingsBuf_.read();

    // Sync lock-free APVTS parameter state into ZetaEngine
    auto syncEngineParams = [&]() noexcept {
        zeta::ZetaPatch curPatch = engine_.patch();
        std::strncpy(curPatch.name, basePatch_.name, sizeof(curPatch.name) - 1);
        rawParams_.applyToPatch(curPatch, &midiCc_);
        if (rts.pitchBendRangeOverride > 0) {
            curPatch.bendUp = rts.pitchBendRangeOverride;
            curPatch.bendDown = rts.pitchBendRangeOverride;
        }
        if (rts.polyphonyLimit > 0)
            curPatch.maxVoices = std::clamp(rts.polyphonyLimit, 1, zeta::kMaxPolyVoices);
        engine_.setPatch(curPatch);
        engine_.setUnisonParams(unisonRefs_.readWithCc(midiCc_));
    };
    syncEngineParams();

    const bool hasMts = mtsClient_.hasMaster();
    const bool useTable = customTuningLoaded_.load(std::memory_order_relaxed) || hasMts;
    if (hasMts) {
        std::array<float, 128> mtsNotes{};
        for (int n = 0; n < 128; ++n)
            mtsNotes[static_cast<size_t>(n)] = static_cast<float>(tuningTable_.noteToMidiFloat(n, &mtsClient_));
        engine_.setTuningTable(mtsNotes, true);
        engine_.setTuningA4Hz(440.0f);
    } else if (useTable) {
        engine_.setTuningTable(tuningBuf_.read(), true);
        engine_.setTuningA4Hz(440.0f);
    } else {
        engine_.setTuningTable(tuningBuf_.read(), false);
        engine_.setTuningA4Hz(static_cast<float>(rts.masterTuneA4Hz * std::pow(2.0, rts.masterTuneCents / 1200.0)));
    }

    // 1. Always drain UI queue & process incoming MIDI even when numSamples == 0 (SUITE-007!)
    drainUiCommandsRt();
    const auto ccRevBefore = midiCc_.revision();
    for (const auto meta : midiMessages)
        processMidiEventRt(meta.getMessage());
    if (midiCc_.revision() != ccRevBefore)
        syncEngineParams();
    midiMessages.clear();

    const int numSamples = buffer.getNumSamples();
    const int numChannels = buffer.getNumChannels();
    if (numSamples <= 0 || numChannels <= 0)
        return;

    double bpm = 128.0;
    if (auto* ph = getPlayHead()) {
        if (const auto pos = ph->getPosition()) {
            if (const auto hostBpm = pos->getBpm())
                bpm = *hostBpm;
        }
    }

    float* left = buffer.getWritePointer(0);
    float* right = (numChannels > 1) ? buffer.getWritePointer(1) : nullptr;

    // 2. Synthesize stereo audio (with zero-allocation stack folddown when mono bus is active)
    if (right != nullptr) {
        engine_.render(left, right, numSamples, bpm);
    } else {
        std::array<float, 256> tmpL{}, tmpR{};
        int done = 0;
        while (done < numSamples) {
            const int chunk = std::min(256, numSamples - done);
            engine_.render(tmpL.data(), tmpR.data(), chunk, bpm);
            for (int i = 0; i < chunk; ++i)
                left[done + i] = 0.5f * (tmpL[static_cast<size_t>(i)] + tmpR[static_cast<size_t>(i)]);
            done += chunk;
        }
    }

    // 3. Optional Suite Post-FX Rack + Safety Limiter + Standalone Bridge
    float* fxR = (right != nullptr) ? right : left;
    postFx_.process(left, fxR, numSamples, rts.postFx, bpm);
    limiter_.setMode(suite::SafetyLimiter::effectiveMode(rts.limiterMode, rts.zeroLatencyMode));
    limiter_.setCeilingDb(rts.limiterCeilingDb);
    limiter_.process(left, fxR, numSamples);

    auto& bridge = suite::StandaloneAudioBridge::instance();
    bridge.mixMetronomeIfEnabled(left, fxR, numSamples, sampleRate_);
    const float* tapChans[2] = {left, fxR};
    bridge.tapAudioBlock(tapChans, (right != nullptr) ? 2 : 1, numSamples);

    const double elapsedMs = juce::Time::getMillisecondCounterHiRes() - t0;
    const double budgetMs = (static_cast<double>(numSamples) / sampleRate_) * 1000.0;
    const float cpuPct = (budgetMs > 0.01) ? static_cast<float>((elapsedMs / budgetMs) * 100.0) : 0.0f;

    publishSnapshotRt(left, fxR, numSamples, cpuPct);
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
                clearActiveNoteMapRt();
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

    const int ch = std::clamp(msg.getChannel() - 1, 0, 15);
    const auto scaleType = static_cast<suite::ScaleLockType>(std::clamp(rts.scaleLockType, 0, 11));

    if (msg.isNoteOn()) {
        const int rawNote = std::clamp(msg.getNoteNumber(), 0, 127);
        const int prevMapped = rtActiveNoteMap_[static_cast<size_t>(ch)][static_cast<size_t>(rawNote)];
        if (prevMapped >= 0) {
            updateHeldBitmaskRt(prevMapped, false);
            engine_.noteOff(prevMapped, 64);
        }
        const int note = suite::applyScaleLock(rawNote, rts.scaleLockRoot, scaleType);
        rtActiveNoteMap_[static_cast<size_t>(ch)][static_cast<size_t>(rawNote)] = static_cast<int8_t>(note);
        const int shapedVel = suite::shapeVelocity127(msg.getVelocity(), rts.velocityCurve);
        updateHeldBitmaskRt(note, true);
        engine_.noteOn(note, shapedVel);
    } else if (msg.isNoteOff()) {
        const int rawNote = std::clamp(msg.getNoteNumber(), 0, 127);
        const int prevMapped = rtActiveNoteMap_[static_cast<size_t>(ch)][static_cast<size_t>(rawNote)];
        const int note = (prevMapped >= 0) ? prevMapped : suite::applyScaleLock(rawNote, rts.scaleLockRoot, scaleType);
        rtActiveNoteMap_[static_cast<size_t>(ch)][static_cast<size_t>(rawNote)] = -1;
        updateHeldBitmaskRt(note, false);
        engine_.noteOff(note, msg.getVelocity());
    } else if (msg.isPitchWheel()) {
        rtPitchBend14_ = msg.getPitchWheelValue();
        engine_.setPitchBend((static_cast<float>(rtPitchBend14_) - 8192.0f) / 8192.0f);
    } else if (msg.isChannelPressure()) {
        const float rawAt = static_cast<float>(msg.getChannelPressureValue()) / 127.0f;
        engine_.setAftertouch(suite::shapeCurve01(rawAt, rts.aftertouchCurve));
    } else if (msg.isAftertouch()) {
        const float rawAt = static_cast<float>(msg.getAfterTouchValue()) / 127.0f;
        engine_.setAftertouch(suite::shapeCurve01(rawAt, rts.aftertouchCurve));
    } else if (msg.isController()) {
        const int cc = msg.getControllerNumber();
        const int val = msg.getControllerValue();
        if (cc == 120) {
            rtHeldLo_ = 0u;
            rtHeldHi_ = 0u;
            rtSustain_ = false;
            clearActiveNoteMapRt();
            engine_.allSoundOff();
            postFx_.reset();
            limiter_.reset();
            return;
        }
        if (cc == 121) {
            rtPitchBend14_ = 8192;
            rtModWheel7_ = 0;
            rtSustain_ = false;
            engine_.setPitchBend(0.0f);
            engine_.setModWheel(0.0f);
            engine_.setBreath(0.0f);
            engine_.setFoot(0.0f);
            engine_.setExpression(1.0f);
            engine_.setSustainPedal(false);
            midiCc_.clearPerformance();
            return;
        }
        if (cc == 123) {
            rtHeldLo_ = 0u;
            rtHeldHi_ = 0u;
            rtSustain_ = false;
            clearActiveNoteMapRt();
            engine_.allNotesOff();
            return;
        }
        if (cc >= 120)
            return;

        if (midiCc_.applyCc(cc, val)) {
            if (cc == 64) {
                const bool down = rts.sustainInverted ? (val < 64) : (val >= 64);
                if (!down && rtSustain_) {
                    rtSustain_ = false;
                    engine_.setSustainPedal(false);
                }
            }
            return;
        }

        if (cc == 0) {
            rtBankMsb_ = val;
            return;
        }
        if (cc == 32) {
            rtBankLsb_ = val;
            return;
        }
        if (cc == 64) {
            const bool down = rts.sustainInverted ? (val < 64) : (val >= 64);
            rtSustain_ = down;
            engine_.setSustainPedal(down);
            return;
        }
        if (cc == 1) {
            rtModWheel7_ = val;
            engine_.setModWheel(static_cast<float>(val) / 127.0f);
            return;
        }
        if (cc == 2) {
            engine_.setBreath(static_cast<float>(val) / 127.0f);
            return;
        }
        if (cc == 4) {
            engine_.setFoot(static_cast<float>(val) / 127.0f);
            return;
        }
        if (cc == 11) {
            engine_.setExpression(static_cast<float>(val) / 127.0f);
        }
    } else if (msg.isProgramChange() && !rts.ignoreProgramChange) {
        pendingBankMsb_.store(rtBankMsb_, std::memory_order_relaxed);
        pendingBankLsb_.store(rtBankLsb_, std::memory_order_relaxed);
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
    rawParams_.applyToPatch(p, &midiCc_);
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
                                                   const juce::String& category,
                                                   bool saveAsNew,
                                                   const juce::String& preferredBankId) {
    zeta::ZetaPatch p = currentPatchSnapshot();
    const juce::String cleanName = (patchName.trim().isNotEmpty() ? patchName.trim() : currentPatchName()).substring(0, 23);
    std::memset(p.name, 0, sizeof(p.name));
    std::strncpy(p.name, cleanName.toRawUTF8(), sizeof(p.name) - 1);

    const juce::File root = userBanksRoot();
    root.createDirectory();

    juce::File targetFile;
    std::vector<zeta::ZetaPatch> toWrite;
    int savedSlot = 0;

    auto findFirstEmptyOrAppend = [](std::vector<zeta::ZetaPatch>& vec, const zeta::ZetaPatch& patch) -> int {
        for (size_t i = 0; i < vec.size(); ++i) {
            if (std::strcmp(vec[i].name, "---") == 0 || vec[i].name[0] == '\0') {
                vec[i] = patch;
                return static_cast<int>(i);
            }
        }
        if (static_cast<int>(vec.size()) < zeta::kFxbNumPrograms) {
            vec.push_back(patch);
            return static_cast<int>(vec.size()) - 1;
        }
        vec.back() = patch;
        return static_cast<int>(vec.size()) - 1;
    };

    {
        std::lock_guard<std::mutex> lk(bankMutex_);
        StoredBank* target = nullptr;
        if (preferredBankId.isNotEmpty()) {
            if (auto* pref = findBankMut(preferredBankId)) {
                if (pref->kind == suite::BankKind::User && !pref->readOnly && pref->sourceFile.hasFileExtension(".fxb"))
                    target = pref;
            }
        }
        if (target == nullptr && !saveAsNew) {
            if (auto* cur = findBankMut(currentBankId_)) {
                if (cur->kind == suite::BankKind::User && !cur->readOnly && cur->sourceFile.hasFileExtension(".fxb"))
                    target = cur;
            }
        }
        if (target == nullptr) {
            for (auto& b : banks_) {
                if (b.kind == suite::BankKind::User && !b.readOnly && b.sourceFile.hasFileExtension(".fxb")) {
                    target = &b;
                    break;
                }
            }
        }

        if (target != nullptr) {
            targetFile = target->sourceFile;
            if (!saveAsNew && target->id == currentBankId_
                && currentPatchIdx_ >= 0 && static_cast<size_t>(currentPatchIdx_) < target->patches.size()) {
                target->patches[static_cast<size_t>(currentPatchIdx_)] = p;
                savedSlot = currentPatchIdx_;
            } else {
                savedSlot = findFirstEmptyOrAppend(target->patches, p);
            }
            toWrite = target->patches;
        } else {
            targetFile = root.getChildFile("User_Bank.fxb");
            if (targetFile.existsAsFile()) {
                juce::String loadErr;
                zeta::ZetaFxb::loadFromFile(targetFile, toWrite, loadErr);
            }
            savedSlot = findFirstEmptyOrAppend(toWrite, p);
        }
    }

    juce::MemoryBlock mb;
    juce::String err;
    bool wroteOk = false;
    if (targetFile != juce::File() && zeta::ZetaFxb::saveBankFxb(toWrite, mb, err))
        wroteOk = targetFile.replaceWithData(mb.getData(), mb.getSize());

    juce::String savedBankId;
    {
        std::lock_guard<std::mutex> lk(bankMutex_);
        scanDiskUserBanks();
        for (const auto& b : banks_) {
            if (b.sourceFile == targetFile) {
                savedBankId = b.id;
                break;
            }
        }
        if (savedBankId.isNotEmpty()) {
            currentBankId_ = savedBankId;
            currentPatchIdx_ = savedSlot;
        }
    }

    basePatch_ = p;
    patchDirty_.store(false, std::memory_order_release);
    rebuildPatchManager();

    if (savedBankId.isNotEmpty() && category.isNotEmpty() && category != "All") {
        const auto uri = savedBankId + "::" + juce::String(savedSlot);
        auto meta = patchManager_.metadataFor(uri);
        meta.customCategory = category;
        patchManager_.setMetadata(uri, meta);
    }
    return wroteOk;
}

void OpenZetaProcessor::createUserBank(const juce::String& bankName) {
    const auto stem = suite::WavDragButton::sanitizeExportStem(bankName, "User Bank");
    const auto root = userBanksRoot();
    root.createDirectory();
    auto dst = root.getChildFile(stem + ".fxb");
    if (dst.existsAsFile())
        dst = root.getNonexistentChildFile(stem, ".fxb", true);

    std::vector<zeta::ZetaPatch> starter;
    auto initP = zeta::ZetaPatch::makeInit();
    std::memset(initP.name, 0, sizeof(initP.name));
    std::strncpy(initP.name, "01 User Zeta Saw", sizeof(initP.name) - 1);
    starter.push_back(initP);

    juce::MemoryBlock mb;
    juce::String err;
    if (zeta::ZetaFxb::saveBankFxb(starter, mb, err))
        dst.replaceWithData(mb.getData(), mb.getSize());

    rescanUserBanks();
    juce::String newId;
    {
        std::lock_guard<std::mutex> lk(bankMutex_);
        for (const auto& b : banks_) {
            if (b.sourceFile == dst) {
                newId = b.id;
                break;
            }
        }
    }
    if (newId.isNotEmpty())
        selectBankPatch(newId, 0);
}

void OpenZetaProcessor::renameUserBank(const juce::String& bankId, const juce::String& newName) {
    const auto clean = newName.trim();
    if (clean.isEmpty())
        return;

    juce::File oldFile;
    std::vector<zeta::ZetaPatch> patches;
    bool wasCurrent = false;
    {
        std::lock_guard<std::mutex> lk(bankMutex_);
        const auto* b = findBank(bankId);
        if (b == nullptr || b->readOnly || b->kind != suite::BankKind::User)
            return;
        oldFile = b->sourceFile;
        patches = b->patches;
        wasCurrent = (currentBankId_ == bankId);
    }

    const auto root = oldFile.existsAsFile() ? oldFile.getParentDirectory() : userBanksRoot();
    root.createDirectory();
    const auto newFile = root.getChildFile(suite::WavDragButton::sanitizeExportStem(clean, "User Bank") + ".fxb");
    juce::MemoryBlock mb;
    juce::String err;
    if (zeta::ZetaFxb::saveBankFxb(patches, mb, err) && newFile.replaceWithData(mb.getData(), mb.getSize())) {
        if (oldFile.existsAsFile() && oldFile != newFile)
            oldFile.deleteFile();
    }

    rescanUserBanks();
    if (wasCurrent) {
        std::lock_guard<std::mutex> lk(bankMutex_);
        for (const auto& b : banks_) {
            if (b.sourceFile == newFile) {
                currentBankId_ = b.id;
                break;
            }
        }
    }
}

void OpenZetaProcessor::duplicateUserBank(const juce::String& bankId) {
    std::vector<zeta::ZetaPatch> patches;
    juce::String baseName;
    {
        std::lock_guard<std::mutex> lk(bankMutex_);
        const auto* b = findBank(bankId);
        if (b == nullptr || b->patches.empty())
            return;
        patches = b->patches;
        baseName = b->name + " Copy";
    }

    const auto root = userBanksRoot();
    root.createDirectory();
    const auto stem = suite::WavDragButton::sanitizeExportStem(baseName, "User Bank Copy");
    auto dst = root.getChildFile(stem + ".fxb");
    if (dst.existsAsFile())
        dst = root.getNonexistentChildFile(stem, ".fxb", true);

    juce::MemoryBlock mb;
    juce::String err;
    if (zeta::ZetaFxb::saveBankFxb(patches, mb, err))
        dst.replaceWithData(mb.getData(), mb.getSize());
    rescanUserBanks();
}

void OpenZetaProcessor::deleteUserBank(const juce::String& bankId) {
    juce::File oldFile;
    bool wasCurrent = false;
    {
        std::lock_guard<std::mutex> lk(bankMutex_);
        const auto* b = findBank(bankId);
        if (b == nullptr || b->readOnly || b->kind != suite::BankKind::User)
            return;
        oldFile = b->sourceFile;
        wasCurrent = (currentBankId_ == bankId);
    }

    if (oldFile.existsAsFile())
        oldFile.deleteFile();

    rescanUserBanks();
    if (wasCurrent)
        selectBankPatch("alan_m_bank_a", 0);
}

void OpenZetaProcessor::renameUserPatch(const juce::String& bankId, int slotIndex, const juce::String& newName) {
    const auto clean = newName.trim().substring(0, 23);
    if (clean.isEmpty())
        return;

    juce::File fxbFile;
    juce::File singleFxp;
    std::vector<zeta::ZetaPatch> patches;
    zeta::ZetaPatch updatedSingle{};
    bool hasSingle = false;

    {
        std::lock_guard<std::mutex> lk(bankMutex_);
        auto* b = findBankMut(bankId);
        if (b == nullptr || b->readOnly || slotIndex < 0 || static_cast<size_t>(slotIndex) >= b->patches.size())
            return;
        auto& slot = b->patches[static_cast<size_t>(slotIndex)];
        std::memset(slot.name, 0, sizeof(slot.name));
        std::strncpy(slot.name, clean.toRawUTF8(), sizeof(slot.name) - 1);
        if (currentBankId_ == bankId && currentPatchIdx_ == slotIndex) {
            std::memset(basePatch_.name, 0, sizeof(basePatch_.name));
            std::strncpy(basePatch_.name, clean.toRawUTF8(), sizeof(basePatch_.name) - 1);
        }
        if (b->sourceFile.hasFileExtension(".fxb")) {
            fxbFile = b->sourceFile;
            patches = b->patches;
        } else if (static_cast<size_t>(slotIndex) < b->patchFiles.size()
                   && b->patchFiles[static_cast<size_t>(slotIndex)].hasFileExtension(".fxp")) {
            singleFxp = b->patchFiles[static_cast<size_t>(slotIndex)];
            updatedSingle = slot;
            hasSingle = true;
        }
    }

    juce::MemoryBlock mb;
    juce::String err;
    if (fxbFile != juce::File() && zeta::ZetaFxb::saveBankFxb(patches, mb, err))
        fxbFile.replaceWithData(mb.getData(), mb.getSize());
    else if (hasSingle && singleFxp != juce::File() && zeta::ZetaFxb::saveSingleFxp(updatedSingle, mb, err))
        singleFxp.replaceWithData(mb.getData(), mb.getSize());

    rebuildPatchManager();
}

void OpenZetaProcessor::duplicateUserPatch(const juce::String& bankId, int slotIndex) {
    juce::File fxbFile;
    std::vector<zeta::ZetaPatch> patches;
    {
        std::lock_guard<std::mutex> lk(bankMutex_);
        auto* b = findBankMut(bankId);
        if (b == nullptr || b->readOnly || slotIndex < 0 || static_cast<size_t>(slotIndex) >= b->patches.size())
            return;
        auto copy = b->patches[static_cast<size_t>(slotIndex)];
        const juce::String dupName = (juce::String::fromUTF8(copy.name).trim() + " Copy").substring(0, 23);
        std::memset(copy.name, 0, sizeof(copy.name));
        std::strncpy(copy.name, dupName.toRawUTF8(), sizeof(copy.name) - 1);

        b->patches.insert(b->patches.begin() + slotIndex + 1, copy);
        if (static_cast<int>(b->patches.size()) > zeta::kFxbNumPrograms)
            b->patches.resize(static_cast<size_t>(zeta::kFxbNumPrograms));

        if (b->sourceFile.hasFileExtension(".fxb")) {
            fxbFile = b->sourceFile;
            patches = b->patches;
        }
    }
    if (fxbFile != juce::File()) {
        juce::MemoryBlock mb;
        juce::String err;
        if (zeta::ZetaFxb::saveBankFxb(patches, mb, err))
            fxbFile.replaceWithData(mb.getData(), mb.getSize());
    }
    rebuildPatchManager();
}

void OpenZetaProcessor::deleteUserPatch(const juce::String& bankId, int slotIndex) {
    juce::File fxbFile;
    juce::File singleFxp;
    std::vector<zeta::ZetaPatch> patches;
    {
        std::lock_guard<std::mutex> lk(bankMutex_);
        auto* b = findBankMut(bankId);
        if (b == nullptr || b->readOnly || slotIndex < 0 || static_cast<size_t>(slotIndex) >= b->patches.size())
            return;
        if (b->sourceFile.hasFileExtension(".fxb")) {
            b->patches.erase(b->patches.begin() + slotIndex);
            b->patches.push_back(zeta::ZetaPatch::makeEmptySlot());
            bool anyActive = false;
            for (const auto& p : b->patches) {
                if (std::strcmp(p.name, "---") != 0 && p.name[0] != '\0') {
                    anyActive = true;
                    break;
                }
            }
            if (!anyActive) {
                auto starter = zeta::ZetaPatch::makeInit();
                std::memset(starter.name, 0, sizeof(starter.name));
                std::strncpy(starter.name, "01 User Zeta Saw", sizeof(starter.name) - 1);
                b->patches[0] = starter;
            }
            fxbFile = b->sourceFile;
            patches = b->patches;
            if (currentBankId_ == bankId)
                currentPatchIdx_ = std::clamp(currentPatchIdx_, 0, static_cast<int>(b->patches.size()) - 1);
        } else if (static_cast<size_t>(slotIndex) < b->patchFiles.size()) {
            singleFxp = b->patchFiles[static_cast<size_t>(slotIndex)];
        }
    }

    if (fxbFile != juce::File()) {
        juce::MemoryBlock mb;
        juce::String err;
        if (zeta::ZetaFxb::saveBankFxb(patches, mb, err))
            fxbFile.replaceWithData(mb.getData(), mb.getSize());
        rebuildPatchManager();
    } else if (singleFxp.existsAsFile()) {
        singleFxp.deleteFile();
        rescanUserBanks();
    }
}

void OpenZetaProcessor::copyPatchToClipboard() {
    clipboardPatch_ = currentPatchSnapshot();
    hasClipboardPatch_ = true;
}

void OpenZetaProcessor::pastePatchFromClipboard() {
    if (!hasClipboardPatch_)
        return;
    applyPatchOnMessageThread(clipboardPatch_, false, true);
}

bool OpenZetaProcessor::importPresetOrBankFile(const juce::File& file, juce::String& outMessage) {
    if (!file.existsAsFile()) {
        outMessage = "File does not exist";
        return false;
    }

    const auto root = userBanksRoot();
    root.createDirectory();

    if (file.hasFileExtension(".zip")) {
        const auto tmp = patchManager_.zipCacheDirectory().getChildFile(
            "imp_" + juce::String::toHexString(static_cast<juce::int64>(file.getFullPathName().hashCode64())));
        std::vector<juce::File> extracted;
        suite::PatchBankManager::extractZipToFolder(file, tmp, extracted, ".fxb;.fxp");
        int importedFiles = 0;
        juce::File lastDest;
        for (const auto& ef : extracted) {
            std::vector<zeta::ZetaPatch> checkLoaded;
            juce::String checkErr;
            if (!zeta::ZetaFxb::loadFromFile(ef, checkLoaded, checkErr) || checkLoaded.empty())
                continue;
            const auto dst = root.getChildFile(ef.getFileName());
            if (ef.copyFileTo(dst)) {
                lastDest = dst;
                ++importedFiles;
            }
        }
        if (importedFiles > 0) {
            rescanUserBanks();
            juce::String targetBankId;
            {
                std::lock_guard<std::mutex> lk(bankMutex_);
                for (const auto& b : banks_) {
                    if (b.sourceFile == lastDest) {
                        targetBankId = b.id;
                        break;
                    }
                }
            }
            if (targetBankId.isNotEmpty())
                selectBankPatch(targetBankId, 0);
            outMessage = "Imported " + juce::String(importedFiles) + " file(s) from " + file.getFileName();
            return true;
        }
    }

    std::vector<zeta::ZetaPatch> loaded;
    juce::String err;
    if (!zeta::ZetaFxb::loadFromFile(file, loaded, err) || loaded.empty()) {
        outMessage = err.isNotEmpty() ? err : "Failed to import preset bank";
        return false;
    }

    const juce::String baseName = file.getFileNameWithoutExtension().trim();
    const juce::File persistedFile = (loaded.size() > 1u)
        ? root.getChildFile(juce::File::createLegalFileName(baseName.isNotEmpty() ? baseName : "Imported_Bank") + ".fxb")
        : root.getChildFile(juce::File::createLegalFileName(baseName.isNotEmpty() ? baseName : "Imported_Patch") + ".fxp");
    {
        juce::MemoryBlock mb;
        juce::String saveErr;
        if (loaded.size() > 1u && zeta::ZetaFxb::saveBankFxb(loaded, mb, saveErr))
            persistedFile.replaceWithData(mb.getData(), mb.getSize());
        else if (loaded.size() == 1u && zeta::ZetaFxb::saveSingleFxp(loaded[0], mb, saveErr))
            persistedFile.replaceWithData(mb.getData(), mb.getSize());
    }

    int firstActiveIdx = 0;
    for (size_t i = 0; i < loaded.size(); ++i) {
        if (!suite::isInitPatchName(juce::String::fromUTF8(loaded[i].name))) {
            firstActiveIdx = static_cast<int>(i);
            break;
        }
    }

    rescanUserBanks();
    juce::String selectedBankId;
    {
        std::lock_guard<std::mutex> lk(bankMutex_);
        for (const auto& b : banks_) {
            if (b.sourceFile == persistedFile) {
                selectedBankId = b.id;
                break;
            }
        }
        if (selectedBankId.isEmpty()) {
            for (const auto& b : banks_) {
                if (b.id == "user_root_fxps") {
                    selectedBankId = b.id;
                    for (size_t i = 0; i < b.patchFiles.size(); ++i) {
                        if (b.patchFiles[i] == persistedFile) {
                            firstActiveIdx = static_cast<int>(i);
                            break;
                        }
                    }
                    break;
                }
            }
        }
    }

    if (selectedBankId.isNotEmpty())
        selectBankPatch(selectedBankId, firstActiveIdx);
    outMessage = "Loaded " + juce::String(loaded.size()) + " slots from " + file.getFileName();
    return true;
}

bool OpenZetaProcessor::exportCurrentBankFxb(const juce::File& file, juce::String& outMessage) const {
    return exportBankByIdFxb(currentBankId(), file, outMessage);
}

bool OpenZetaProcessor::exportBankByIdFxb(const juce::String& bankId,
                                          const juce::File& file,
                                          juce::String& outMessage) const {
    std::vector<zeta::ZetaPatch> patches;
    bool isActiveBank = false;
    {
        std::lock_guard<std::mutex> lk(bankMutex_);
        const auto* b = findBank(bankId.isEmpty() ? currentBankId_ : bankId);
        if (b != nullptr) {
            patches = b->patches;
            isActiveBank = (b->id == currentBankId_);
        }
    }
    if (patches.empty())
        patches.push_back(currentPatchSnapshot());
    else if (isActiveBank && currentPatchIdx_ >= 0 && static_cast<size_t>(currentPatchIdx_) < patches.size())
        patches[static_cast<size_t>(currentPatchIdx_)] = currentPatchSnapshot();

    juce::MemoryBlock mb;
    if (!zeta::ZetaFxb::saveBankFxb(patches, mb, outMessage))
        return false;
    file.getParentDirectory().createDirectory();
    if (!file.replaceWithData(mb.getData(), mb.getSize())) {
        outMessage = "Failed to write .fxb file";
        return false;
    }
    outMessage = "Saved Zeta .fxb bank to " + file.getFileName();
    return true;
}

bool OpenZetaProcessor::exportUserBanksZip(const juce::File& zipFile) const {
    std::vector<std::pair<juce::String, juce::File>> diskFiles;
    std::vector<std::pair<juce::String, juce::MemoryBlock>> memFiles;

    if (patchManager_.databaseFile().existsAsFile())
        diskFiles.emplace_back("patch-db.json", patchManager_.databaseFile());

    {
        std::lock_guard<std::mutex> lk(bankMutex_);
        for (const auto& b : banks_) {
            if (b.kind != suite::BankKind::User || b.patches.empty())
                continue;
            juce::MemoryBlock mb;
            juce::String err;
            if (zeta::ZetaFxb::saveBankFxb(b.patches, mb, err))
                memFiles.emplace_back("UserBanks/" + suite::WavDragButton::sanitizeExportStem(b.name, "User_Bank") + ".fxb", std::move(mb));
        }
        if (memFiles.empty()) {
            const auto cur = currentPatchSnapshot();
            juce::MemoryBlock mb;
            juce::String err;
            if (zeta::ZetaFxb::saveSingleFxp(cur, mb, err)) {
                const auto nm = juce::String::fromUTF8(cur.name).trim();
                memFiles.emplace_back("UserBanks/" + suite::WavDragButton::sanitizeExportStem(nm, "Zeta_Patch") + ".fxp",
                                      std::move(mb));
            }
        }
    }
    return suite::PatchBankManager::writeZipPack(zipFile, diskFiles, memFiles);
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
    settings_.rt.masterVolumeDb = db;
    limiter_.setMasterVolumeDb(db);
    rtSettingsBuf_.publish(settings_.rt);
}

void OpenZetaProcessor::setLimiterMode(int mode) {
    settings_.rt.limiterMode = std::clamp(mode, 0, 3);
    limiter_.setMode(suite::SafetyLimiter::effectiveMode(settings_.rt.limiterMode, settings_.rt.zeroLatencyMode));
    rtSettingsBuf_.publish(settings_.rt);
    setLatencySamples(limiter_.latencySamples());
}

void OpenZetaProcessor::applyExtendedSettings(const suite::ExtendedSettings& s) {
    settings_ = s;
    keyboardVisible_.store(settings_.keyboardVisible, std::memory_order_relaxed);
    masterLocked_.store(settings_.rt.lockMasterSection, std::memory_order_relaxed);
    limiter_.setMode(suite::SafetyLimiter::effectiveMode(settings_.rt.limiterMode, settings_.rt.zeroLatencyMode));
    limiter_.setMasterVolumeDb(settings_.rt.masterVolumeDb);
    limiter_.setCeilingDb(settings_.rt.limiterCeilingDb);

    tuningTable_.resetTo12Tet(settings_.rt.masterTuneA4Hz, settings_.rt.masterTuneCents);
    bool customLoaded = false;
    if (settings_.tunFilePath.isNotEmpty() && juce::File(settings_.tunFilePath).existsAsFile()) {
        customLoaded = tuningTable_.loadTunText(juce::File(settings_.tunFilePath).loadFileAsString().toStdString());
    } else if (settings_.sclFilePath.isNotEmpty() && juce::File(settings_.sclFilePath).existsAsFile()) {
        const auto kbmTxt = (settings_.kbmFilePath.isNotEmpty() && juce::File(settings_.kbmFilePath).existsAsFile())
            ? juce::File(settings_.kbmFilePath).loadFileAsString().toStdString()
            : std::string{};
        customLoaded = tuningTable_.loadSclText(juce::File(settings_.sclFilePath).loadFileAsString().toStdString(), kbmTxt);
    }
    std::array<float, 128> notes{};
    for (int n = 0; n < 128; ++n)
        notes[static_cast<size_t>(n)] = static_cast<float>(tuningTable_.noteToMidiFloat(n, nullptr));
    tuningBuf_.publish(notes);
    customTuningLoaded_.store(customLoaded, std::memory_order_release);

    rtSettingsBuf_.publish(settings_.rt);
    setLatencySamples(limiter_.latencySamples());
    if (lastSession_ != nullptr)
        lastSession_->markDirty();
}

void OpenZetaProcessor::syncPendingProgramChange() {
    const int pc = pendingProgramChange_.exchange(-1, std::memory_order_acq_rel);
    if (pc < 0)
        return;
    const int msb = pendingBankMsb_.load(std::memory_order_relaxed);
    const int lsb = pendingBankLsb_.load(std::memory_order_relaxed);
    juce::String targetBank = currentBankId();
    if (msb >= 0 && lsb >= 0) {
        const auto mapped = patchManager_.resolveMidiBank(msb, lsb);
        if (mapped.isNotEmpty())
            targetBank = mapped;
    }
    selectBankPatch(targetBank, pc);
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
    previewEng.setUnisonParams(unisonRefs_.readWithCc(midiCc_));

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
    if (auto extXml = settings_.toXml())
        root->addChildElement(extXml.release());

    copyXmlToBinary(*root, destData);
}

void OpenZetaProcessor::setStateInformation(const void* data, int sizeInBytes) {
    if (lastSession_ != nullptr && lastSession_->shouldIgnoreIncomingState())
        return;

    std::unique_ptr<juce::XmlElement> root(getXmlFromBinary(data, sizeInBytes));
    if (root == nullptr || !root->hasTagName("OpenZetaPluginState"))
        return;

    {
        std::unique_ptr<suite::LastSessionState::ScopedSuppression> suppressGuard;
        if (lastSession_ != nullptr)
            suppressGuard = std::make_unique<suite::LastSessionState::ScopedSuppression>(lastSession_->suppressMarkingDirty());

        const juce::String pName = root->getStringAttribute("patchName", "Init Zeta Saw");
        std::memset(basePatch_.name, 0, sizeof(basePatch_.name));
        std::strncpy(basePatch_.name, pName.toRawUTF8(), sizeof(basePatch_.name) - 1);

        {
            std::lock_guard<std::mutex> lk(bankMutex_);
            currentBankId_ = root->getStringAttribute("bankId", "alan_m_bank_a");
            currentPatchIdx_ = root->getIntAttribute("patchIdx", 0);
        }

        if (const auto* extXml = root->getChildByName("OpenAMExtendedSettings")) {
            settings_.fromXml(extXml);
            applyExtendedSettings(settings_);
        }

        if (!isMasterLocked()) {
            setMasterVolumeDb(static_cast<float>(root->getDoubleAttribute("masterDb", 0.0)));
            setLimiterMode(root->getIntAttribute("limiterMode", settings_.rt.limiterMode));
        }
        setMasterLocked(root->getBoolAttribute("masterLocked", isMasterLocked()));
        setKeyboardVisible(root->getBoolAttribute("keyboardVisible", settings_.keyboardVisible));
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
    }

    if (lastSession_ != nullptr)
        lastSession_->onExternalStateRestored();
}

} // namespace zeta_plugin

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() {
    return new zeta_plugin::OpenZetaProcessor();
}
