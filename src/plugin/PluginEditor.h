// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "plugin/PluginProcessor.h"
#include "suite/AnalogUnisonStrip.h"
#include "suite/ExtendedSettingsDialog.h"
#include "suite/PatchBrowserComponent.h"
#include "suite/SuiteToolbar.h"
#include "ui/ZetaTheme.h"
#include "ui/ZetaWidgets.h"

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <memory>
#include <vector>

namespace zeta_plugin {

class OpenZetaEditor final : public juce::AudioProcessorEditor,
                             public juce::FileDragAndDropTarget,
                             private juce::Timer {
public:
    static constexpr int kLogicalW = 1240;
    static constexpr int kLogicalHWithKeys = 836;
    static constexpr int kLogicalHNoKeys   = 740;

    explicit OpenZetaEditor(OpenZetaProcessor& processor);
    ~OpenZetaEditor() override;

    void setWorkstationTab(int tab0or1);
    int workstationTab() const noexcept { return activeTab_; }

    void setSelectedOsc(int osc0to5);
    int selectedOsc() const noexcept { return selectedOsc_; }

    void setSelectedEg(int eg0to7);
    void setSelectedLfo(int lfo0to7);

    void setKeyboardVisible(bool visible);
    void setZoomScale(float scale);

    void openPatchBrowser();
    void closePatchBrowser();
    void openSettingsDialog();
    void closeSettingsDialog();
    void setSettingsTabIndex(int idx);

    void refreshFromProcessorNow();
    zeta_ui::ZetaPerformanceDeck& performanceDeck() noexcept { return *perfDeck_; }
    suite::PatchBrowserComponent* patchBrowser() noexcept { return patchBrowser_.get(); }
    bool isPatchBrowserOpen() const noexcept { return patchBrowser_ != nullptr && patchBrowser_->isVisible(); }
    suite::SuiteToolbar& toolbar() noexcept { return *toolbar_; }

    // Automated UI overlap & tooltip audit used by OpenZetaShot and test_zeta_ui (returns empty string on PASS).
    juce::String runGeometryAndTooltipAudit();

    void paint(juce::Graphics& g) override;
    void paintOverChildren(juce::Graphics& g) override;
    void resized() override;
    void focusLost(FocusChangeType cause) override;
    bool keyPressed(const juce::KeyPress& key) override;

    bool isInterestedInFileDrag(const juce::StringArray& files) override;
    void fileDragEnter(const juce::StringArray& files, int x, int y) override;
    void fileDragExit(const juce::StringArray& files) override;
    void filesDropped(const juce::StringArray& files, int x, int y) override;

private:
    class StageComponent final : public juce::Component {
    public:
        explicit StageComponent(OpenZetaEditor& owner) : owner_(owner) { setOpaque(true); }
        void paint(juce::Graphics& g) override { owner_.paintStageBackground(g); }
    private:
        OpenZetaEditor& owner_;
    };

    class SynthPageComponent final : public juce::Component {
    public:
        explicit SynthPageComponent(OpenZetaEditor& owner) : owner_(owner) {}
        void paint(juce::Graphics& g) override { owner_.paintSynthPageCards(g); }
    private:
        OpenZetaEditor& owner_;
    };

    class MatrixFxPageComponent final : public juce::Component {
    public:
        explicit MatrixFxPageComponent(OpenZetaEditor& owner) : owner_(owner) {}
        void paint(juce::Graphics& g) override { owner_.paintMatrixFxPageCards(g); }
    private:
        OpenZetaEditor& owner_;
    };

    void timerCallback() override;
    void buildToolbarAndHeader();
    void buildSynthPage();
    void buildMatrixFxPage();
    void layoutLogicalStage();
    void updateWindowGeometry(float desiredScale);
    void paintStageBackground(juce::Graphics& g) const;
    void paintSynthPageCards(juce::Graphics& g) const;
    void paintMatrixFxPageCards(juce::Graphics& g) const;
    void showParamContextMenu(const juce::String& paramId, juce::Component& anchor);
    void resetCurrentOscShapers();
    void flattenGraphicEq();
    void promptImportBankFile();
    void promptExportFxbOrFxpMenu();
    void promptExportBankFxb(bool exportWholeBank = true, const juce::String& bankId = {});
    void promptExportZipPack();
    void promptLoadUserWav();
    void updateHoverBarFromCursor();
    void applyScrollWheelSetting(bool enabled);
    void syncQwertyKeys();
    void releaseAllQwertyNotes();
    int currentLogicalHeight() const noexcept;

    OpenZetaProcessor& proc_;
    zeta::ZetaWaveLibrary previewWaveLib_;

    StageComponent stage_{*this};
    std::unique_ptr<suite::SuiteToolbar> toolbar_;
    suite::HoverInfoBar hoverBar_;

    // Header Global Controls
    std::unique_ptr<zeta_ui::ZetaParamCombo> polyModeCombo_;
    std::unique_ptr<zeta_ui::ZetaRotaryKnob> maxVoicesKnob_;
    std::unique_ptr<zeta_ui::ZetaRotaryKnob> glideKnob_;
    std::unique_ptr<zeta_ui::ZetaRotaryKnob> bendUpKnob_;
    std::unique_ptr<zeta_ui::ZetaRotaryKnob> bendDownKnob_;
    std::unique_ptr<zeta_ui::ZetaRotaryKnob> mainLvlKnob_;
    std::unique_ptr<zeta_ui::ZetaActionButton> importFxbBtn_;
    std::unique_ptr<zeta_ui::ZetaActionButton> loadWavBtn_;
    std::unique_ptr<zeta_ui::ZetaActionButton> tabSynthBtn_;
    std::unique_ptr<zeta_ui::ZetaActionButton> tabMatrixFxBtn_;

    // ========================================================================
    // View 0: SYNTH & WAVESHAPER
    // ========================================================================
    SynthPageComponent synthPage_{*this};

    // 6-Oscillator & 14-Waveshaper Deck
    std::array<std::unique_ptr<zeta_ui::ZetaActionButton>, zeta::kNumOscs> oscTabs_{};
    std::unique_ptr<zeta_ui::ZetaActionButton> resetShapersBtn_;
    std::unique_ptr<zeta_ui::ZetaParamCombo> oscWaveCombo_;
    std::unique_ptr<zeta_ui::ZetaParamCombo> oscModeCombo_;
    std::unique_ptr<zeta_ui::ZetaParamCombo> oscGroupCombo_;
    std::array<std::unique_ptr<zeta_ui::ZetaRotaryKnob>, 7> oscKnobs_{};
    std::unique_ptr<zeta_ui::ZetaWaveSpectrumScope> oscScope_;
    std::array<std::unique_ptr<zeta_ui::ZetaVerticalFader>, zeta::kNumShapers> shaperFaders_{};

    // Dual 36 dB Separation Filters & Analog Unison
    std::unique_ptr<zeta_ui::ZetaParamCombo> fltRoutingCombo_;
    std::unique_ptr<zeta_ui::ZetaFilterResponseScope> filterScope_;
    std::array<std::unique_ptr<zeta_ui::ZetaParamCombo>, 2> fltTypeCombos_{};
    std::array<std::array<std::unique_ptr<zeta_ui::ZetaRotaryKnob>, 6>, 2> fltKnobs_{};
    std::unique_ptr<suite::AnalogUnisonStrip> unisonStrip_;

    // 8x 6-Stage Sloped Envelopes
    std::array<std::unique_ptr<zeta_ui::ZetaActionButton>, zeta::kNumEgs> egTabs_{};
    std::unique_ptr<zeta_ui::ZetaParamCombo> egCurveCombo_;
    std::unique_ptr<zeta_ui::ZetaEnvelopeScope> egScope_;
    std::array<std::unique_ptr<zeta_ui::ZetaVerticalFader>, 8> egFaders_{};

    // 8x Dual-Wave Morphing LFOs
    std::array<std::unique_ptr<zeta_ui::ZetaActionButton>, zeta::kNumLfos> lfoTabs_{};
    std::unique_ptr<zeta_ui::ZetaParamCombo> lfoWave1Combo_;
    std::unique_ptr<zeta_ui::ZetaParamCombo> lfoWave2Combo_;
    std::unique_ptr<zeta_ui::ZetaParamCombo> lfoCombineCombo_;
    std::unique_ptr<zeta_ui::ZetaLfoMorphScope> lfoScope_;
    std::array<std::unique_ptr<zeta_ui::ZetaRotaryKnob>, 6> lfoKnobs_{};

    // 2D X-Y Morph Pad & Arpeggiator
    std::unique_ptr<zeta_ui::ZetaXyMorphPad> xyPad_;
    std::unique_ptr<zeta_ui::ZetaActionButton> arpOnBtn_;
    std::unique_ptr<zeta_ui::ZetaParamCombo> arpModeCombo_;
    std::unique_ptr<zeta_ui::ZetaParamCombo> arpSyncCombo_;
    std::array<std::unique_ptr<zeta_ui::ZetaRotaryKnob>, 3> arpKnobs_{};

    // ========================================================================
    // View 1: MATRIX & MASTER FX
    // ========================================================================
    MatrixFxPageComponent matrixFxPage_{*this};

    struct MatrixRowUi {
        std::unique_ptr<zeta_ui::ZetaParamCombo> src;
        std::unique_ptr<zeta_ui::ZetaMatrixBar> minBar;
        std::unique_ptr<zeta_ui::ZetaMatrixBar> amtBar;
        std::unique_ptr<zeta_ui::ZetaParamCombo> curve;
        std::unique_ptr<zeta_ui::ZetaParamCombo> ctrl;
        std::unique_ptr<zeta_ui::ZetaParamCombo> dst;
    };
    std::array<MatrixRowUi, zeta::kNumModRows> matrixRows_{};

    // 6-Stage Mastering FX + 7-Band Graphic EQ + 30-Curve Simulator
    std::unique_ptr<zeta_ui::ZetaParamCombo> distModeCombo_;
    std::array<std::unique_ptr<zeta_ui::ZetaRotaryKnob>, 3> distKnobs_{};

    std::unique_ptr<zeta_ui::ZetaParamCombo> modModeCombo_;
    std::array<std::unique_ptr<zeta_ui::ZetaRotaryKnob>, 5> modKnobs_{};

    std::unique_ptr<zeta_ui::ZetaParamCombo> compModeCombo_;
    std::array<std::unique_ptr<zeta_ui::ZetaRotaryKnob>, 3> compKnobs_{};

    std::unique_ptr<zeta_ui::ZetaParamCombo> dlyModeCombo_;
    std::unique_ptr<zeta_ui::ZetaParamCombo> dlySyncLCombo_;
    std::unique_ptr<zeta_ui::ZetaParamCombo> dlySyncRCombo_;
    std::array<std::unique_ptr<zeta_ui::ZetaRotaryKnob>, 4> dlyKnobs_{};

    std::unique_ptr<zeta_ui::ZetaParamCombo> revModeCombo_;
    std::array<std::unique_ptr<zeta_ui::ZetaRotaryKnob>, 5> revKnobs_{};

    std::unique_ptr<zeta_ui::ZetaParamCombo> eqModeCombo_;
    std::unique_ptr<zeta_ui::ZetaParamCombo> cabSimCombo_;
    std::unique_ptr<zeta_ui::ZetaActionButton> eqFlatBtn_;
    std::array<std::unique_ptr<zeta_ui::ZetaVerticalFader>, zeta::kNumEqBands> eqFaders_{};
    std::unique_ptr<zeta_ui::ZetaEqSimScope> eqSimScope_;

    // Bottom Collapsible Performance Deck
    std::unique_ptr<zeta_ui::ZetaPerformanceDeck> perfDeck_;

    // Overlays & Utilities
    std::unique_ptr<suite::PatchBrowserComponent> patchBrowser_;
    std::unique_ptr<suite::ExtendedSettingsDialog> settingsDialog_;
    std::unique_ptr<juce::FileChooser> fileChooser_;
    std::unique_ptr<juce::TooltipWindow> tooltipWindow_;
    juce::ComponentBoundsConstrainer constrainer_;

    int activeTab_ = 0;
    int lastFxLedMask_ = -1;
    int selectedOsc_ = 0;
    int selectedEg_ = 0;
    int selectedLfo_ = 0;
    float zoomScale_ = 1.0f;
    bool inResizeGuard_ = false;
    bool browserAuditionActive_ = false;
    bool dragOver_ = false;
    std::array<bool, 25> qwertyDown_{};
    juce::String statusBanner_;
    int statusBannerTicks_ = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(OpenZetaEditor)
};

} // namespace zeta_plugin
