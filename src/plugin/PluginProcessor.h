// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "dsp/ZetaEngine.h"
#include "plugin/ZetaParams.h"
#include "preset/ZetaFxb.h"
#include "suite/AbSlots.h"
#include "suite/AnalogUnisonStrip.h"
#include "suite/ExtendedSettings.h"
#include "suite/ExtendedSettingsDialog.h"
#include "suite/LastSessionState.h"
#include "suite/LockFreeQueue.h"
#include "suite/MidiCcMapping.h"
#include "suite/ParameterUndo.h"
#include "suite/PatchBankManager.h"
#include "suite/PostFxRack.h"
#include "suite/SafetyLimiter.h"
#include "suite/StandaloneAudioBridge.h"

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <vector>

namespace zeta_plugin {

struct ProcessorOptions {
    bool disableLastSession = false;
    juce::File isolatedDataDir;
};

struct UiSnapshot {
    float peakL = 0.0f;
    float peakR = 0.0f;
    float grDb = 0.0f;
    bool clipped = false;
    int activeVoices = 0;
    float cpuPct = 0.0f;

    uint64_t heldNotesLo = 0u;
    uint64_t heldNotesHi = 0u;
    int pitchBend14 = 8192;
    int modWheel7 = 0;
    bool sustainDown = false;

    std::array<float, 256> outputScope{};
    std::array<std::array<float, zeta::ZetaShapedWavetable::kPreviewPoints>, zeta::kNumOscs> oscWaves{};
    std::array<std::array<float, zeta::ZetaShapedWavetable::kSpectrumBars>, zeta::kNumOscs> oscSpecs{};
};

class OpenZetaProcessor final : public juce::AudioProcessor,
                                private juce::AudioProcessorValueTreeState::Listener {
public:
    static ProcessorOptions& globalDefaultOptions() noexcept;

    OpenZetaProcessor();
    explicit OpenZetaProcessor(const ProcessorOptions& opts);
    ~OpenZetaProcessor() override;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) override;
    void processBlockBypassed(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return true; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 24.0; } // Finite tail (SUITE-022)

    int getNumPrograms() override;
    int getCurrentProgram() override;
    void setCurrentProgram(int index) override;
    const juce::String getProgramName(int index) override;
    void changeProgramName(int index, const juce::String& newName) override;

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    // UI -> Audio lock-free MIDI & wave commands
    void sendUiNoteOn(int midiNote, int velocity) noexcept;
    void sendUiNoteOff(int midiNote) noexcept;
    void sendUiPitchBend(int value14) noexcept;
    void sendUiModWheel(int value7) noexcept;
    void sendUiSustain(bool down) noexcept;
    void triggerPanic() noexcept;

    // Preset, Bank & User Wave management (Message Thread)
    void selectBankPatch(const juce::String& bankId, int slotIdx);
    void stepPatch(int delta);
    void loadInitPatch();
    void loadMutatedPatch(float amount01);
    void revertCurrentPatch();
    bool saveCurrentPatchToUserBank(const juce::String& patchName,
                                    const juce::String& category,
                                    bool saveAsNew,
                                    const juce::String& preferredBankId = {});
    void createUserBank(const juce::String& bankName);
    void renameUserBank(const juce::String& bankId, const juce::String& newName);
    void duplicateUserBank(const juce::String& bankId);
    void deleteUserBank(const juce::String& bankId);
    void renameUserPatch(const juce::String& bankId, int slotIndex, const juce::String& newName);
    void duplicateUserPatch(const juce::String& bankId, int slotIndex);
    void deleteUserPatch(const juce::String& bankId, int slotIndex);
    void copyPatchToClipboard();
    void pastePatchFromClipboard();
    void rescanUserBanks();
    bool importPresetOrBankFile(const juce::File& file, juce::String& outMessage);
    bool exportCurrentBankFxb(const juce::File& file, juce::String& outMessage) const;
    bool exportBankByIdFxb(const juce::String& bankId, const juce::File& file, juce::String& outMessage) const;
    bool exportCurrentPatchFxp(const juce::File& file, juce::String& outMessage) const;
    bool exportUserBanksZip(const juce::File& zipFile) const;
    bool loadUserWavFile(int slot0to5, const juce::File& wavFile, juce::String& outMessage);

    // Suite toolbar actions
    void selectAbSlot(int slot);
    void copyAbSlot();
    int activeAbSlot() const noexcept { return abSlots_.activeSlot(); }
    void undoEdit();
    void redoEdit();
    bool canUndo() const noexcept { return undo_.canUndo(); }
    bool canRedo() const noexcept { return undo_.canRedo(); }
    void pushUndoSnapshot(const juce::String& label = {});

    void setMasterVolumeDb(float db);
    float masterVolumeDb() const noexcept { return limiter_.masterVolumeDb(); }
    void setLimiterMode(int mode);
    int limiterMode() const noexcept { return static_cast<int>(limiter_.mode()); }
    void setMasterLocked(bool locked) noexcept {
        masterLocked_.store(locked, std::memory_order_relaxed);
        settings_.rt.lockMasterSection = locked;
    }
    bool isMasterLocked() const noexcept { return masterLocked_.load(std::memory_order_relaxed); }

    void setKeyboardVisible(bool visible) noexcept {
        keyboardVisible_.store(visible, std::memory_order_relaxed);
        settings_.keyboardVisible = visible;
    }
    bool isKeyboardVisible() const noexcept { return keyboardVisible_.load(std::memory_order_relaxed); }

    void setActiveTab(int tab0or1) noexcept { activeTab_.store(std::clamp(tab0or1, 0, 1), std::memory_order_relaxed); }
    int activeTab() const noexcept { return activeTab_.load(std::memory_order_relaxed); }

    void applyExtendedSettings(const suite::ExtendedSettings& s);
    const suite::ExtendedSettings& extendedSettings() const noexcept { return settings_; }
    suite::ExtendedSettings& extendedSettings() noexcept { return settings_; }
    void saveDefaultSettings();
    void syncPendingProgramChange();

    juce::File renderPreviewWavClip();
    juce::File renderPreviewMidiClip();

    const UiSnapshot& readUiSnapshot() noexcept { return snapshotBuf_.read(); }
    zeta::ZetaPatch currentPatchSnapshot() const;
    juce::String currentPatchName() const;
    juce::String currentBankId() const;
    int currentPatchIndex() const noexcept { return currentPatchIdx_; }
    bool isPatchDirty() const noexcept { return patchDirty_.load(std::memory_order_relaxed); }

    // Showcase state helper for deterministic screenshot rendering
    void setShowcaseState(uint64_t heldLo, uint64_t heldHi, int bend14, int mod7);

    juce::AudioProcessorValueTreeState& apvts() noexcept { return apvts_; }
    MidiCcMapping& midiCc() noexcept { return midiCc_; }
    suite::PatchBankManager& patchManager() noexcept { return patchManager_; }
    const suite::MtsEspClient& mtsClient() const noexcept { return mtsClient_; }

private:
    struct UiCmd {
        enum class Type : uint8_t {
            NoteOn = 0,
            NoteOff,
            PitchBend,
            ModWheel,
            Sustain,
            Panic
        };
        Type type = Type::Panic;
        uint8_t a = 0;
        uint8_t b = 0;
        int16_t v16 = 0;
    };

    struct StoredBank {
        juce::String id;
        juce::String name;
        suite::BankKind kind = suite::BankKind::Factory;
        bool readOnly = true;
        bool fromDiskScan = false;
        juce::File sourceFile;
        std::vector<zeta::ZetaPatch> patches;
        std::vector<juce::File> patchFiles;
    };

    void initBanksAndDefaultPatch();
    void scanDiskUserBanks();
    void rebuildPatchManager();
    const StoredBank* findBank(const juce::String& id) const noexcept;
    StoredBank* findBankMut(const juce::String& id) noexcept;
    void applyPatchOnMessageThread(const zeta::ZetaPatch& p, bool markClean, bool recordUndo);
    juce::MemoryBlock captureAbState() const;
    void restoreAbState(const juce::MemoryBlock& mb);
    void parameterChanged(const juce::String& parameterID, float newValue) override;
    void drainUiCommandsRt() noexcept;
    void processMidiEventRt(const juce::MidiMessage& msg) noexcept;
    void updateHeldBitmaskRt(int note, bool down) noexcept;
    void publishSnapshotRt(const float* outL, const float* outR, int numSamples, float cpuPct) noexcept;
    juce::File appDataDir() const;
    juce::File userBanksRoot() const;

    ProcessorOptions opts_;
    juce::AudioProcessorValueTreeState apvts_;
    RawParamTable rawParams_;
    suite::AnalogUnisonParamRefs unisonRefs_;

    MidiCcMapping midiCc_;
    suite::ExtendedSettings settings_;
    suite::TuningTable tuningTable_;
    suite::MtsEspClient mtsClient_;
    suite::PatchBankManager patchManager_;
    suite::AbCompareSlots abSlots_;
    suite::StateUndoManager undo_;
    std::unique_ptr<suite::LastSessionState> lastSession_;

    zeta::ZetaEngine engine_;
    suite::PostFxRack postFx_;
    suite::SafetyLimiter limiter_;

    suite::SpscRing<UiCmd, 256> uiQueue_;
    suite::TripleBuffer<UiSnapshot> snapshotBuf_;
    suite::TripleBuffer<suite::RtSettings> rtSettingsBuf_;
    suite::TripleBuffer<std::array<float, 128>> tuningBuf_;
    std::atomic<bool> customTuningLoaded_{false};

    mutable std::mutex bankMutex_;
    std::vector<StoredBank> banks_;
    juce::String currentBankId_{"alan_m_bank_a"};
    int currentPatchIdx_ = 0;
    zeta::ZetaPatch basePatch_;
    zeta::ZetaPatch clipboardPatch_;
    bool hasClipboardPatch_ = false;
    std::vector<juce::String> registeredParamIds_;

    std::atomic<bool> suppressListener_{false};
    std::atomic<bool> patchDirty_{false};
    std::atomic<bool> masterLocked_{false};
    std::atomic<bool> keyboardVisible_{true};
    std::atomic<int> activeTab_{0};
    std::atomic<int> pendingBankMsb_{-1};
    std::atomic<int> pendingBankLsb_{-1};
    std::atomic<int> pendingProgramChange_{-1};

    // Audio-thread state
    double sampleRate_ = 48000.0;
    uint64_t rtHeldLo_ = 0u;
    uint64_t rtHeldHi_ = 0u;
    std::array<std::array<int8_t, 128>, 16> rtActiveNoteMap_{};
    bool bypassReleased_ = false;
    int rtPitchBend14_ = 8192;
    int rtModWheel7_ = 0;
    int rtBankMsb_ = 0;
    int rtBankLsb_ = 0;
    bool rtSustain_ = false;
    bool showcaseFrozen_ = false;
    std::array<float, 256> rtScopeRing_{};
    int rtScopeWrite_ = 0;

    void clearActiveNoteMapRt() noexcept;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(OpenZetaProcessor)
};

} // namespace zeta_plugin
