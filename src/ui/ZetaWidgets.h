// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "plugin/PluginProcessor.h"
#include "ui/ZetaTheme.h"

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <array>
#include <functional>

namespace zeta_ui {

using ParamMenuFn = std::function<void(const juce::String& paramId, juce::Component& anchor)>;

// Tactile illuminated workstation button that ignores right-click & Alt-click (SUITE-039).
class ZetaActionButton final : public juce::TextButton {
public:
    ZetaActionButton(const juce::String& text,
                     const juce::String& tooltipText,
                     juce::Colour accent = ZetaPalette::amber);

    void setActiveState(bool active, juce::String badgeText = {});
    void setAccentColour(juce::Colour c);
    void setHasLedDot(bool hasDot, bool ledLit = false);
    std::function<void(juce::Component&)> onContextMenu;

    void paintButton(juce::Graphics& g, bool shouldDrawButtonAsHighlighted, bool shouldDrawButtonAsDown) override;
    void mouseDown(const juce::MouseEvent& e) override;
    void mouseDrag(const juce::MouseEvent& e) override;
    void mouseUp(const juce::MouseEvent& e) override;

private:
    juce::Colour accent_;
    juce::String badge_;
    bool active_ = false;
    bool hasLed_ = false;
    bool ledLit_ = false;
    bool ignoreGesture_ = false;
};

// Machined 270-degree studio rotary knob bound to an APVTS parameter (rebindable across Osc/EG/LFO tabs!).
class ZetaRotaryKnob final : public juce::Component,
                             public juce::SettableTooltipClient {
public:
    ZetaRotaryKnob(juce::AudioProcessorValueTreeState& apvts,
                   const juce::String& paramId,
                   const juce::String& labelText,
                   const juce::String& tooltipText,
                   ParamMenuFn onMenu,
                   juce::Colour accent = ZetaPalette::amber,
                   bool bipolar = false);
    ~ZetaRotaryKnob() override;

    void bindParam(const juce::String& newParamId, const juce::String& newTooltip = {});
    void setScrollWheelEnabled(bool enabled) noexcept { slider_.setScrollWheelEnabled(enabled); }
    const juce::String& paramId() const noexcept { return paramId_; }

    void paint(juce::Graphics& g) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent& e) override;

private:
    class InnerSlider final : public juce::Slider {
    public:
        explicit InnerSlider(ZetaRotaryKnob& owner) : owner_(owner) {}
        void mouseDown(const juce::MouseEvent& e) override;
        void mouseDrag(const juce::MouseEvent& e) override;
        void mouseUp(const juce::MouseEvent& e) override;
        void mouseDoubleClick(const juce::MouseEvent& e) override;
    private:
        ZetaRotaryKnob& owner_;
        bool menuClick_ = false;
    };

    juce::AudioProcessorValueTreeState& apvts_;
    juce::String paramId_;
    juce::String label_;
    ParamMenuFn onMenu_;
    juce::Colour accent_;
    bool bipolar_ = false;
    InnerSlider slider_;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attachment_;
};

// Precision vertical studio fader (used for the 14 Waveshapers, 8x 6-Stage EG sliders, and 7-Band Graphic EQ).
class ZetaVerticalFader final : public juce::Component,
                                public juce::SettableTooltipClient {
public:
    ZetaVerticalFader(juce::AudioProcessorValueTreeState& apvts,
                      const juce::String& paramId,
                      const juce::String& shortLabel,
                      const juce::String& tooltipText,
                      ParamMenuFn onMenu,
                      juce::Colour accent = ZetaPalette::amber,
                      bool bipolarCenter = false);
    ~ZetaVerticalFader() override;

    void bindParam(const juce::String& newParamId, const juce::String& newTooltip = {}, bool bipolarCenter = false);
    void setScrollWheelEnabled(bool enabled) noexcept { slider_.setScrollWheelEnabled(enabled); }
    const juce::String& paramId() const noexcept { return paramId_; }

    void paint(juce::Graphics& g) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent& e) override;

private:
    class InnerSlider final : public juce::Slider {
    public:
        explicit InnerSlider(ZetaVerticalFader& owner) : owner_(owner) {}
        void mouseDown(const juce::MouseEvent& e) override;
        void mouseDrag(const juce::MouseEvent& e) override;
        void mouseUp(const juce::MouseEvent& e) override;
        void mouseDoubleClick(const juce::MouseEvent& e) override;
    private:
        ZetaVerticalFader& owner_;
        bool menuClick_ = false;
    };

    juce::AudioProcessorValueTreeState& apvts_;
    juce::String paramId_;
    juce::String label_;
    ParamMenuFn onMenu_;
    juce::Colour accent_;
    bool bipolar_ = false;
    InnerSlider slider_;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attachment_;
};

// Compact horizontal slider bar for Modulation Matrix Min & Bipolar Amount cells.
class ZetaMatrixBar final : public juce::Component,
                            public juce::SettableTooltipClient {
public:
    ZetaMatrixBar(juce::AudioProcessorValueTreeState& apvts,
                  const juce::String& paramId,
                  const juce::String& tooltipText,
                  ParamMenuFn onMenu,
                  juce::Colour accent,
                  bool bipolar);
    ~ZetaMatrixBar() override;

    void setScrollWheelEnabled(bool enabled) noexcept { slider_.setScrollWheelEnabled(enabled); }
    const juce::String& paramId() const noexcept { return paramId_; }

    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    class InnerSlider final : public juce::Slider {
    public:
        explicit InnerSlider(ZetaMatrixBar& owner) : owner_(owner) {}
        void mouseDown(const juce::MouseEvent& e) override;
        void mouseDrag(const juce::MouseEvent& e) override;
        void mouseUp(const juce::MouseEvent& e) override;
        void mouseDoubleClick(const juce::MouseEvent& e) override;
    private:
        ZetaMatrixBar& owner_;
        bool menuClick_ = false;
    };

    juce::AudioProcessorValueTreeState& apvts_;
    juce::String paramId_;
    ParamMenuFn onMenu_;
    juce::Colour accent_;
    bool bipolar_ = false;
    InnerSlider slider_;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attachment_;
};

// Dark OLED-styled parameter ComboBox with right-click / Alt-click CC Learn & Lock context menu.
class ZetaParamCombo final : public juce::Component,
                             public juce::SettableTooltipClient {
public:
    ZetaParamCombo(juce::AudioProcessorValueTreeState& apvts,
                   const juce::String& paramId,
                   const juce::String& tooltipText,
                   ParamMenuFn onMenu,
                   juce::Colour accent = ZetaPalette::amber);
    ~ZetaParamCombo() override;

    void bindParam(const juce::String& newParamId, const juce::String& newTooltip = {});
    const juce::String& paramId() const noexcept { return paramId_; }

    void resized() override;

private:
    class InnerCombo final : public juce::ComboBox {
    public:
        explicit InnerCombo(ZetaParamCombo& owner) : owner_(owner) {}
        void mouseDown(const juce::MouseEvent& e) override;
    private:
        ZetaParamCombo& owner_;
    };

    class ComboLaf final : public juce::LookAndFeel_V4 {
    public:
        explicit ComboLaf(juce::Colour accent) : accent_(accent) {}
        void drawComboBox(juce::Graphics& g, int w, int h, bool isDown,
                          int bx, int by, int bw, int bh, juce::ComboBox& box) override;
        juce::Font getComboBoxFont(juce::ComboBox&) override;
        juce::Font getPopupMenuFont() override;
    private:
        juce::Colour accent_;
    };

    void rebuildItemsFromParameter();

    juce::AudioProcessorValueTreeState& apvts_;
    juce::String paramId_;
    ParamMenuFn onMenu_;
    ComboLaf laf_;
    InnerCombo combo_;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> attachment_;
};

// ============================================================================
// Real-Time OLED Scopes & Interactive 2D X-Y Pad / Performance Deck
// ============================================================================

// Live Anti-Aliased Waveshaper Single-Cycle Waveform + 48-Bin Harmonic FFT Spectrum OLED Scope
class ZetaWaveSpectrumScope final : public juce::Component,
                                    public juce::SettableTooltipClient {
public:
    ZetaWaveSpectrumScope();
    void updateData(int oscIndex,
                    const juce::String& waveTitle,
                    const juce::String& modeTitle,
                    const std::array<float, zeta::ZetaShapedWavetable::kPreviewPoints>& wave,
                    const std::array<float, zeta::ZetaShapedWavetable::kSpectrumBars>& spec);
    void paint(juce::Graphics& g) override;

private:
    int oscIdx_ = 0;
    juce::String waveTitle_{"Vintage Saw 1"};
    juce::String modeTitle_{"FMULTI"};
    std::array<float, zeta::ZetaShapedWavetable::kPreviewPoints> wave_{};
    std::array<float, zeta::ZetaShapedWavetable::kSpectrumBars> spec_{};
};

// Live Dual 36 dB Separation Filter Frequency Response OLED Plot
class ZetaFilterResponseScope final : public juce::Component,
                                      public juce::SettableTooltipClient {
public:
    ZetaFilterResponseScope();
    void updateFilters(const zeta::FilterParams& f1, const zeta::FilterParams& f2, int routing);
    void paint(juce::Graphics& g) override;

private:
    zeta::FilterParams f1_{};
    zeta::FilterParams f2_{};
    int routing_ = 1;
};

// Live 6-Stage Sloped Envelope Curve OLED Plot
class ZetaEnvelopeScope final : public juce::Component,
                                public juce::SettableTooltipClient {
public:
    ZetaEnvelopeScope();
    void updateEnvelope(int egIndex, const zeta::EgParams& eg);
    void paint(juce::Graphics& g) override;

private:
    int egIdx_ = 0;
    zeta::EgParams eg_{};
    std::array<float, 160> curve_{};
};

// Live Dual-Wave Morphing LFO Cycle OLED Scope
class ZetaLfoMorphScope final : public juce::Component,
                                public juce::SettableTooltipClient {
public:
    explicit ZetaLfoMorphScope(const zeta::ZetaWaveLibrary& lib);
    void updateLfo(int lfoIndex, const zeta::LfoParams& lfo);
    void paint(juce::Graphics& g) override;

private:
    const zeta::ZetaWaveLibrary& lib_;
    int lfoIdx_ = 0;
    zeta::LfoParams lfo_{};
    std::array<float, 128> cycle_{};
};

// Live 7-Band Graphic EQ + 30-Curve Cabinet Simulator Composite Response OLED Scope
class ZetaEqSimScope final : public juce::Component,
                             public juce::SettableTooltipClient {
public:
    ZetaEqSimScope();
    void updateFx(const zeta::FxParams& fx);
    void paint(juce::Graphics& g) override;

private:
    zeta::FxParams fx_{};
};

// Interactive 2D X-Y Vector Morph Pad bound to xy_x & xy_y
class ZetaXyMorphPad final : public juce::Component,
                             public juce::SettableTooltipClient {
public:
    ZetaXyMorphPad(juce::AudioProcessorValueTreeState& apvts, ParamMenuFn onMenu);

    void syncFromApvts();
    void paint(juce::Graphics& g) override;
    void mouseDown(const juce::MouseEvent& e) override;
    void mouseDrag(const juce::MouseEvent& e) override;
    void mouseUp(const juce::MouseEvent& e) override;
    void mouseDoubleClick(const juce::MouseEvent& e) override;

private:
    void setXYFromPosition(juce::Point<float> pos);
    juce::Rectangle<float> padArea() const noexcept;

    juce::AudioProcessorValueTreeState& apvts_;
    ParamMenuFn onMenu_;
    float xVal_ = 0.5f;
    float yVal_ = 0.5f;
    bool dragging_ = false;
};

// Bottom Collapsible Performance Deck: Pitch Wheel, Mod Wheel, & 61-Key Interactive Keyboard (C2..C7)
class ZetaPerformanceDeck final : public juce::Component,
                                  public juce::SettableTooltipClient {
public:
    static constexpr int kFirstNote = 36; // C2
    static constexpr int kNumKeys = 61;   // C2..C7

    explicit ZetaPerformanceDeck(zeta_plugin::OpenZetaProcessor& proc);

    void updateFromSnapshot(uint64_t heldLo, uint64_t heldHi, int pitchBend14, int modWheel7);
    void releaseActiveInputs();
    void paint(juce::Graphics& g) override;
    void mouseDown(const juce::MouseEvent& e) override;
    void mouseDrag(const juce::MouseEvent& e) override;
    void mouseUp(const juce::MouseEvent& e) override;
    void mouseDoubleClick(const juce::MouseEvent& e) override;

private:
    enum class DragTarget : uint8_t { None = 0, PitchWheel, ModWheel, Keys };

    juce::Rectangle<float> pitchWheelRect() const noexcept;
    juce::Rectangle<float> modWheelRect() const noexcept;
    juce::Rectangle<float> keybedRect() const noexcept;
    int noteAtPoint(juce::Point<float> pt) const noexcept;
    bool isNoteHeld(int midiNote) const noexcept;
    static bool isBlackKey(int midiNote) noexcept;

    zeta_plugin::OpenZetaProcessor& proc_;
    uint64_t heldLo_ = 0u;
    uint64_t heldHi_ = 0u;
    int bend14_ = 8192;
    int mod7_ = 0;
    DragTarget dragTarget_ = DragTarget::None;
    int mouseHeldNote_ = -1;
};

} // namespace zeta_ui
