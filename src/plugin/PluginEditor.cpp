// SPDX-License-Identifier: MPL-2.0
#include "plugin/PluginEditor.h"

#include <algorithm>
#include <cmath>

namespace zeta_plugin {

namespace {

using zeta_ui::ZetaActionButton;
using zeta_ui::ZetaFonts;
using zeta_ui::ZetaMatrixBar;
using zeta_ui::ZetaPalette;
using zeta_ui::ZetaParamCombo;
using zeta_ui::ZetaRotaryKnob;
using zeta_ui::ZetaVerticalFader;

constexpr const char* kOscKnobSuffixes[7] = {"oct", "semi", "fine", "phase", "bus", "pan", "level"};
constexpr const char* kOscKnobLabels[7]   = {"OCT", "SEMI", "FINE", "PHASE", "BUS 1/2", "PAN", "LEVEL"};
constexpr const char* kOscKnobTips[7]     = {
    "Oscillator Octave transpose (-5..+5 octaves)",
    "Oscillator Semitone transpose (-12..+12 semitones)",
    "Oscillator Fine pitch detune (-100..+100 cents)",
    "Oscillator initial Phase & MULTI 8-saw stereo detune width",
    "Continuous Filter Bus routing (0% = Filter 1 .. 100% = Filter 2)",
    "Oscillator Stereo Pan (-100% Left .. +100% Right)",
    "Oscillator Output Level"
};

constexpr const char* kShaperShortLabels[14] = {
    "WARP", "TWIST", "MULT", "WIN", "DRIVE", "WAVE", "OFFS",
    "SHRNK", "SYNC", "BITS", "SYM", "DC", "HPF", "LPF"
};

constexpr const char* kEgShortNames[8] = {"EG 1", "EG 2", "EG 3", "EG 4", "EG 5", "EG 6", "AMP", "PITCH"};
constexpr const char* kEgFaderSuffixes[8] = {
    "delay", "attack", "slope_time", "slope_level", "decay", "sustain", "release", "amount"
};
constexpr const char* kEgFaderLabels[8] = {"DLY", "ATK", "SLP T", "SLP L", "DEC", "SUS", "REL", "AMT"};

constexpr const char* kLfoShortNames[8] = {"LFO 1", "LFO 2", "LFO 3", "LFO 4", "LFO 5", "LFO 6", "GLB 1", "GLB 2"};
constexpr const char* kLfoKnobSuffixes[6] = {"morph", "speed", "sync", "phase", "delay", "fade"};
constexpr const char* kLfoKnobLabels[6]   = {"MORPH", "RATE", "SYNC", "PHASE", "DELAY", "FADE"};

constexpr const char* kEqBandLabels[7] = {"63", "160", "400", "1k", "2.5k", "6.3k", "16k"};

struct QwertyKey {
    int code;
    int midiNote;
};

constexpr QwertyKey kQwertyMap[25] = {
    {'Z', 48}, {'S', 49}, {'X', 50}, {'D', 51}, {'C', 52}, {'V', 53}, {'G', 54},
    {'B', 55}, {'H', 56}, {'N', 57}, {'J', 58}, {'M', 59},
    {'Q', 60}, {'2', 61}, {'W', 62}, {'3', 63}, {'E', 64}, {'R', 65}, {'5', 66},
    {'T', 67}, {'6', 68}, {'Y', 69}, {'7', 70}, {'U', 71}, {'I', 72}
};

juce::String compactOscBadgeName(int waveIdx, int oscMode) {
    if (waveIdx <= 0)
        return "OFF";
    juce::String s(zeta::waveformName(waveIdx));
    s = s.replace("Vintage ", "Vnt ")
         .replace("Pure ", "")
         .replace("Double ", "Dbl ")
         .replace("Super Harmonic ", "SupHrm ")
         .replace("Warm Tri-Saw", "Tri-Saw")
         .replace("Hollow Pulse", "Hol Pls")
         .replace("String Ensemble", "Strings")
         .replace("Vocal Choir ", "Choir ")
         .replace("Throat Formant", "Throat")
         .replace("Filtered Noise", "Flt Nse")
         .replace("White Noise", "Wht Nse")
         .replace("Metallic ", "Metal ")
         .replace("Formant ", "Frmt ")
         .replace("Drawbar ", "Org ")
         .replace("AcidReso ", "Acid ")
         .replace("User Wave ", "User ");
    if (oscMode == 4 || oscMode == 5)
        return "8x " + s.substring(0, 6).trimEnd();
    return (s.length() > 9) ? s.substring(0, 9).trimEnd() : s;
}

} // namespace

OpenZetaEditor::OpenZetaEditor(OpenZetaProcessor& processor)
    : juce::AudioProcessorEditor(&processor),
      proc_(processor) {
    setOpaque(true);
    setWantsKeyboardFocus(true);
    addAndMakeVisible(stage_);

    activeTab_ = proc_.activeTab();

    buildToolbarAndHeader();
    buildSynthPage();
    buildMatrixFxPage();

    perfDeck_ = std::make_unique<zeta_ui::ZetaPerformanceDeck>(proc_);
    stage_.addAndMakeVisible(*perfDeck_);

    hoverBar_.setTheme(suite::ToolbarTheme::forTheme(proc_.extendedSettings().theme, ZetaPalette::amber));
    hoverBar_.clearInfo();
    stage_.addAndMakeVisible(hoverBar_);

    // Populate patch name immediately in constructor (SUITE-035)
    toolbar_->setPatchDisplay(proc_.currentPatchName(), proc_.isPatchDirty());
    toolbar_->setKeyboardVisibleState(proc_.isKeyboardVisible());
    toolbar_->setMasterState(proc_.masterVolumeDb(), proc_.limiterMode(), proc_.isMasterLocked());
    toolbar_->setPostFxActive(proc_.extendedSettings().rt.postFx.enabled);

    setWorkstationTab(activeTab_);
    setSelectedOsc(0);
    setSelectedEg(zeta::kEgAmpIdx);
    setSelectedLfo(0);

    const auto& ext = proc_.extendedSettings();
    if (ext.tooltipsEnabled)
        tooltipWindow_ = std::make_unique<juce::TooltipWindow>(this, 320);
    applyScrollWheelSetting(ext.scrollWheelEnabled);

    zoomScale_ = std::clamp(ext.uiScale > 0.1f ? ext.uiScale : 1.0f, 0.5f, 2.0f);
    setConstrainer(&constrainer_);
    setResizable(true, true);
    updateWindowGeometry(zoomScale_);

    refreshFromProcessorNow();
    startTimerHz(30);
}

OpenZetaEditor::~OpenZetaEditor() {
    stopTimer();
    releaseAllQwertyNotes();
    if (browserAuditionActive_) {
        browserAuditionActive_ = false;
        proc_.sendUiNoteOff(60);
    }
    if (perfDeck_ != nullptr)
        perfDeck_->releaseActiveInputs();
    juce::PopupMenu::dismissAllActiveMenus();
    fileChooser_.reset();
    settingsDialog_.reset();
    patchBrowser_.reset();
    tooltipWindow_.reset();
    setConstrainer(nullptr);
}

int OpenZetaEditor::currentLogicalHeight() const noexcept {
    int h = proc_.isKeyboardVisible() ? kLogicalHWithKeys : kLogicalHNoKeys;
    if (!proc_.extendedSettings().hoverBarEnabled)
        h -= suite::HoverInfoBar::kBarHeight;
    return h;
}

void OpenZetaEditor::showParamContextMenu(const juce::String& paramId, juce::Component& anchor) {
    proc_.midiCc().showMenu(paramId, anchor);
}

void OpenZetaEditor::buildToolbarAndHeader() {
    suite::SuiteToolbar::Callbacks cb;
    cb.onOpenBrowser = [this]() { openPatchBrowser(); };
    cb.onPrevPatch = [this]() { proc_.stepPatch(-1); refreshFromProcessorNow(); };
    cb.onNextPatch = [this]() { proc_.stepPatch(1); refreshFromProcessorNow(); };
    cb.onUndo = [this]() { proc_.undoEdit(); refreshFromProcessorNow(); };
    cb.onRedo = [this]() { proc_.redoEdit(); refreshFromProcessorNow(); };
    cb.onSelectAb = [this](int slot) { proc_.selectAbSlot(slot); refreshFromProcessorNow(); };
    cb.onCopyAb = [this]() { proc_.copyAbSlot(); refreshFromProcessorNow(); };
    cb.onPanic = [this]() {
        proc_.triggerPanic();
        releaseAllQwertyNotes();
        if (perfDeck_ != nullptr)
            perfDeck_->releaseActiveInputs();
    };
    cb.onMasterVolumeChanged = [this](float db) { proc_.setMasterVolumeDb(db); };
    cb.onLimiterModeChanged = [this](int mode) { proc_.setLimiterMode(mode); };
    cb.onMasterLockToggled = [this](bool locked) { proc_.setMasterLocked(locked); };
    cb.onTogglePostFx = [this]() {
        auto s = proc_.extendedSettings();
        s.rt.postFx.enabled = !s.rt.postFx.enabled;
        proc_.applyExtendedSettings(s);
        toolbar_->setPostFxActive(s.rt.postFx.enabled);
    };
    cb.onZoomSelected = [this](float scale) { setZoomScale(scale); };
    cb.onToggleKeyboard = [this]() { setKeyboardVisible(!proc_.isKeyboardVisible()); };
    cb.onOpenSettings = [this]() { openSettingsDialog(); };
    cb.onRenderWav = [this]() { return proc_.renderPreviewWavClip(); };
    cb.onRenderMidi = [this]() { return proc_.renderPreviewMidiClip(); };

    toolbar_ = std::make_unique<suite::SuiteToolbar>(std::move(cb), true, true, true);
    toolbar_->setTheme(suite::ToolbarTheme::forTheme(proc_.extendedSettings().theme, ZetaPalette::amber));
    stage_.addAndMakeVisible(*toolbar_);

    auto menuCb = [this](const juce::String& id, juce::Component& c) { showParamContextMenu(id, c); };

    polyModeCombo_ = std::make_unique<ZetaParamCombo>(
        proc_.apvts(), "poly_mode", "Voice Polyphony Mode (Polyphonic, Mono Retrigger, Mono Legato)", menuCb);
    stage_.addAndMakeVisible(*polyModeCombo_);

    maxVoicesKnob_ = std::make_unique<ZetaRotaryKnob>(
        proc_.apvts(), "max_voices", "VOICES", "Maximum Polyphony Voices (1..32)", menuCb, ZetaPalette::cyan);
    stage_.addAndMakeVisible(*maxVoicesKnob_);

    glideKnob_ = std::make_unique<ZetaRotaryKnob>(
        proc_.apvts(), "glide_time", "GLIDE", "Portamento / Pitch Glide Time", menuCb, ZetaPalette::cyan);
    stage_.addAndMakeVisible(*glideKnob_);

    bendUpKnob_ = std::make_unique<ZetaRotaryKnob>(
        proc_.apvts(), "bend_up", "BEND+", "Pitch Bend Wheel Up Range (0..+24 semitones)", menuCb, ZetaPalette::emerald);
    stage_.addAndMakeVisible(*bendUpKnob_);

    bendDownKnob_ = std::make_unique<ZetaRotaryKnob>(
        proc_.apvts(), "bend_down", "BEND-", "Pitch Bend Wheel Down Range (0..-24 semitones)", menuCb, ZetaPalette::emerald);
    stage_.addAndMakeVisible(*bendDownKnob_);

    mainLvlKnob_ = std::make_unique<ZetaRotaryKnob>(
        proc_.apvts(), "main_level", "VOICE", "Patch Voice Output Trim Level", menuCb, ZetaPalette::amber);
    stage_.addAndMakeVisible(*mainLvlKnob_);

    importFxbBtn_ = std::make_unique<ZetaActionButton>(
        "LOAD .FXB", "Import a Zeta .fxb bank, .fxp preset, or .zip soundbank archive", ZetaPalette::amber);
    importFxbBtn_->onClick = [this]() { promptImportBankFile(); };
    stage_.addAndMakeVisible(*importFxbBtn_);

    loadWavBtn_ = std::make_unique<ZetaActionButton>(
        "USER .WAV", "Load a custom single-cycle .wav waveform into User Wave Slots 1..6", ZetaPalette::cyan);
    loadWavBtn_->onClick = [this]() { promptLoadUserWav(); };
    stage_.addAndMakeVisible(*loadWavBtn_);

    tabSynthBtn_ = std::make_unique<ZetaActionButton>(
        "SYNTH & SHAPERS", "Show 6-Oscillator 14-Waveshaper Deck, Dual 36 dB Filters, Envelopes, LFOs & X-Y Pad",
        ZetaPalette::amber);
    tabSynthBtn_->onClick = [this]() { setWorkstationTab(0); };
    stage_.addAndMakeVisible(*tabSynthBtn_);

    tabMatrixFxBtn_ = std::make_unique<ZetaActionButton>(
        "MATRIX & FX", "Show 16-Row Curved Modulation Matrix, 6-Stage Mastering FX & 7-Band Graphic EQ / Simulator",
        ZetaPalette::cyan);
    tabMatrixFxBtn_->onClick = [this]() { setWorkstationTab(1); };
    stage_.addAndMakeVisible(*tabMatrixFxBtn_);
}

void OpenZetaEditor::buildSynthPage() {
    stage_.addAndMakeVisible(synthPage_);
    auto menuCb = [this](const juce::String& id, juce::Component& c) { showParamContextMenu(id, c); };

    // 1. 6-Oscillator & 14-Waveshaper Deck
    for (int o = 0; o < zeta::kNumOscs; ++o) {
        auto btn = std::make_unique<ZetaActionButton>(
            "OSC " + juce::String(o + 1),
            "Select Oscillator " + juce::String(o + 1) + " for waveform and 14-stage FFT waveshaper editing",
            ZetaPalette::amber);
        btn->setHasLedDot(true, o == 0);
        btn->onClick = [this, o]() { setSelectedOsc(o); };
        synthPage_.addAndMakeVisible(*btn);
        oscTabs_[static_cast<size_t>(o)] = std::move(btn);
    }

    resetShapersBtn_ = std::make_unique<ZetaActionButton>(
        "RST", "Reset all 14 waveshaper sliders on the selected oscillator to neutral", ZetaPalette::amber);
    resetShapersBtn_->onClick = [this]() { resetCurrentOscShapers(); };
    synthPage_.addAndMakeVisible(*resetShapersBtn_);

    oscWaveCombo_ = std::make_unique<ZetaParamCombo>(
        proc_.apvts(), oscParamId(0, "wave"), "Oscillator single-cycle base waveform (60 factory + 6 user .wav slots)", menuCb);
    oscModeCombo_ = std::make_unique<ZetaParamCombo>(
        proc_.apvts(), oscParamId(0, "mode"), "Oscillator phase/unison mode (NSYNC..FMULTI 8-saw stereo stack)", menuCb, ZetaPalette::cyan);
    oscGroupCombo_ = std::make_unique<ZetaParamCombo>(
        proc_.apvts(), oscParamId(0, "group"), "Circular inter-oscillator modulation group (ADD, RING, SYNC, PM, FM)", menuCb, ZetaPalette::emerald);
    synthPage_.addAndMakeVisible(*oscWaveCombo_);
    synthPage_.addAndMakeVisible(*oscModeCombo_);
    synthPage_.addAndMakeVisible(*oscGroupCombo_);

    for (int k = 0; k < 7; ++k) {
        const bool bip = (k == 0 || k == 1 || k == 2 || k == 5);
        const juce::Colour col = (k == 4) ? ZetaPalette::cyan : ZetaPalette::amber;
        oscKnobs_[static_cast<size_t>(k)] = std::make_unique<ZetaRotaryKnob>(
            proc_.apvts(), oscParamId(0, kOscKnobSuffixes[k]), kOscKnobLabels[k], kOscKnobTips[k], menuCb, col, bip);
        synthPage_.addAndMakeVisible(*oscKnobs_[static_cast<size_t>(k)]);
    }

    oscScope_ = std::make_unique<zeta_ui::ZetaWaveSpectrumScope>();
    synthPage_.addAndMakeVisible(*oscScope_);

    for (int s = 0; s < zeta::kNumShapers; ++s) {
        const bool bip = (s == 10 || s == 11); // Symmetry & DC Adjust center at 50%
        const juce::Colour col = (s >= 12) ? ZetaPalette::cyan : (bip ? ZetaPalette::emerald : ZetaPalette::amber);
        const juce::String tip = juce::String("Waveshaper ") + juce::String(s + 1) + ": " + zeta::shaperName(s)
                               + " (real-time 2048-pt FFT bandlimited mip-map transformation)";
        shaperFaders_[static_cast<size_t>(s)] = std::make_unique<ZetaVerticalFader>(
            proc_.apvts(), oscShaperParamId(0, s), kShaperShortLabels[s], tip, menuCb, col, bip);
        synthPage_.addAndMakeVisible(*shaperFaders_[static_cast<size_t>(s)]);
    }

    // 2. Dual 36 dB Multimode Separation Filters + Analog Unison
    fltRoutingCombo_ = std::make_unique<ZetaParamCombo>(
        proc_.apvts(), "flt_routing", "Dual Filter topology: Parallel (Bus 1 || Bus 2) or Serial (Filter 1 -> Filter 2, up to 72 dB/oct)",
        menuCb, ZetaPalette::cyan);
    synthPage_.addAndMakeVisible(*fltRoutingCombo_);

    filterScope_ = std::make_unique<zeta_ui::ZetaFilterResponseScope>();
    synthPage_.addAndMakeVisible(*filterScope_);

    static constexpr const char* kFltSuffixes[6] = {"cutoff", "reso", "sep", "pan", "level", "limiter"};
    static constexpr const char* kFltLabels[6]   = {"CUTOFF", "RESO", "SEP", "PAN", "LEVEL", "LIMIT"};
    static constexpr const char* kFltTips[6]     = {
        "Filter Cutoff frequency (20 Hz .. 20 kHz)",
        "Filter Resonance / Q emphasis",
        "Stage Separation frequency offset (-2..+2 octaves twin resonant formant peaks)",
        "Filter Stereo Output Pan",
        "Filter Output Gain",
        "Per-filter Analog Stage Soft Limiter / Drive"
    };

    for (int f = 0; f < 2; ++f) {
        const juce::Colour col = (f == 0) ? ZetaPalette::amber : ZetaPalette::cyan;
        fltTypeCombos_[static_cast<size_t>(f)] = std::make_unique<ZetaParamCombo>(
            proc_.apvts(), fltParamId(f, "type"),
            "Filter " + juce::String(f + 1) + " Mode (Off, 12/24/36 dB LPF, HPF, BPF, Notch, 36 dB Formant, Reso Comb)",
            menuCb, col);
        synthPage_.addAndMakeVisible(*fltTypeCombos_[static_cast<size_t>(f)]);

        for (int k = 0; k < 6; ++k) {
            const bool bip = (k == 2 || k == 3);
            fltKnobs_[static_cast<size_t>(f)][static_cast<size_t>(k)] = std::make_unique<ZetaRotaryKnob>(
                proc_.apvts(), fltParamId(f, kFltSuffixes[k]), kFltLabels[k],
                "Filter " + juce::String(f + 1) + " " + kFltTips[k], menuCb, col, bip);
            synthPage_.addAndMakeVisible(*fltKnobs_[static_cast<size_t>(f)][static_cast<size_t>(k)]);
        }
    }

    suite::AnalogUnisonStrip::Theme uniTheme;
    uniTheme.layout = suite::AnalogUnisonStrip::LayoutKind::WideStrip;
    uniTheme.controlKind = suite::AnalogUnisonStrip::ControlKind::HorizontalFader;
    uniTheme.wellTop = ZetaPalette::subCardBg;
    uniTheme.wellBot = ZetaPalette::oledBg;
    uniTheme.wellBorder = ZetaPalette::cardBorder;
    uniTheme.ruleCol = ZetaPalette::amber;
    uniTheme.btnOnTop = ZetaPalette::amber;
    uniTheme.btnOnBot = ZetaPalette::amberDim;
    uniTheme.analogOnTop = ZetaPalette::cyan;
    uniTheme.analogOnBot = ZetaPalette::cyanDim;
    uniTheme.trackFill = ZetaPalette::amber;
    uniTheme.capAccent = ZetaPalette::amberBright;

    unisonStrip_ = std::make_unique<suite::AnalogUnisonStrip>(proc_.apvts(), uniTheme);
    unisonStrip_->fontProvider = [](float h, bool mono) {
        return mono ? ZetaFonts::instance().mono(h) : ZetaFonts::instance().labelBold(h);
    };
    unisonStrip_->onParamContextMenu = [this](const juce::String& id, juce::Component& anchor, const juce::MouseEvent&) {
        showParamContextMenu(id, anchor);
    };
    unisonStrip_->onParamGroupMenu = [this](const std::vector<juce::String>& ids) {
        proc_.midiCc().showMenu(ids, *unisonStrip_);
    };
    unisonStrip_->onUndoCheckpoint = [this](const char* lbl) { proc_.pushUndoSnapshot(lbl); };
    synthPage_.addAndMakeVisible(*unisonStrip_);

    // 3. 8x 6-Stage Sloped Envelopes
    for (int e = 0; e < zeta::kNumEgs; ++e) {
        auto btn = std::make_unique<ZetaActionButton>(
            kEgShortNames[e],
            juce::String("Select ") + kEgShortNames[e] + " 6-stage sloped envelope generator",
            (e == zeta::kEgAmpIdx) ? ZetaPalette::emerald : ZetaPalette::amber);
        btn->onClick = [this, e]() { setSelectedEg(e); };
        synthPage_.addAndMakeVisible(*btn);
        egTabs_[static_cast<size_t>(e)] = std::move(btn);
    }

    egCurveCombo_ = std::make_unique<ZetaParamCombo>(
        proc_.apvts(), egParamId(0, "curve"), "Envelope stage curvature law (Linear, Exponential, Convex)", menuCb);
    synthPage_.addAndMakeVisible(*egCurveCombo_);

    egScope_ = std::make_unique<zeta_ui::ZetaEnvelopeScope>();
    synthPage_.addAndMakeVisible(*egScope_);

    for (int k = 0; k < 8; ++k) {
        const bool bip = (k == 7);
        egFaders_[static_cast<size_t>(k)] = std::make_unique<ZetaVerticalFader>(
            proc_.apvts(), egParamId(0, kEgFaderSuffixes[k]), kEgFaderLabels[k],
            juce::String("Envelope ") + kEgFaderLabels[k] + " stage control", menuCb, ZetaPalette::amber, bip);
        synthPage_.addAndMakeVisible(*egFaders_[static_cast<size_t>(k)]);
    }

    // 4. 8x Dual-Wave Morphing LFOs
    for (int l = 0; l < zeta::kNumLfos; ++l) {
        auto btn = std::make_unique<ZetaActionButton>(
            kLfoShortNames[l],
            juce::String("Select ") + kLfoShortNames[l] + " dual-waveform morphing LFO",
            ZetaPalette::cyan);
        btn->onClick = [this, l]() { setSelectedLfo(l); };
        synthPage_.addAndMakeVisible(*btn);
        lfoTabs_[static_cast<size_t>(l)] = std::move(btn);
    }

    lfoWave1Combo_ = std::make_unique<ZetaParamCombo>(
        proc_.apvts(), lfoParamId(0, "wave1"), "LFO Waveform 1 selection", menuCb, ZetaPalette::cyan);
    lfoWave2Combo_ = std::make_unique<ZetaParamCombo>(
        proc_.apvts(), lfoParamId(0, "wave2"), "LFO Waveform 2 selection", menuCb, ZetaPalette::cyan);
    lfoCombineCombo_ = std::make_unique<ZetaParamCombo>(
        proc_.apvts(), lfoParamId(0, "combine"), "LFO Wave 1 & Wave 2 mathematical combine mode (Time Morph, Add, Sub, Mul, Min, Max)",
        menuCb, ZetaPalette::cyan);
    synthPage_.addAndMakeVisible(*lfoWave1Combo_);
    synthPage_.addAndMakeVisible(*lfoWave2Combo_);
    synthPage_.addAndMakeVisible(*lfoCombineCombo_);

    lfoScope_ = std::make_unique<zeta_ui::ZetaLfoMorphScope>(previewWaveLib_);
    synthPage_.addAndMakeVisible(*lfoScope_);

    for (int k = 0; k < 6; ++k) {
        lfoKnobs_[static_cast<size_t>(k)] = std::make_unique<ZetaRotaryKnob>(
            proc_.apvts(), lfoParamId(0, kLfoKnobSuffixes[k]), kLfoKnobLabels[k],
            juce::String("LFO ") + kLfoKnobLabels[k] + " control", menuCb, ZetaPalette::cyan, false);
        synthPage_.addAndMakeVisible(*lfoKnobs_[static_cast<size_t>(k)]);
    }

    // 5. 2D X-Y Morph Pad & Arpeggiator
    xyPad_ = std::make_unique<zeta_ui::ZetaXyMorphPad>(proc_.apvts(), menuCb);
    synthPage_.addAndMakeVisible(*xyPad_);

    arpOnBtn_ = std::make_unique<ZetaActionButton>(
        "ARP ENABLE", "Enable tempo-synced MIDI Arpeggiator", ZetaPalette::emerald);
    arpOnBtn_->setHasLedDot(true, false);
    arpOnBtn_->onContextMenu = [this](juce::Component& c) { showParamContextMenu("arp_on", c); };
    arpOnBtn_->onClick = [this]() {
        if (proc_.midiCc().isLocked("arp_on"))
            return;
        if (auto* p = proc_.apvts().getParameter("arp_on")) {
            p->beginChangeGesture();
            p->setValueNotifyingHost(p->getValue() >= 0.5f ? 0.0f : 1.0f);
            p->endChangeGesture();
        }
        refreshFromProcessorNow();
    };
    synthPage_.addAndMakeVisible(*arpOnBtn_);

    arpModeCombo_ = std::make_unique<ZetaParamCombo>(
        proc_.apvts(), "arp_mode", "Arpeggiator pattern direction (Up, Down, Up/Down, Random, Chord)", menuCb, ZetaPalette::emerald);
    arpSyncCombo_ = std::make_unique<ZetaParamCombo>(
        proc_.apvts(), "arp_sync", "Arpeggiator host tempo division", menuCb, ZetaPalette::emerald);
    synthPage_.addAndMakeVisible(*arpModeCombo_);
    synthPage_.addAndMakeVisible(*arpSyncCombo_);

    arpKnobs_[0] = std::make_unique<ZetaRotaryKnob>(
        proc_.apvts(), "arp_octaves", "OCT", "Arpeggiator Octave span (1..4 octaves)", menuCb, ZetaPalette::emerald);
    arpKnobs_[1] = std::make_unique<ZetaRotaryKnob>(
        proc_.apvts(), "arp_gate", "GATE", "Arpeggiator Note Gate duration", menuCb, ZetaPalette::emerald);
    arpKnobs_[2] = std::make_unique<ZetaRotaryKnob>(
        proc_.apvts(), "arp_swing", "SWING", "Arpeggiator rhythmic Swing amount", menuCb, ZetaPalette::emerald);
    for (auto& k : arpKnobs_)
        synthPage_.addAndMakeVisible(*k);
}

void OpenZetaEditor::buildMatrixFxPage() {
    stage_.addChildComponent(matrixFxPage_);
    auto menuCb = [this](const juce::String& id, juce::Component& c) { showParamContextMenu(id, c); };

    // 1. 16-Row Curved Modulation Matrix
    for (int r = 0; r < zeta::kNumModRows; ++r) {
        auto& row = matrixRows_[static_cast<size_t>(r)];
        const juce::String rLbl = "Mod Matrix Row " + juce::String(r + 1) + " ";

        row.src = std::make_unique<ZetaParamCombo>(
            proc_.apvts(), modParamId(r, "src"), rLbl + "Modulation Source (35 sources)", menuCb, ZetaPalette::amber);
        row.minBar = std::make_unique<ZetaMatrixBar>(
            proc_.apvts(), modParamId(r, "min"), rLbl + "Minimum Range floor", menuCb, ZetaPalette::cyan, false);
        row.amtBar = std::make_unique<ZetaMatrixBar>(
            proc_.apvts(), modParamId(r, "amt"), rLbl + "Bipolar Modulation Depth (-100%..+100%)", menuCb, ZetaPalette::amber, true);
        row.curve = std::make_unique<ZetaParamCombo>(
            proc_.apvts(), modParamId(r, "curve"), rLbl + "Transfer Curve Law (16 curves: Linear, Exp, Log, S-Curve, Step)", menuCb, ZetaPalette::cyan);
        row.ctrl = std::make_unique<ZetaParamCombo>(
            proc_.apvts(), modParamId(r, "ctrl"), rLbl + "Secondary Control Scaler (ModWheel, Velocity, Aftertouch, X-Y)", menuCb, ZetaPalette::emerald);
        row.dst = std::make_unique<ZetaParamCombo>(
            proc_.apvts(), modParamId(r, "dst"), rLbl + "Modulation Destination (87 synth, waveshaper, filter & FX targets)", menuCb, ZetaPalette::amber);

        matrixFxPage_.addAndMakeVisible(*row.src);
        matrixFxPage_.addAndMakeVisible(*row.minBar);
        matrixFxPage_.addAndMakeVisible(*row.amtBar);
        matrixFxPage_.addAndMakeVisible(*row.curve);
        matrixFxPage_.addAndMakeVisible(*row.ctrl);
        matrixFxPage_.addAndMakeVisible(*row.dst);
    }

    // 2. 6-Stage Mastering FX Rack + 7-Band Graphic EQ + 30-Curve Cabinet Simulator
    distModeCombo_ = std::make_unique<ZetaParamCombo>(
        proc_.apvts(), "dist_mode", "Stage 1 Distortion / Decimator algorithm", menuCb, ZetaPalette::coral);
    matrixFxPage_.addAndMakeVisible(*distModeCombo_);
    distKnobs_[0] = std::make_unique<ZetaRotaryKnob>(proc_.apvts(), "dist_drive", "DRIVE", "Distortion Drive / Crush amount", menuCb, ZetaPalette::coral);
    distKnobs_[1] = std::make_unique<ZetaRotaryKnob>(proc_.apvts(), "dist_tone",  "TONE",  "Distortion Post-Filter Tone", menuCb, ZetaPalette::coral);
    distKnobs_[2] = std::make_unique<ZetaRotaryKnob>(proc_.apvts(), "dist_level", "LEVEL", "Distortion Stage Output Level", menuCb, ZetaPalette::coral);
    for (auto& k : distKnobs_) matrixFxPage_.addAndMakeVisible(*k);

    modModeCombo_ = std::make_unique<ZetaParamCombo>(
        proc_.apvts(), "mod_mode", "Stage 2 Modulator mode (Mono/Stereo/6-Voice Chorus, Flanger, Quad Phaser)", menuCb, ZetaPalette::cyan);
    matrixFxPage_.addAndMakeVisible(*modModeCombo_);
    modKnobs_[0] = std::make_unique<ZetaRotaryKnob>(proc_.apvts(), "mod_rate",  "RATE",  "Modulator LFO Rate", menuCb, ZetaPalette::cyan);
    modKnobs_[1] = std::make_unique<ZetaRotaryKnob>(proc_.apvts(), "mod_depth", "DEPTH", "Modulator Sweep Depth", menuCb, ZetaPalette::cyan);
    modKnobs_[2] = std::make_unique<ZetaRotaryKnob>(proc_.apvts(), "mod_fbk",   "FBK",   "Modulator Feedback", menuCb, ZetaPalette::cyan);
    modKnobs_[3] = std::make_unique<ZetaRotaryKnob>(proc_.apvts(), "mod_tone",  "TONE",  "Modulator High-Frequency Tone", menuCb, ZetaPalette::cyan);
    modKnobs_[4] = std::make_unique<ZetaRotaryKnob>(proc_.apvts(), "mod_mix",   "MIX",   "Modulator Dry/Wet Mix", menuCb, ZetaPalette::cyan);
    for (auto& k : modKnobs_) matrixFxPage_.addAndMakeVisible(*k);

    compModeCombo_ = std::make_unique<ZetaParamCombo>(
        proc_.apvts(), "comp_mode", "Stage 3 Mastering Compressor speed mode (Off, Fast, Medium, Slow)", menuCb, ZetaPalette::emerald);
    matrixFxPage_.addAndMakeVisible(*compModeCombo_);
    compKnobs_[0] = std::make_unique<ZetaRotaryKnob>(proc_.apvts(), "comp_thresh", "THRESH", "Compressor Threshold", menuCb, ZetaPalette::emerald);
    compKnobs_[1] = std::make_unique<ZetaRotaryKnob>(proc_.apvts(), "comp_ratio",  "RATIO",  "Compressor Ratio", menuCb, ZetaPalette::emerald);
    compKnobs_[2] = std::make_unique<ZetaRotaryKnob>(proc_.apvts(), "comp_gain",   "GAIN",   "Compressor Makeup Gain", menuCb, ZetaPalette::emerald);
    for (auto& k : compKnobs_) matrixFxPage_.addAndMakeVisible(*k);

    dlyModeCombo_ = std::make_unique<ZetaParamCombo>(
        proc_.apvts(), "dly_mode", "Stage 4 Stereo Tempo Delay routing (Off, Mono, Stereo, Ping-Pong, Cross)", menuCb, ZetaPalette::amber);
    dlySyncLCombo_ = std::make_unique<ZetaParamCombo>(
        proc_.apvts(), "dly_sync_l", "Left Delay channel tempo division", menuCb, ZetaPalette::amber);
    dlySyncRCombo_ = std::make_unique<ZetaParamCombo>(
        proc_.apvts(), "dly_sync_r", "Right Delay channel tempo division", menuCb, ZetaPalette::amber);
    matrixFxPage_.addAndMakeVisible(*dlyModeCombo_);
    matrixFxPage_.addAndMakeVisible(*dlySyncLCombo_);
    matrixFxPage_.addAndMakeVisible(*dlySyncRCombo_);
    dlyKnobs_[0] = std::make_unique<ZetaRotaryKnob>(proc_.apvts(), "dly_fbk",   "FBK",  "Stereo Delay Feedback", menuCb, ZetaPalette::amber);
    dlyKnobs_[1] = std::make_unique<ZetaRotaryKnob>(proc_.apvts(), "dly_locut", "LO",   "Stereo Delay Low-Cut Filter", menuCb, ZetaPalette::amber);
    dlyKnobs_[2] = std::make_unique<ZetaRotaryKnob>(proc_.apvts(), "dly_hicut", "HI",   "Stereo Delay High-Cut Damping", menuCb, ZetaPalette::amber);
    dlyKnobs_[3] = std::make_unique<ZetaRotaryKnob>(proc_.apvts(), "dly_mix",   "MIX",  "Stereo Delay Dry/Wet Mix", menuCb, ZetaPalette::amber);
    for (auto& k : dlyKnobs_) matrixFxPage_.addAndMakeVisible(*k);

    revModeCombo_ = std::make_unique<ZetaParamCombo>(
        proc_.apvts(), "rev_mode", "Stage 5 Stereo Reverb space model (Off, Small Room, Mid Hall, Big Hall, Lush Plate)", menuCb, ZetaPalette::cyan);
    matrixFxPage_.addAndMakeVisible(*revModeCombo_);
    revKnobs_[0] = std::make_unique<ZetaRotaryKnob>(proc_.apvts(), "rev_size",  "SIZE", "Reverb Room Size / Decay", menuCb, ZetaPalette::cyan);
    revKnobs_[1] = std::make_unique<ZetaRotaryKnob>(proc_.apvts(), "rev_damp",  "DAMP", "Reverb High-Frequency Damping", menuCb, ZetaPalette::cyan);
    revKnobs_[2] = std::make_unique<ZetaRotaryKnob>(proc_.apvts(), "rev_locut", "LO",   "Reverb Low-Cut Filter", menuCb, ZetaPalette::cyan);
    revKnobs_[3] = std::make_unique<ZetaRotaryKnob>(proc_.apvts(), "rev_hicut", "HI",   "Reverb High-Cut Filter", menuCb, ZetaPalette::cyan);
    revKnobs_[4] = std::make_unique<ZetaRotaryKnob>(proc_.apvts(), "rev_mix",   "MIX",  "Reverb Dry/Wet Mix", menuCb, ZetaPalette::cyan);
    for (auto& k : revKnobs_) matrixFxPage_.addAndMakeVisible(*k);

    eqModeCombo_ = std::make_unique<ZetaParamCombo>(
        proc_.apvts(), "eq_mode", "Stage 6 7-Band Graphic EQ frequency-shift profile (Wide 1..3, Half 1..3, Formant, High)", menuCb, ZetaPalette::amber);
    cabSimCombo_ = std::make_unique<ZetaParamCombo>(
        proc_.apvts(), "cab_sim", "30-Curve Stereo Amp & Speaker Cabinet Simulator", menuCb, ZetaPalette::emerald);
    eqFlatBtn_ = std::make_unique<ZetaActionButton>(
        "FLAT", "Reset all 7 Graphic EQ bands to 0.0 dB flat", ZetaPalette::amber);
    eqFlatBtn_->onClick = [this]() { flattenGraphicEq(); };
    matrixFxPage_.addAndMakeVisible(*eqModeCombo_);
    matrixFxPage_.addAndMakeVisible(*cabSimCombo_);
    matrixFxPage_.addAndMakeVisible(*eqFlatBtn_);

    for (int b = 0; b < zeta::kNumEqBands; ++b) {
        eqFaders_[static_cast<size_t>(b)] = std::make_unique<ZetaVerticalFader>(
            proc_.apvts(), eqBandParamId(b), kEqBandLabels[b],
            juce::String("7-Band Graphic EQ ") + kEqBandLabels[b] + " Hz band gain (-12..+12 dB)",
            menuCb, ZetaPalette::amber, true);
        matrixFxPage_.addAndMakeVisible(*eqFaders_[static_cast<size_t>(b)]);
    }

    eqSimScope_ = std::make_unique<zeta_ui::ZetaEqSimScope>();
    matrixFxPage_.addAndMakeVisible(*eqSimScope_);
}

void OpenZetaEditor::layoutLogicalStage() {
    const int logH = currentLogicalHeight();
    stage_.setBounds(0, 0, kLogicalW, logH);

    // Top 30px commercial toolbar
    toolbar_->setBounds(0, 0, kLogicalW, suite::SuiteToolbar::kBarHeight);

    // Workstation Brand & Global Voice Header (y = 30..76)
    polyModeCombo_->setBounds(474, 41, 74, 24);
    maxVoicesKnob_->setBounds(552, 32, 42, 42);
    glideKnob_->setBounds(596, 32, 42, 42);
    bendUpKnob_->setBounds(640, 32, 42, 42);
    bendDownKnob_->setBounds(684, 32, 42, 42);
    mainLvlKnob_->setBounds(728, 32, 42, 42);
    importFxbBtn_->setBounds(776, 41, 76, 24);
    loadWavBtn_->setBounds(856, 41, 74, 24);
    tabSynthBtn_->setBounds(938, 39, 146, 28);
    tabMatrixFxBtn_->setBounds(1088, 39, 142, 28);

    // Workspace Page Container (y = 76..720 -> h = 644)
    const juce::Rectangle<int> pageRect(0, 76, kLogicalW, 644);
    synthPage_.setBounds(pageRect);
    matrixFxPage_.setBounds(pageRect);

    // ========================================================================
    // View 0 Layout (local to synthPage_ 0..1240 x 0..644)
    // ========================================================================
    // Card A: 6-Oscillator & 14-Waveshaper Deck (x = 10, y = 6, w = 668, h = 364)
    for (int o = 0; o < zeta::kNumOscs; ++o)
        oscTabs_[static_cast<size_t>(o)]->setBounds(196 + o * 73, 12, 69, 28);
    resetShapersBtn_->setBounds(636, 12, 34, 28);

    oscWaveCombo_->setBounds(20, 48, 180, 24);
    oscModeCombo_->setBounds(206, 48, 102, 24);
    oscGroupCombo_->setBounds(314, 48, 102, 24);

    for (int k = 0; k < 7; ++k)
        oscKnobs_[static_cast<size_t>(k)]->setBounds(20 + k * 58, 78, 54, 82);

    oscScope_->setBounds(430, 48, 238, 112);

    for (int s = 0; s < zeta::kNumShapers; ++s)
        shaperFaders_[static_cast<size_t>(s)]->setBounds(20 + s * 46, 184, 42, 178);

    // Card B: Dual 36 dB Separation Filters & Analog Unison (x = 686, y = 6, w = 544, h = 364)
    fltRoutingCombo_->setBounds(1110, 11, 110, 24);
    filterScope_->setBounds(696, 40, 524, 98);

    for (int f = 0; f < 2; ++f) {
        const int fx = (f == 0) ? 696 : 962;
        fltTypeCombos_[static_cast<size_t>(f)]->setBounds(fx + 56, 148, 196, 22);
        for (int k = 0; k < 6; ++k)
            fltKnobs_[static_cast<size_t>(f)][static_cast<size_t>(k)]->setBounds(fx + 4 + k * 42, 178, 39, 104);
    }
    unisonStrip_->setBounds(696, 296, 524, 66);

    // Card C: 8x 6-Stage Sloped Envelopes (x = 10, y = 376, w = 472, h = 262)
    for (int e = 0; e < zeta::kNumEgs; ++e)
        egTabs_[static_cast<size_t>(e)]->setBounds(18 + e * 46, 404, 43, 22);
    egCurveCombo_->setBounds(392, 404, 82, 22);
    egScope_->setBounds(18, 430, 456, 70);
    for (int k = 0; k < 8; ++k)
        egFaders_[static_cast<size_t>(k)]->setBounds(18 + k * 57, 504, 53, 128);

    // Card D: 8x Dual-Wave Morphing LFOs (x = 490, y = 376, w = 394, h = 262)
    for (int l = 0; l < zeta::kNumLfos; ++l)
        lfoTabs_[static_cast<size_t>(l)]->setBounds(498 + l * 47, 404, 44, 22);
    lfoWave1Combo_->setBounds(546, 432, 122, 22);
    lfoWave2Combo_->setBounds(546, 458, 122, 22);
    lfoCombineCombo_->setBounds(546, 484, 122, 22);
    lfoScope_->setBounds(676, 432, 200, 74);
    for (int k = 0; k < 6; ++k)
        lfoKnobs_[static_cast<size_t>(k)]->setBounds(498 + k * 63, 514, 59, 116);

    // Card E: 2D X-Y Morph Pad & Arpeggiator (x = 892, y = 376, w = 338, h = 262)
    xyPad_->setBounds(902, 406, 162, 224);
    arpOnBtn_->setBounds(1074, 408, 146, 24);
    arpModeCombo_->setBounds(1118, 438, 102, 22);
    arpSyncCombo_->setBounds(1118, 466, 102, 22);
    for (int k = 0; k < 3; ++k)
        arpKnobs_[static_cast<size_t>(k)]->setBounds(1074 + k * 49, 500, 46, 124);

    // ========================================================================
    // View 1 Layout (local to matrixFxPage_ 0..1240 x 0..644)
    // ========================================================================
    for (int r = 0; r < zeta::kNumModRows; ++r) {
        const int ry = 56 + r * 35;
        auto& row = matrixRows_[static_cast<size_t>(r)];
        row.src->setBounds(42, ry, 114, 26);
        row.minBar->setBounds(160, ry, 52, 26);
        row.amtBar->setBounds(216, ry, 104, 26);
        row.curve->setBounds(324, ry, 88, 26);
        row.ctrl->setBounds(416, ry, 84, 26);
        row.dst->setBounds(504, ry, 118, 26);
    }

    // FX 1: Distortion (x = 638, y = 6, w = 292, h = 190)
    distModeCombo_->setBounds(778, 13, 142, 24);
    for (int k = 0; k < 3; ++k)
        distKnobs_[static_cast<size_t>(k)]->setBounds(652 + k * 90, 52, 76, 128);

    // FX 2: 6-Voice Modulator (x = 938, y = 6, w = 292, h = 190)
    modModeCombo_->setBounds(1078, 13, 142, 24);
    for (int k = 0; k < 5; ++k)
        modKnobs_[static_cast<size_t>(k)]->setBounds(946 + k * 56, 52, 52, 128);

    // FX 3: Compressor (x = 638, y = 202, w = 184, h = 184)
    compModeCombo_->setBounds(732, 209, 82, 22);
    for (int k = 0; k < 3; ++k)
        compKnobs_[static_cast<size_t>(k)]->setBounds(644 + k * 58, 248, 54, 124);

    // FX 4: Stereo Tempo Delay (x = 828, y = 202, w = 200, h = 184)
    dlyModeCombo_->setBounds(930, 209, 90, 22);
    dlySyncLCombo_->setBounds(836, 237, 88, 20);
    dlySyncRCombo_->setBounds(932, 237, 88, 20);
    for (int k = 0; k < 4; ++k)
        dlyKnobs_[static_cast<size_t>(k)]->setBounds(834 + k * 48, 266, 44, 110);

    // FX 5: 4-Mode Reverb (x = 1034, y = 202, w = 196, h = 184)
    revModeCombo_->setBounds(1132, 209, 90, 22);
    for (int k = 0; k < 5; ++k)
        revKnobs_[static_cast<size_t>(k)]->setBounds(1038 + k * 38, 248, 36, 124);

    // FX 6: 7-Band Graphic EQ & 30-Curve Cabinet Simulator (x = 638, y = 392, w = 592, h = 246)
    eqModeCombo_->setBounds(848, 399, 122, 24);
    cabSimCombo_->setBounds(976, 399, 194, 24);
    eqFlatBtn_->setBounds(1176, 399, 44, 24);

    for (int b = 0; b < zeta::kNumEqBands; ++b)
        eqFaders_[static_cast<size_t>(b)]->setBounds(648 + b * 44, 434, 40, 194);
    eqSimScope_->setBounds(964, 434, 256, 194);

    // Bottom Collapsible Performance Deck + Docked Hover Parameter Bar
    const bool kbVis = proc_.isKeyboardVisible();
    perfDeck_->setVisible(kbVis);
    if (kbVis)
        perfDeck_->setBounds(10, 722, 1220, 92);

    const bool hoverVis = proc_.extendedSettings().hoverBarEnabled;
    hoverBar_.setVisible(hoverVis);
    if (hoverVis)
        hoverBar_.setBounds(0, kbVis ? 816 : 720, kLogicalW, suite::HoverInfoBar::kBarHeight);

    if (patchBrowser_ != nullptr)
        patchBrowser_->setBounds(18, 36, kLogicalW - 36, logH - 54);
    if (settingsDialog_ != nullptr)
        settingsDialog_->setBounds(80, 44, kLogicalW - 160, logH - 72);
}

void OpenZetaEditor::updateWindowGeometry(float desiredScale) {
    inResizeGuard_ = true;
    zoomScale_ = std::clamp(desiredScale, 0.5f, 2.0f);
    const int lh = currentLogicalHeight();
    constrainer_.setFixedAspectRatio(static_cast<double>(kLogicalW) / static_cast<double>(lh));
    constrainer_.setSizeLimits(
        static_cast<int>(std::lround(static_cast<double>(kLogicalW) * 0.5)),
        static_cast<int>(std::lround(static_cast<double>(lh) * 0.5)),
        kLogicalW * 2,
        lh * 2);
    if (toolbar_ != nullptr)
        toolbar_->setZoomPercent(static_cast<int>(std::lround(zoomScale_ * 100.0f)));
    setSize(static_cast<int>(std::lround(static_cast<float>(kLogicalW) * zoomScale_)),
            static_cast<int>(std::lround(static_cast<float>(lh) * zoomScale_)));
    inResizeGuard_ = false;
    layoutLogicalStage();
    const float sx = (getWidth() > 0) ? (static_cast<float>(getWidth()) / static_cast<float>(kLogicalW)) : zoomScale_;
    const float sy = (getHeight() > 0) ? (static_cast<float>(getHeight()) / static_cast<float>(lh)) : zoomScale_;
    stage_.setTransform(juce::AffineTransform::scale(std::min(sx, sy)));
}

void OpenZetaEditor::resized() {
    layoutLogicalStage();
    const int lh = currentLogicalHeight();
    const float sx = (getWidth() > 0) ? (static_cast<float>(getWidth()) / static_cast<float>(kLogicalW)) : 1.0f;
    const float sy = (getHeight() > 0) ? (static_cast<float>(getHeight()) / static_cast<float>(lh)) : 1.0f;
    const float s = std::min(sx, sy);
    if (!inResizeGuard_ && getWidth() > 0) {
        zoomScale_ = std::clamp(s, 0.5f, 2.0f);
        if (toolbar_ != nullptr)
            toolbar_->setZoomPercent(static_cast<int>(std::lround(zoomScale_ * 100.0f)));
    }
    stage_.setTransform(juce::AffineTransform::scale(s));
}

void OpenZetaEditor::setWorkstationTab(int tab0or1) {
    activeTab_ = std::clamp(tab0or1, 0, 1);
    proc_.setActiveTab(activeTab_);
    synthPage_.setVisible(activeTab_ == 0);
    matrixFxPage_.setVisible(activeTab_ == 1);
    tabSynthBtn_->setActiveState(activeTab_ == 0);
    tabMatrixFxBtn_->setActiveState(activeTab_ == 1);
    refreshFromProcessorNow();
}

void OpenZetaEditor::setSelectedOsc(int osc0to5) {
    selectedOsc_ = std::clamp(osc0to5, 0, zeta::kNumOscs - 1);
    const juce::String pfx = "Oscillator " + juce::String(selectedOsc_ + 1) + " ";

    oscWaveCombo_->bindParam(oscParamId(selectedOsc_, "wave"), pfx + "Waveform");
    oscModeCombo_->bindParam(oscParamId(selectedOsc_, "mode"), pfx + "Mode (NSYNC..FMULTI)");
    oscGroupCombo_->bindParam(oscParamId(selectedOsc_, "group"), pfx + "Circular Group Modulation");

    for (int k = 0; k < 7; ++k)
        oscKnobs_[static_cast<size_t>(k)]->bindParam(oscParamId(selectedOsc_, kOscKnobSuffixes[k]), pfx + kOscKnobTips[k]);

    for (int s = 0; s < zeta::kNumShapers; ++s) {
        const bool bip = (s == 10 || s == 11);
        shaperFaders_[static_cast<size_t>(s)]->bindParam(
            oscShaperParamId(selectedOsc_, s), pfx + zeta::shaperName(s) + " Waveshaper", bip);
    }
    refreshFromProcessorNow();
}

void OpenZetaEditor::setSelectedEg(int eg0to7) {
    selectedEg_ = std::clamp(eg0to7, 0, zeta::kNumEgs - 1);
    for (int e = 0; e < zeta::kNumEgs; ++e)
        egTabs_[static_cast<size_t>(e)]->setActiveState(e == selectedEg_);

    egCurveCombo_->bindParam(egParamId(selectedEg_, "curve"),
                             juce::String(kEgShortNames[selectedEg_]) + " stage curve");
    for (int k = 0; k < 8; ++k) {
        const bool bip = (k == 7 && selectedEg_ != zeta::kEgAmpIdx);
        egFaders_[static_cast<size_t>(k)]->bindParam(
            egParamId(selectedEg_, kEgFaderSuffixes[k]),
            juce::String(kEgShortNames[selectedEg_]) + " " + kEgFaderLabels[k], bip);
    }
    refreshFromProcessorNow();
}

void OpenZetaEditor::setSelectedLfo(int lfo0to7) {
    selectedLfo_ = std::clamp(lfo0to7, 0, zeta::kNumLfos - 1);
    for (int l = 0; l < zeta::kNumLfos; ++l)
        lfoTabs_[static_cast<size_t>(l)]->setActiveState(l == selectedLfo_);

    const juce::String pfx = juce::String(kLfoShortNames[selectedLfo_]) + " ";
    lfoWave1Combo_->bindParam(lfoParamId(selectedLfo_, "wave1"), pfx + "Wave 1");
    lfoWave2Combo_->bindParam(lfoParamId(selectedLfo_, "wave2"), pfx + "Wave 2");
    lfoCombineCombo_->bindParam(lfoParamId(selectedLfo_, "combine"), pfx + "Combine Mode");
    for (int k = 0; k < 6; ++k)
        lfoKnobs_[static_cast<size_t>(k)]->bindParam(lfoParamId(selectedLfo_, kLfoKnobSuffixes[k]), pfx + kLfoKnobLabels[k]);
    refreshFromProcessorNow();
}

void OpenZetaEditor::setKeyboardVisible(bool visible) {
    if (!visible && perfDeck_ != nullptr)
        perfDeck_->releaseActiveInputs();
    proc_.setKeyboardVisible(visible);
    toolbar_->setKeyboardVisibleState(visible);
    updateWindowGeometry(zoomScale_);
}

void OpenZetaEditor::setZoomScale(float scale) {
    if (scale <= 0.0f) {
        if (const auto* disp = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay()) {
            const auto area = disp->userArea;
            const float fitW = static_cast<float>(area.getWidth() - 60) / static_cast<float>(kLogicalW);
            const float fitH = static_cast<float>(area.getHeight() - 80) / static_cast<float>(currentLogicalHeight());
            zoomScale_ = std::clamp(std::min(fitW, fitH), 0.5f, 2.0f);
        } else {
            zoomScale_ = 1.0f;
        }
    } else {
        zoomScale_ = std::clamp(scale, 0.5f, 2.0f);
    }
    auto s = proc_.extendedSettings();
    s.uiScale = zoomScale_;
    proc_.applyExtendedSettings(s);
    updateWindowGeometry(zoomScale_);
}

void OpenZetaEditor::resetCurrentOscShapers() {
    proc_.pushUndoSnapshot("Reset Waveshapers");
    for (int s = 0; s < zeta::kNumShapers; ++s) {
        const auto id = oscShaperParamId(selectedOsc_, s);
        if (proc_.midiCc().isLocked(id))
            continue;
        const float def = (s == 10 || s == 11) ? 0.5f : 0.0f;
        if (auto* p = proc_.apvts().getParameter(id)) {
            p->beginChangeGesture();
            p->setValueNotifyingHost(p->convertTo0to1(def));
            p->endChangeGesture();
        }
    }
    refreshFromProcessorNow();
}

void OpenZetaEditor::flattenGraphicEq() {
    proc_.pushUndoSnapshot("Flatten Graphic EQ");
    for (int b = 0; b < zeta::kNumEqBands; ++b) {
        const auto id = eqBandParamId(b);
        if (proc_.midiCc().isLocked(id))
            continue;
        if (auto* p = proc_.apvts().getParameter(id)) {
            p->beginChangeGesture();
            p->setValueNotifyingHost(0.5f);
            p->endChangeGesture();
        }
    }
    refreshFromProcessorNow();
}

void OpenZetaEditor::refreshFromProcessorNow() {
    const auto& snap = proc_.readUiSnapshot();
    const auto patch = proc_.currentPatchSnapshot();

    toolbar_->setPatchDisplay(proc_.currentPatchName(), proc_.isPatchDirty());
    toolbar_->setUndoState(proc_.canUndo(), proc_.canRedo());
    toolbar_->setAbState(proc_.activeAbSlot());
    toolbar_->setMasterState(proc_.masterVolumeDb(), proc_.limiterMode(), proc_.isMasterLocked());
    toolbar_->setPostFxActive(proc_.extendedSettings().rt.postFx.enabled);
    toolbar_->setKeyboardVisibleState(proc_.isKeyboardVisible());
    toolbar_->updateTelemetry(snap.peakL, snap.peakR, snap.grDb, snap.clipped, snap.activeVoices, snap.cpuPct);

    // Update all 6 Osc tabs with live LED & compact non-truncated wave/MULTI badge simultaneously!
    for (int o = 0; o < zeta::kNumOscs; ++o) {
        const auto& op = patch.oscs[static_cast<size_t>(o)];
        const bool oscActive = (op.wave > 0 && op.level > 0.005f);
        const juce::String badge = compactOscBadgeName(op.wave, op.mode);
        oscTabs_[static_cast<size_t>(o)]->setHasLedDot(true, oscActive);
        oscTabs_[static_cast<size_t>(o)]->setActiveState(o == selectedOsc_, badge);
    }

    const auto& curOsc = patch.oscs[static_cast<size_t>(selectedOsc_)];
    oscScope_->updateData(selectedOsc_,
                          zeta::waveformName(curOsc.wave),
                          zeta::oscModeName(curOsc.mode),
                          snap.oscWaves[static_cast<size_t>(selectedOsc_)],
                          snap.oscSpecs[static_cast<size_t>(selectedOsc_)]);

    filterScope_->updateFilters(patch.filters[0], patch.filters[1], patch.filterRouting);
    unisonStrip_->syncFromProcessor();

    egScope_->updateEnvelope(selectedEg_, patch.egs[static_cast<size_t>(selectedEg_)]);
    lfoScope_->updateLfo(selectedLfo_, patch.lfos[static_cast<size_t>(selectedLfo_)]);
    xyPad_->syncFromApvts();

    arpOnBtn_->setHasLedDot(true, patch.arp.enabled);
    arpOnBtn_->setActiveState(patch.arp.enabled);

    eqSimScope_->updateFx(patch.fx);
    perfDeck_->updateFromSnapshot(snap.heldNotesLo, snap.heldNotesHi, snap.pitchBend14, snap.modWheel7);

    if (patchBrowser_ != nullptr && patchBrowser_->isVisible()) {
        patchBrowser_->setCurrentPatchUri(proc_.currentBankId() + "::" + juce::String(proc_.currentPatchIndex()),
                                          proc_.isPatchDirty());
    }

    stage_.repaint(0, 30, kLogicalW, 46);
    if (activeTab_ == 1) {
        matrixFxPage_.repaint(10, 50, 36, 570);
        const int fxLedMask = (patch.fx.distMode > 0 ? 1 : 0)
                            | ((patch.fx.modMode > 0 && patch.fx.modMix > 0.005f) ? 2 : 0)
                            | (patch.fx.compMode > 0 ? 4 : 0)
                            | ((patch.fx.delayMode > 0 && patch.fx.delayMix > 0.005f) ? 8 : 0)
                            | ((patch.fx.revMode > 0 && patch.fx.revMix > 0.005f) ? 16 : 0)
                            | ((patch.fx.eqMode > 0 || patch.fx.cabSim > 0) ? 32 : 0);
        if (fxLedMask != lastFxLedMask_) {
            lastFxLedMask_ = fxLedMask;
            // Repaint all 6 FX Stage status LEDs and their outer glow rings on the right half of Matrix & FX.
            matrixFxPage_.repaint(758, 17, 16, 16);
            matrixFxPage_.repaint(1058, 17, 16, 16);
            matrixFxPage_.repaint(712, 212, 16, 16);
            matrixFxPage_.repaint(910, 212, 16, 16);
            matrixFxPage_.repaint(1112, 212, 16, 16);
            matrixFxPage_.repaint(826, 403, 16, 16);
        }
    }
}

void OpenZetaEditor::updateHoverBarFromCursor() {
    if (!hoverBar_.isVisible())
        return;
    if (proc_.midiCc().isLearning()) {
        hoverBar_.setInfo(proc_.midiCc().learningDisplayName(), {}, -1, false, true,
                          "Listening for incoming MIDI CC (Esc or click banner to cancel)");
        return;
    }
    juce::Component* c = juce::Desktop::getInstance().getMainMouseSource().getComponentUnderMouse();
    juce::String pid;
    juce::String tip;
    while (c != nullptr && c != this) {
        if (auto* k = dynamic_cast<ZetaRotaryKnob*>(c)) { pid = k->paramId(); tip = k->getTooltip(); break; }
        if (auto* f = dynamic_cast<ZetaVerticalFader*>(c)) { pid = f->paramId(); tip = f->getTooltip(); break; }
        if (auto* m = dynamic_cast<ZetaMatrixBar*>(c)) { pid = m->paramId(); tip = m->getTooltip(); break; }
        if (auto* cb = dynamic_cast<ZetaParamCombo*>(c)) { pid = cb->paramId(); tip = cb->getTooltip(); break; }
        if (auto* xy = dynamic_cast<zeta_ui::ZetaXyMorphPad*>(c)) { pid = "xy_x"; tip = xy->getTooltip(); break; }
        if (c == arpOnBtn_.get()) { pid = "arp_on"; tip = arpOnBtn_->getTooltip(); break; }
        c = c->getParentComponent();
    }
    if (pid.isEmpty()) {
        hoverBar_.clearInfo();
        return;
    }
    if (auto* p = dynamic_cast<juce::RangedAudioParameter*>(proc_.apvts().getParameter(pid))) {
        hoverBar_.setInfo(p->getName(64), proc_.midiCc().formattedValueFor(pid),
                          proc_.midiCc().assignment(pid),
                          proc_.midiCc().isLocked(pid),
                          proc_.midiCc().isLearning(pid),
                          tip);
    }
}

void OpenZetaEditor::timerCallback() {
    proc_.syncPendingProgramChange();
    if (statusBannerTicks_ > 0) {
        --statusBannerTicks_;
        if (statusBannerTicks_ == 0)
            statusBanner_.clear();
    }
    updateHoverBarFromCursor();
    refreshFromProcessorNow();
    syncQwertyKeys();
}

void OpenZetaEditor::applyScrollWheelSetting(bool enabled) {
    for (auto* k : {maxVoicesKnob_.get(), glideKnob_.get(), bendUpKnob_.get(), bendDownKnob_.get(), mainLvlKnob_.get()})
        if (k != nullptr) k->setScrollWheelEnabled(enabled);
    for (auto& k : oscKnobs_) if (k != nullptr) k->setScrollWheelEnabled(enabled);
    for (auto& f : shaperFaders_) if (f != nullptr) f->setScrollWheelEnabled(enabled);
    for (auto& row : fltKnobs_) for (auto& k : row) if (k != nullptr) k->setScrollWheelEnabled(enabled);
    if (unisonStrip_ != nullptr) unisonStrip_->setScrollWheelEnabled(enabled);
    for (auto& f : egFaders_) if (f != nullptr) f->setScrollWheelEnabled(enabled);
    for (auto& k : lfoKnobs_) if (k != nullptr) k->setScrollWheelEnabled(enabled);
    for (auto& k : arpKnobs_) if (k != nullptr) k->setScrollWheelEnabled(enabled);
    for (auto& row : matrixRows_) {
        if (row.minBar != nullptr) row.minBar->setScrollWheelEnabled(enabled);
        if (row.amtBar != nullptr) row.amtBar->setScrollWheelEnabled(enabled);
    }
    for (auto& k : distKnobs_) if (k != nullptr) k->setScrollWheelEnabled(enabled);
    for (auto& k : modKnobs_) if (k != nullptr) k->setScrollWheelEnabled(enabled);
    for (auto& k : compKnobs_) if (k != nullptr) k->setScrollWheelEnabled(enabled);
    for (auto& k : dlyKnobs_) if (k != nullptr) k->setScrollWheelEnabled(enabled);
    for (auto& k : revKnobs_) if (k != nullptr) k->setScrollWheelEnabled(enabled);
    for (auto& f : eqFaders_) if (f != nullptr) f->setScrollWheelEnabled(enabled);
}

void OpenZetaEditor::focusLost(FocusChangeType) {
    releaseAllQwertyNotes();
}

void OpenZetaEditor::releaseAllQwertyNotes() {
    for (size_t i = 0; i < qwertyDown_.size(); ++i) {
        if (qwertyDown_[i]) {
            qwertyDown_[i] = false;
            proc_.sendUiNoteOff(kQwertyMap[i].midiNote);
        }
    }
}

void OpenZetaEditor::syncQwertyKeys() {
    const bool qwertyAllowed = (proc_.wrapperType == juce::AudioProcessor::wrapperType_Standalone)
                            || proc_.extendedSettings().qwertyCaptureEnabled;
    const bool textFocused = dynamic_cast<juce::TextEditor*>(juce::Component::getCurrentlyFocusedComponent()) != nullptr;
    const bool modalOpen = juce::ModalComponentManager::getInstance()->getNumModalComponents() > 0;
    const bool browserOpen = patchBrowser_ != nullptr && patchBrowser_->isVisible();
    const bool settingsOpen = settingsDialog_ != nullptr && settingsDialog_->isVisible();
    if (!qwertyAllowed || textFocused || modalOpen || browserOpen || settingsOpen || !hasKeyboardFocus(true)) {
        releaseAllQwertyNotes();
        return;
    }
    const auto mods = juce::ModifierKeys::getCurrentModifiersRealtime();
    if (mods.isCommandDown() || mods.isCtrlDown() || mods.isAltDown()) {
        releaseAllQwertyNotes();
        return;
    }
    for (size_t i = 0; i < qwertyDown_.size(); ++i) {
        const bool down = juce::KeyPress::isKeyCurrentlyDown(kQwertyMap[i].code);
        if (down && !qwertyDown_[i]) {
            qwertyDown_[i] = true;
            proc_.sendUiNoteOn(kQwertyMap[i].midiNote, 102);
        } else if (!down && qwertyDown_[i]) {
            qwertyDown_[i] = false;
            proc_.sendUiNoteOff(kQwertyMap[i].midiNote);
        }
    }
}

// ============================================================================
// Custom Painting (Brand Header, Module Cards & Section Labels)
// ============================================================================

void OpenZetaEditor::paint(juce::Graphics& g) {
    g.fillAll(ZetaPalette::chassisBg);
}

void OpenZetaEditor::paintOverChildren(juce::Graphics& g) {
    if (dragOver_) {
        g.setColour(ZetaPalette::amber.withAlpha(0.16f));
        g.fillAll();
        g.setColour(ZetaPalette::amberBright);
        g.drawRect(getLocalBounds().reduced(3), 2);
    }
}

void OpenZetaEditor::paintStageBackground(juce::Graphics& g) const {
    g.fillAll(ZetaPalette::chassisBg);

    // Header Bar (y = 30..76)
    const juce::Rectangle<float> hdr(0.0f, 30.0f, static_cast<float>(kLogicalW), 46.0f);
    g.setGradientFill(juce::ColourGradient(ZetaPalette::headerTop, 0.0f, 30.0f,
                                           ZetaPalette::headerBot, 0.0f, 76.0f, false));
    g.fillRect(hdr);
    g.setColour(ZetaPalette::cardBorder);
    g.drawHorizontalLine(75, 0.0f, static_cast<float>(kLogicalW));

    // Geometric Prism Emblem + openZeta Logotype (zero third-party brand names!)
    const juce::Rectangle<float> emb(14.0f, 38.0f, 30.0f, 30.0f);
    g.setColour(ZetaPalette::oledBg);
    g.fillRoundedRectangle(emb, 5.0f);
    g.setColour(ZetaPalette::amber);
    g.drawRoundedRectangle(emb, 5.0f, 1.3f);

    juce::Path zGlyph;
    zGlyph.startNewSubPath(emb.getX() + 7.0f, emb.getY() + 8.0f);
    zGlyph.lineTo(emb.getRight() - 7.0f, emb.getY() + 8.0f);
    zGlyph.lineTo(emb.getX() + 7.0f, emb.getBottom() - 8.0f);
    zGlyph.lineTo(emb.getRight() - 7.0f, emb.getBottom() - 8.0f);
    g.setColour(ZetaPalette::amberBright);
    g.strokePath(zGlyph, juce::PathStrokeType(2.4f, juce::PathStrokeType::mitered, juce::PathStrokeType::rounded));

    g.setColour(ZetaPalette::inkBright);
    g.setFont(ZetaFonts::instance().displayBold(23.5f));
    g.drawText("openZeta", 52, 33, 140, 24, juce::Justification::centredLeft, false);

    g.setColour(ZetaPalette::amber);
    g.setFont(ZetaFonts::instance().mono(8.8f));
    g.drawText("6-OSC FFT WAVESHAPING SYNTH", 53, 56, 196, 13, juce::Justification::centredLeft, false);

    // Center OLED Patch & Engine Telemetry Pill (x = 244..468)
    const juce::Rectangle<float> oled(244.0f, 36.0f, 224.0f, 34.0f);
    zeta_ui::drawOledWell(g, oled);

    g.setColour(ZetaPalette::amberBright);
    g.setFont(ZetaFonts::instance().labelBold(11.8f));
    const juce::String dispText = statusBanner_.isNotEmpty()
        ? statusBanner_
        : (juce::String::formatted("%03d  ", proc_.currentPatchIndex() + 1) + proc_.currentPatchName());
    g.drawText(dispText, 251, 38, 210, 16, juce::Justification::centredLeft, true);

    const auto patch = proc_.currentPatchSnapshot();
    int activeOscs = 0;
    int totalSaws = 0;
    for (const auto& o : patch.oscs) {
        if (o.wave > 0 && o.level > 0.005f) {
            ++activeOscs;
            totalSaws += (o.mode == 4 || o.mode == 5) ? 8 : 1;
        }
    }
    g.setColour(ZetaPalette::cyanBright);
    g.setFont(ZetaFonts::instance().mono(8.5f));
    const juce::String subInfo = "OSCS:" + juce::String(activeOscs) + "/6 (" + juce::String(totalSaws)
                               + " OSC/V)  |  FLT:" + (patch.filterRouting != 0 ? "SERIAL" : "PARALLEL");
    g.drawText(subInfo, 251, 54, 210, 13, juce::Justification::centredLeft, false);
}

void OpenZetaEditor::paintSynthPageCards(juce::Graphics& g) const {
    // Upper-Left: 6-Oscillator & 14-Waveshaper Deck
    zeta_ui::drawModuleCard(g, {10.0f, 6.0f, 668.0f, 364.0f}, "6x OSCILLATORS", ZetaPalette::amber);
    g.setColour(ZetaPalette::cardBorder);
    g.drawHorizontalLine(167, 20.0f, 668.0f);
    g.setColour(ZetaPalette::amber);
    g.setFont(ZetaFonts::instance().mono(9.0f));
    g.drawText("14-STAGE REAL-TIME FFT BANDLIMITED WAVESHAPERS", 20, 169, 360, 13, juce::Justification::centredLeft);

    // Upper-Right: Dual 36 dB Separation Filters & Analog Unison
    zeta_ui::drawModuleCard(g, {686.0f, 6.0f, 544.0f, 364.0f}, "DUAL 36 dB SEPARATION FILTERS", ZetaPalette::cyan);
    g.setColour(ZetaPalette::inkMuted);
    g.setFont(ZetaFonts::instance().labelBold(9.5f));
    g.drawText("ROUTING", 1054, 13, 52, 20, juce::Justification::centredRight);

    // Filter 1 & Filter 2 Sub-Cards
    for (int f = 0; f < 2; ++f) {
        const float fx = (f == 0) ? 696.0f : 962.0f;
        const juce::Rectangle<float> sub(fx, 144.0f, 258.0f, 144.0f);
        g.setColour(ZetaPalette::subCardBg);
        g.fillRoundedRectangle(sub, 4.0f);
        g.setColour(ZetaPalette::cardBorder);
        g.drawRoundedRectangle(sub, 4.0f, 1.0f);

        g.setColour(f == 0 ? ZetaPalette::amber : ZetaPalette::cyan);
        g.setFont(ZetaFonts::instance().sectionHeader(12.0f));
        g.drawText("FLT " + juce::String(f + 1), static_cast<int>(fx + 8.0f), 148, 46, 22, juce::Justification::centredLeft);
    }

    // Lower-Left: 8x 6-Stage Sloped Envelopes
    zeta_ui::drawModuleCard(g, {10.0f, 376.0f, 472.0f, 262.0f}, "8x 6-STAGE SLOPED ENVELOPES", ZetaPalette::amber);

    // Lower-Center: 8x Dual-Wave Morphing LFOs
    zeta_ui::drawModuleCard(g, {490.0f, 376.0f, 394.0f, 262.0f}, "8x DUAL-WAVE MORPHING LFOs", ZetaPalette::cyan);
    g.setColour(ZetaPalette::inkMuted);
    g.setFont(ZetaFonts::instance().labelBold(9.5f));
    g.drawText("WAVE 1", 498, 432, 46, 22, juce::Justification::centredLeft);
    g.drawText("WAVE 2", 498, 458, 46, 22, juce::Justification::centredLeft);
    g.drawText("MODE",   498, 484, 46, 22, juce::Justification::centredLeft);

    // Lower-Right: 2D X-Y Morph Pad & Arpeggiator
    zeta_ui::drawModuleCard(g, {892.0f, 376.0f, 338.0f, 262.0f}, "2D X-Y MORPH PAD & ARP", ZetaPalette::emerald);
    g.setColour(ZetaPalette::inkMuted);
    g.setFont(ZetaFonts::instance().labelBold(9.5f));
    g.drawText("MODE", 1074, 438, 42, 22, juce::Justification::centredLeft);
    g.drawText("SYNC", 1074, 466, 42, 22, juce::Justification::centredLeft);
}

void OpenZetaEditor::paintMatrixFxPageCards(juce::Graphics& g) const {
    // Left: 16-Row Curved Modulation Matrix
    zeta_ui::drawModuleCard(g, {10.0f, 6.0f, 620.0f, 632.0f}, "16-ROW CURVED MODULATION MATRIX", ZetaPalette::amber);

    g.setColour(ZetaPalette::inkMuted);
    g.setFont(ZetaFonts::instance().mono(9.0f));
    g.drawText("#",           16,  38, 22,  15, juce::Justification::centred);
    g.drawText("SOURCE",      42,  38, 114, 15, juce::Justification::centredLeft);
    g.drawText("MIN",         160, 38, 52,  15, juce::Justification::centred);
    g.drawText("DEPTH",       216, 38, 104, 15, juce::Justification::centred);
    g.drawText("CURVE",       324, 38, 88,  15, juce::Justification::centredLeft);
    g.drawText("CONTROL",     416, 38, 84,  15, juce::Justification::centredLeft);
    g.drawText("DESTINATION", 504, 38, 118, 15, juce::Justification::centredLeft);

    const auto patch = proc_.currentPatchSnapshot();
    for (int r = 0; r < zeta::kNumModRows; ++r) {
        const int ry = 56 + r * 35;
        const auto& mr = patch.modRows[static_cast<size_t>(r)];
        const bool active = mr.source > 0 && mr.destination > 0 && std::abs(mr.amount) > 0.004f;

        g.setColour(active ? ZetaPalette::amber : ZetaPalette::inkMuted.darker(0.25f));
        g.setFont(ZetaFonts::instance().mono(9.5f));
        g.drawText(juce::String::formatted("%02d", r + 1), 15, ry, 24, 26, juce::Justification::centred);
    }

    // Right: 6-Stage Mastering FX Cards + Active Stage Status LEDs
    zeta_ui::drawModuleCard(g, {638.0f, 6.0f,   292.0f, 190.0f}, "1. DISTORTION",      ZetaPalette::coral);
    zeta_ui::drawModuleCard(g, {938.0f, 6.0f,   292.0f, 190.0f}, "2. 6-VOICE MOD",     ZetaPalette::cyan);
    zeta_ui::drawModuleCard(g, {638.0f, 202.0f, 184.0f, 184.0f}, "3. COMP",            ZetaPalette::emerald);
    zeta_ui::drawModuleCard(g, {828.0f, 202.0f, 200.0f, 184.0f}, "4. DELAY",           ZetaPalette::amber);
    zeta_ui::drawModuleCard(g, {1034.0f, 202.0f, 196.0f, 184.0f}, "5. REVERB",         ZetaPalette::cyan);
    zeta_ui::drawModuleCard(g, {638.0f, 392.0f, 592.0f, 246.0f}, "6. 7-BAND MASTER EQ", ZetaPalette::amber);

    auto drawStageLed = [&](float x, float y, bool on, juce::Colour col) {
        g.setColour(juce::Colour(0xff0b0f16));
        g.fillEllipse(x - 1.0f, y - 1.0f, 8.0f, 8.0f);
        if (on) {
            g.setColour(col.withAlpha(0.32f));
            g.fillEllipse(x - 2.6f, y - 2.6f, 11.2f, 11.2f);
            g.setColour(col);
        } else {
            g.setColour(juce::Colour(0xff27303d));
        }
        g.fillEllipse(x, y, 6.0f, 6.0f);
    };
    drawStageLed(762.0f,  21.0f, patch.fx.distMode > 0, ZetaPalette::coral);
    drawStageLed(1062.0f, 21.0f, patch.fx.modMode > 0 && patch.fx.modMix > 0.005f, ZetaPalette::cyanBright);
    drawStageLed(716.0f,  216.0f, patch.fx.compMode > 0, ZetaPalette::emerald);
    drawStageLed(914.0f,  216.0f, patch.fx.delayMode > 0 && patch.fx.delayMix > 0.005f, ZetaPalette::amberBright);
    drawStageLed(1116.0f, 216.0f, patch.fx.revMode > 0 && patch.fx.revMix > 0.005f, ZetaPalette::cyanBright);
    drawStageLed(830.0f,  407.0f, patch.fx.eqMode > 0 || patch.fx.cabSim > 0, ZetaPalette::emerald);
}

// ============================================================================
// Overlays, File Choosers, Drag-and-Drop & Automated UI Geometry Audit
// ============================================================================

void OpenZetaEditor::openPatchBrowser() {
    closeSettingsDialog();
    if (patchBrowser_ == nullptr) {
        suite::PatchBrowserComponent::Callbacks cb;
        cb.onLoadPatch = [this](const suite::PatchRecord& rec) {
            proc_.selectBankPatch(rec.bankId, rec.slotIndex);
            refreshFromProcessorNow();
        };
        cb.onAutoAudition = [this]() {
            browserAuditionActive_ = true;
            proc_.sendUiNoteOn(60, 102);
        };
        cb.onStopAudition = [this]() {
            browserAuditionActive_ = false;
            proc_.sendUiNoteOff(60);
        };
        cb.onSavePatch = [this](const juce::String& nm, const juce::String& cat) {
            const auto prefBank = (patchBrowser_ != nullptr) ? patchBrowser_->selectedUserBankId() : juce::String{};
            proc_.saveCurrentPatchToUserBank(nm, cat, false, prefBank);
            if (patchBrowser_ != nullptr) patchBrowser_->reload();
            refreshFromProcessorNow();
        };
        cb.onSavePatchAs = [this](const juce::String& nm, const juce::String& cat) {
            const auto prefBank = (patchBrowser_ != nullptr) ? patchBrowser_->selectedUserBankId() : juce::String{};
            proc_.saveCurrentPatchToUserBank(nm, cat, true, prefBank);
            if (patchBrowser_ != nullptr) patchBrowser_->reload();
            refreshFromProcessorNow();
        };
        cb.onRevertPatch = [this]() { proc_.revertCurrentPatch(); refreshFromProcessorNow(); };
        cb.onInitPatch = [this]() { proc_.loadInitPatch(); refreshFromProcessorNow(); };
        cb.onMutatePatch = [this](float amt) { proc_.loadMutatedPatch(amt); refreshFromProcessorNow(); };
        cb.onCopyPatch = [this]() { proc_.copyPatchToClipboard(); };
        cb.onPastePatch = [this]() { proc_.pastePatchFromClipboard(); refreshFromProcessorNow(); };
        cb.onImportFiles = [this]() { promptImportBankFile(); };
        cb.onExportSyx = [this]() { promptExportFxbOrFxpMenu(); };
        cb.onExportZip = [this]() { promptExportZipPack(); };
        cb.onExportBank = [this](const juce::String& bankId) { promptExportBankFxb(true, bankId); };
        cb.onCreateUserBank = [this](const juce::String& bankName) {
            proc_.createUserBank(bankName);
            refreshFromProcessorNow();
        };
        cb.onRenameUserBank = [this](const juce::String& bankId, const juce::String& newName) {
            proc_.renameUserBank(bankId, newName);
            refreshFromProcessorNow();
        };
        cb.onDuplicateUserBank = [this](const juce::String& bankId) { proc_.duplicateUserBank(bankId); };
        cb.onDeleteUserBank = [this](const juce::String& bankId) {
            proc_.deleteUserBank(bankId);
            refreshFromProcessorNow();
        };
        cb.onRenameUserPatch = [this](const suite::PatchRecord& rec, const juce::String& newName) {
            proc_.renameUserPatch(rec.bankId, rec.slotIndex, newName);
            refreshFromProcessorNow();
        };
        cb.onDuplicateUserPatch = [this](const suite::PatchRecord& rec) {
            proc_.duplicateUserPatch(rec.bankId, rec.slotIndex);
        };
        cb.onDeleteUserPatch = [this](const suite::PatchRecord& rec) {
            proc_.deleteUserPatch(rec.bankId, rec.slotIndex);
            refreshFromProcessorNow();
        };
        cb.onRescan = [this]() { proc_.rescanUserBanks(); };
        cb.onAddExternalFolder = [this](const juce::File& folder) {
            proc_.patchManager().addExternalSource(folder);
            proc_.rescanUserBanks();
        };
        cb.onAddExternalFile = [this](const juce::File& file) {
            proc_.patchManager().addExternalSource(file);
            proc_.rescanUserBanks();
        };
        cb.onRemoveExternalSource = [this](const juce::String& id) {
            proc_.patchManager().removeExternalSource(id);
            proc_.rescanUserBanks();
        };
        cb.onClose = [this]() { closePatchBrowser(); };

        patchBrowser_ = std::make_unique<suite::PatchBrowserComponent>(proc_.patchManager(), std::move(cb));
        patchBrowser_->setTheme(suite::ToolbarTheme::forTheme(proc_.extendedSettings().theme, ZetaPalette::amber));
        patchBrowser_->setExportButtonLabels("Exp .fxb",
                                             "Export active full bank (.fxb) or single preset (.fxp)",
                                             "Exp .zip",
                                             "Export portable .zip soundbank pack of User Banks & metadata");
        patchBrowser_->setImportBankCtaText("Import .FXB / .FXP / .ZIP...",
                                            "Import one or more Zeta .fxb/.fxp files or .zip soundbank archives");
        stage_.addAndMakeVisible(*patchBrowser_);
        layoutLogicalStage();
    } else {
        proc_.rescanUserBanks();
    }
    patchBrowser_->setCurrentPatchUri(proc_.currentBankId() + "::" + juce::String(proc_.currentPatchIndex()),
                                      proc_.isPatchDirty());
    patchBrowser_->setVisible(true);
    patchBrowser_->toFront(true);
    patchBrowser_->reload();
}

void OpenZetaEditor::closePatchBrowser() {
    if (browserAuditionActive_) {
        browserAuditionActive_ = false;
        proc_.sendUiNoteOff(60);
    }
    if (patchBrowser_ != nullptr)
        patchBrowser_->setVisible(false);
}

void OpenZetaEditor::openSettingsDialog() {
    closePatchBrowser();
    settingsDialog_.reset();
    {
        suite::HardwareRomInfo hwInfo;
        hwInfo.isHardwareEmulator = false;

        suite::ExtendedSettingsDialog::Callbacks cb;
        cb.onSettingsChanged = [this](const suite::ExtendedSettings& s) {
            const bool layoutChanged = (s.keyboardVisible != proc_.isKeyboardVisible())
                                    || (s.hoverBarEnabled != hoverBar_.isVisible());
            if (!s.keyboardVisible && perfDeck_ != nullptr)
                perfDeck_->releaseActiveInputs();
            proc_.applyExtendedSettings(s);
            applyScrollWheelSetting(s.scrollWheelEnabled);
            if (s.tooltipsEnabled && tooltipWindow_ == nullptr)
                tooltipWindow_ = std::make_unique<juce::TooltipWindow>(this, 320);
            else if (!s.tooltipsEnabled)
                tooltipWindow_.reset();
            const auto th = suite::ToolbarTheme::forTheme(s.theme, ZetaPalette::amber);
            toolbar_->setTheme(th);
            toolbar_->setPostFxActive(s.rt.postFx.enabled);
            toolbar_->setKeyboardVisibleState(s.keyboardVisible);
            hoverBar_.setTheme(th);
            if (patchBrowser_ != nullptr)
                patchBrowser_->setTheme(th);
            if (settingsDialog_ != nullptr)
                settingsDialog_->setTheme(th);
            if (layoutChanged)
                updateWindowGeometry(zoomScale_);
            refreshFromProcessorNow();
        };
        cb.onSaveDefaults = [this]() { proc_.saveDefaultSettings(); };
        cb.onLoadScala = [this](const juce::File& f) {
            auto s = proc_.extendedSettings();
            s.sclFilePath = f.getFullPathName();
            s.tunFilePath.clear();
            proc_.applyExtendedSettings(s);
        };
        cb.onLoadKbm = [this](const juce::File& f) {
            auto s = proc_.extendedSettings();
            s.kbmFilePath = f.getFullPathName();
            proc_.applyExtendedSettings(s);
        };
        cb.onLoadTun = [this](const juce::File& f) {
            auto s = proc_.extendedSettings();
            s.tunFilePath = f.getFullPathName();
            proc_.applyExtendedSettings(s);
        };
        cb.onResetTuning = [this]() {
            auto s = proc_.extendedSettings();
            s.sclFilePath.clear();
            s.kbmFilePath.clear();
            s.tunFilePath.clear();
            s.rt.masterTuneA4Hz = 440.0;
            s.rt.masterTuneCents = 0.0;
            proc_.applyExtendedSettings(s);
        };
        cb.onSaveCcProfile = [this](const juce::File& f) { proc_.midiCc().saveProfile(f); };
        cb.onLoadCcProfile = [this](const juce::File& f) { proc_.midiCc().loadProfile(f); };
        cb.onClose = [this]() { closeSettingsDialog(); };

        suite::ExtendedSettingsCapabilities caps;
        caps.showQuality = false;
        caps.showSafetyBuffer = false;
        caps.showTurboMidi = false;
        caps.showMulticore = false;
        caps.showOpenGl = false;
        caps.showMpe = false;
        caps.showMacros = false;
        caps.showVoicePriority = false;
        caps.showVintageDrift = false;
        caps.showVoiceSpread = false;
        caps.showAuthenticDac = false;

        settingsDialog_ = std::make_unique<suite::ExtendedSettingsDialog>(
            proc_.extendedSettings(), &proc_.midiCc(), &proc_.mtsClient(), hwInfo, std::move(cb), "openZeta", caps);
        settingsDialog_->setTheme(suite::ToolbarTheme::forTheme(proc_.extendedSettings().theme, ZetaPalette::amber));
        stage_.addAndMakeVisible(*settingsDialog_);
        layoutLogicalStage();
    }
    settingsDialog_->setVisible(true);
    settingsDialog_->toFront(true);
}

void OpenZetaEditor::closeSettingsDialog() {
    if (settingsDialog_ != nullptr)
        settingsDialog_->setVisible(false);
}

void OpenZetaEditor::setSettingsTabIndex(int idx) {
    if (settingsDialog_ != nullptr)
        settingsDialog_->setActiveTabIndex(idx);
}

void OpenZetaEditor::promptImportBankFile() {
    fileChooser_ = std::make_unique<juce::FileChooser>(
        "Import Zeta .fxb / .fxp / .zip Bank",
        juce::File::getSpecialLocation(juce::File::userDocumentsDirectory),
        "*.fxb;*.fxp;*.zip");
    fileChooser_->launchAsync(
        juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles
            | juce::FileBrowserComponent::canSelectMultipleItems,
        [safe = juce::Component::SafePointer<OpenZetaEditor>(this)](const juce::FileChooser& fc) {
            if (safe == nullptr)
                return;
            const auto results = fc.getResults();
            if (results.isEmpty())
                return;
            juce::String lastMsg;
            for (const auto& f : results) {
                if (f.existsAsFile())
                    safe->proc_.importPresetOrBankFile(f, lastMsg);
            }
            safe->statusBanner_ = lastMsg;
            safe->statusBannerTicks_ = 90;
            if (safe->patchBrowser_ != nullptr && safe->patchBrowser_->isVisible())
                safe->patchBrowser_->reload();
            safe->refreshFromProcessorNow();
        });
}

void OpenZetaEditor::promptExportFxbOrFxpMenu() {
    juce::PopupMenu m;
    m.addItem(1, "Export Active Full Bank (.fxb)");
    m.addItem(2, "Export Active Single Preset (.fxp)");
    juce::Component* anchor = (patchBrowser_ != nullptr && patchBrowser_->isVisible())
        ? static_cast<juce::Component*>(patchBrowser_.get())
        : static_cast<juce::Component*>(toolbar_.get());
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(anchor != nullptr ? anchor : this),
        [safe = juce::Component::SafePointer<OpenZetaEditor>(this)](int sel) {
            if (safe == nullptr || sel <= 0)
                return;
            safe->promptExportBankFxb(sel == 1);
        });
}

void OpenZetaEditor::promptExportBankFxb(bool exportWholeBank, const juce::String& bankId) {
    const juce::String ext = exportWholeBank ? ".fxb" : ".fxp";
    const juce::String baseTitle = exportWholeBank
        ? (bankId.isNotEmpty() ? proc_.patchManager().bankNameForId(bankId)
                               : proc_.patchManager().bankNameForId(proc_.currentBankId()))
        : proc_.currentPatchName();
    const juce::String defaultName = juce::File::createLegalFileName(baseTitle.isEmpty() ? "openZeta_Bank" : baseTitle) + ext;
    fileChooser_ = std::make_unique<juce::FileChooser>(
        exportWholeBank ? "Export Zeta .fxb Bank" : "Export Zeta .fxp Single Preset",
        juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile(defaultName),
        "*" + ext);
    fileChooser_->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
        [safe = juce::Component::SafePointer<OpenZetaEditor>(this), exportWholeBank, bankId](const juce::FileChooser& fc) {
            if (safe == nullptr)
                return;
            const auto f = fc.getResult();
            if (f == juce::File())
                return;
            juce::String msg;
            if (exportWholeBank)
                safe->proc_.exportBankByIdFxb(bankId, f.withFileExtension(".fxb"), msg);
            else
                safe->proc_.exportCurrentPatchFxp(f.withFileExtension(".fxp"), msg);
            safe->statusBanner_ = msg;
            safe->statusBannerTicks_ = 90;
        });
}

void OpenZetaEditor::promptExportZipPack() {
    fileChooser_ = std::make_unique<juce::FileChooser>(
        "Export openZeta Soundbank Pack (.zip)",
        juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile("openZeta_UserBanks.zip"),
        "*.zip");
    fileChooser_->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
        [safe = juce::Component::SafePointer<OpenZetaEditor>(this)](const juce::FileChooser& fc) {
            if (safe == nullptr)
                return;
            const auto f = fc.getResult();
            if (f == juce::File())
                return;
            if (safe->proc_.exportUserBanksZip(f.withFileExtension(".zip"))) {
                safe->statusBanner_ = "Saved soundbank pack to " + f.getFileName();
                safe->statusBannerTicks_ = 90;
            }
        });
}

void OpenZetaEditor::promptLoadUserWav() {
    fileChooser_ = std::make_unique<juce::FileChooser>(
        "Load Single-Cycle User .WAV into Slot " + juce::String(selectedOsc_ + 1),
        juce::File::getSpecialLocation(juce::File::userDocumentsDirectory),
        "*.wav;*.aif;*.aiff;*.flac");
    fileChooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [safe = juce::Component::SafePointer<OpenZetaEditor>(this)](const juce::FileChooser& fc) {
            if (safe == nullptr)
                return;
            const auto f = fc.getResult();
            if (!f.existsAsFile())
                return;
            juce::String msg;
            if (safe->proc_.loadUserWavFile(safe->selectedOsc_, f, msg)) {
                if (auto* p = safe->proc_.apvts().getParameter(oscParamId(safe->selectedOsc_, "wave"))) {
                    p->beginChangeGesture();
                    p->setValueNotifyingHost(p->convertTo0to1(static_cast<float>(zeta::kNumFactoryWaves + safe->selectedOsc_)));
                    p->endChangeGesture();
                }
            }
            safe->statusBanner_ = msg;
            safe->statusBannerTicks_ = 90;
            safe->refreshFromProcessorNow();
        });
}

bool OpenZetaEditor::isInterestedInFileDrag(const juce::StringArray& files) {
    for (const auto& f : files) {
        const auto lc = f.toLowerCase();
        if (lc.endsWith(".fxb") || lc.endsWith(".fxp") || lc.endsWith(".zip")
            || lc.endsWith(".wav") || lc.endsWith(".aif") || lc.endsWith(".aiff") || lc.endsWith(".flac"))
            return true;
    }
    return false;
}

void OpenZetaEditor::fileDragEnter(const juce::StringArray&, int, int) {
    dragOver_ = true;
    repaint();
}

void OpenZetaEditor::fileDragExit(const juce::StringArray&) {
    dragOver_ = false;
    repaint();
}

void OpenZetaEditor::filesDropped(const juce::StringArray& files, int, int) {
    dragOver_ = false;
    for (const auto& path : files) {
        const juce::File f(path);
        if (!f.existsAsFile())
            continue;
        juce::String msg;
        if (f.hasFileExtension(".wav;aif;aiff;flac")) {
            if (proc_.loadUserWavFile(selectedOsc_, f, msg)) {
                if (auto* p = proc_.apvts().getParameter(oscParamId(selectedOsc_, "wave")))
                    p->setValueNotifyingHost(p->convertTo0to1(static_cast<float>(zeta::kNumFactoryWaves + selectedOsc_)));
            }
        } else {
            proc_.importPresetOrBankFile(f, msg);
        }
        statusBanner_ = msg;
        statusBannerTicks_ = 90;
    }
    refreshFromProcessorNow();
    repaint();
}

bool OpenZetaEditor::keyPressed(const juce::KeyPress& key) {
    const bool textFocused = dynamic_cast<juce::TextEditor*>(juce::Component::getCurrentlyFocusedComponent()) != nullptr;
    const bool modalOpen = juce::ModalComponentManager::getInstance()->getNumModalComponents() > 0;
    const bool browserOpen = patchBrowser_ != nullptr && patchBrowser_->isVisible();
    const bool settingsOpen = settingsDialog_ != nullptr && settingsDialog_->isVisible();

    if (key.isKeyCode(juce::KeyPress::escapeKey)) {
        if (proc_.midiCc().isLearning()) { proc_.midiCc().cancelLearn(); return true; }
        if (browserOpen) { closePatchBrowser(); return true; }
        if (settingsOpen) { closeSettingsDialog(); return true; }
        if (!textFocused && !modalOpen) {
            proc_.triggerPanic();
            releaseAllQwertyNotes();
            return true;
        }
        return false;
    }
    if ((key.getModifiers().isCommandDown() || key.getModifiers().isCtrlDown())
        && !textFocused && !modalOpen && !browserOpen && !settingsOpen
        && (key.getKeyCode() == 'z' || key.getKeyCode() == 'Z'
            || key.getTextCharacter() == 'z' || key.getTextCharacter() == 'Z')) {
        if (key.getModifiers().isShiftDown()) proc_.redoEdit();
        else proc_.undoEdit();
        refreshFromProcessorNow();
        return true;
    }
    return false;
}

juce::String OpenZetaEditor::runGeometryAndTooltipAudit() {
    layoutLogicalStage();

    auto auditContainer = [](juce::Component& parent, const juce::String& name) -> juce::String {
        std::vector<juce::Component*> vis;
        for (int i = 0; i < parent.getNumChildComponents(); ++i) {
            auto* c = parent.getChildComponent(i);
            if (c != nullptr && c->isVisible()) {
                const auto b = c->getBounds();
                if (b.getWidth() <= 0 || b.getHeight() <= 0)
                    return name + ": zero-sized child " + c->getTitle();
                if (!parent.getLocalBounds().contains(b))
                    return name + ": child out of parent bounds (" + c->getTitle() + " " + b.toString() + ")";
                if (auto* tc = dynamic_cast<juce::TooltipClient*>(c)) {
                    // AnalogUnisonStrip returns hover-dependent tooltip; check others strictly
                    if (dynamic_cast<suite::AnalogUnisonStrip*>(c) == nullptr && tc->getTooltip().trim().isEmpty())
                        return name + ": missing tooltip on " + c->getTitle() + " at " + b.toString();
                }
                vis.push_back(c);
            }
        }
        for (size_t i = 0; i < vis.size(); ++i) {
            for (size_t j = i + 1; j < vis.size(); ++j) {
                if (vis[i]->getBounds().intersects(vis[j]->getBounds())) {
                    return name + ": overlap between [" + vis[i]->getTitle() + " " + vis[i]->getBounds().toString()
                         + "] and [" + vis[j]->getTitle() + " " + vis[j]->getBounds().toString() + "]";
                }
            }
        }
        return {};
    };

    const int savedTab = activeTab_;

    setWorkstationTab(0);
    layoutLogicalStage();
    if (const auto e0 = auditContainer(stage_, "Stage(Tab0)"); e0.isNotEmpty()) return e0;
    if (const auto e1 = auditContainer(synthPage_, "SynthPage"); e1.isNotEmpty()) return e1;
    if (const auto e2 = auditContainer(*toolbar_, "SuiteToolbar"); e2.isNotEmpty()) return e2;

    setWorkstationTab(1);
    layoutLogicalStage();
    if (const auto e3 = auditContainer(stage_, "Stage(Tab1)"); e3.isNotEmpty()) return e3;
    if (const auto e4 = auditContainer(matrixFxPage_, "MatrixFxPage"); e4.isNotEmpty()) return e4;

    setWorkstationTab(savedTab);
    layoutLogicalStage();
    return {};
}

} // namespace zeta_plugin

juce::AudioProcessorEditor* zeta_plugin::OpenZetaProcessor::createEditor() {
    return new zeta_plugin::OpenZetaEditor(*this);
}
