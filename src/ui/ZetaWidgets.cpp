// SPDX-License-Identifier: MPL-2.0
#include "ui/ZetaWidgets.h"
#include "dsp/ZetaFilter.h"
#include "dsp/ZetaFx.h"
#include "dsp/ZetaMod.h"

#include <algorithm>
#include <cmath>

namespace zeta_ui {

namespace {

inline MidiCcMapping* processorMidiCc(juce::AudioProcessorValueTreeState& apvts) noexcept {
    if (auto* proc = dynamic_cast<zeta_plugin::OpenZetaProcessor*>(&apvts.processor))
        return &proc->midiCc();
    return nullptr;
}

} // namespace

// ============================================================================
// ZetaActionButton (SUITE-039 protected)
// ============================================================================

ZetaActionButton::ZetaActionButton(const juce::String& text,
                                   const juce::String& tooltipText,
                                   juce::Colour accent)
    : juce::TextButton(text), accent_(accent) {
    setTitle(text);
    setDescription(tooltipText);
    setTooltip(tooltipText);
    setWantsKeyboardFocus(false);
}

void ZetaActionButton::setActiveState(bool active, juce::String badgeText) {
    if (active_ == active && badge_ == badgeText)
        return;
    active_ = active;
    badge_ = std::move(badgeText);
    repaint();
}

void ZetaActionButton::setAccentColour(juce::Colour c) {
    accent_ = c;
    repaint();
}

void ZetaActionButton::setHasLedDot(bool hasDot, bool ledLit) {
    if (hasLed_ == hasDot && ledLit_ == ledLit)
        return;
    hasLed_ = hasDot;
    ledLit_ = ledLit;
    repaint();
}

void ZetaActionButton::mouseDown(const juce::MouseEvent& e) {
    ignoreGesture_ = e.mods.isPopupMenu() || e.mods.isAltDown();
    if (ignoreGesture_) {
        if (onContextMenu)
            onContextMenu(*this);
        return;
    }
    juce::TextButton::mouseDown(e);
}

void ZetaActionButton::mouseDrag(const juce::MouseEvent& e) {
    if (!ignoreGesture_)
        juce::TextButton::mouseDrag(e);
}

void ZetaActionButton::mouseUp(const juce::MouseEvent& e) {
    if (!ignoreGesture_)
        juce::TextButton::mouseUp(e);
    ignoreGesture_ = false;
}

void ZetaActionButton::paintButton(juce::Graphics& g, bool highlighted, bool down) {
    const auto b = getLocalBounds().toFloat().reduced(0.5f);
    const bool lit = active_ || getToggleState();

    juce::Colour bgTop = lit ? accent_.withAlpha(0.24f) : juce::Colour(0xff1b212d);
    juce::Colour bgBot = lit ? accent_.withAlpha(0.12f) : juce::Colour(0xff12161f);
    if (highlighted && !lit)
        bgTop = bgTop.brighter(0.10f);
    if (down)
        bgTop = bgBot;

    juce::ColourGradient grad(bgTop, b.getX(), b.getY(), bgBot, b.getX(), b.getBottom(), false);
    g.setGradientFill(grad);
    g.fillRoundedRectangle(b, 3.5f);

    g.setColour(lit ? accent_ : (highlighted ? ZetaPalette::inkMuted : ZetaPalette::cardBorder));
    g.drawRoundedRectangle(b, 3.5f, lit ? 1.3f : 1.0f);

    if (lit) {
        g.setColour(accent_);
        g.fillRoundedRectangle(b.getX() + 4.0f, b.getBottom() - 2.5f, b.getWidth() - 8.0f, 2.0f, 1.0f);
    }

    float textX = b.getX() + 4.0f;
    if (hasLed_) {
        const float ledR = 5.5f;
        const float lx = b.getX() + 6.5f;
        const float ly = (badge_.isNotEmpty() ? (b.getY() + 7.5f) : (b.getCentreY() - ledR * 0.5f));
        g.setColour(ledLit_ ? ZetaPalette::emerald : juce::Colour(0xff2a3240));
        g.fillEllipse(lx, ly, ledR, ledR);
        textX = lx + ledR + 3.5f;
    }

    if (badge_.isNotEmpty()) {
        g.setColour(lit ? ZetaPalette::inkBright : ZetaPalette::inkNormal);
        g.setFont(ZetaFonts::instance().labelBold(10.5f));
        g.drawText(getButtonText(),
                   static_cast<int>(textX), static_cast<int>(b.getY() + 1.0f),
                   static_cast<int>(b.getRight() - textX - 3.0f), 13,
                   hasLed_ ? juce::Justification::centredLeft : juce::Justification::centred, false);

        g.setColour(lit ? accent_.brighter(0.3f) : ZetaPalette::inkMuted);
        g.setFont(ZetaFonts::instance().mono(8.8f));
        g.drawText(badge_,
                   static_cast<int>(b.getX() + 3.0f), static_cast<int>(b.getY() + 13.5f),
                   static_cast<int>(b.getWidth() - 6.0f), 11,
                   juce::Justification::centred, true);
    } else {
        g.setColour(lit ? ZetaPalette::inkBright : ZetaPalette::inkNormal);
        g.setFont(ZetaFonts::instance().labelBold(11.0f));
        g.drawText(getButtonText(),
                   static_cast<int>(textX), static_cast<int>(b.getY()),
                   static_cast<int>(b.getRight() - textX - 4.0f), static_cast<int>(b.getHeight()),
                   hasLed_ ? juce::Justification::centredLeft : juce::Justification::centred, false);
    }
}

// ============================================================================
// ZetaRotaryKnob
// ============================================================================

ZetaRotaryKnob::ZetaRotaryKnob(juce::AudioProcessorValueTreeState& apvts,
                               const juce::String& paramId,
                               const juce::String& labelText,
                               const juce::String& tooltipText,
                               ParamMenuFn onMenu,
                               juce::Colour accent,
                               bool bipolar)
    : apvts_(apvts),
      paramId_(paramId),
      label_(labelText),
      onMenu_(std::move(onMenu)),
      accent_(accent),
      bipolar_(bipolar),
      slider_(*this) {
    setTitle(labelText);
    setTooltip(tooltipText);

    slider_.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
    slider_.setTextBoxStyle(juce::Slider::NoTextBox, true, 0, 0);
    slider_.setPopupDisplayEnabled(false, false, nullptr);
    slider_.setTooltip(tooltipText);
    slider_.setAlpha(0.0f); // Custom high-precision paint on parent, full JUCE mouse/wheel/double-click handling!
    slider_.onValueChange = [this]() { repaint(); };
    addAndMakeVisible(slider_);

    bindParam(paramId, tooltipText);
}

ZetaRotaryKnob::~ZetaRotaryKnob() = default;

void ZetaRotaryKnob::bindParam(const juce::String& newParamId, const juce::String& newTooltip) {
    attachment_.reset();
    paramId_ = newParamId;
    if (newTooltip.isNotEmpty()) {
        setTooltip(newTooltip);
        slider_.setTooltip(newTooltip);
    }
    if (auto* p = apvts_.getParameter(paramId_)) {
        attachment_ = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(apvts_, paramId_, slider_);
        slider_.setDoubleClickReturnValue(true, static_cast<double>(p->convertFrom0to1(p->getDefaultValue())));
    }
    repaint();
}

void ZetaRotaryKnob::InnerSlider::mouseDown(const juce::MouseEvent& e) {
    menuClick_ = e.mods.isPopupMenu() || e.mods.isAltDown();
    if (menuClick_) {
        if (owner_.onMenu_)
            owner_.onMenu_(owner_.paramId_, owner_);
        return;
    }
    auto* cc = processorMidiCc(owner_.apvts_);
    if (cc != nullptr && cc->isLocked(owner_.paramId_))
        return;
    if (e.mods.isCommandDown() || e.mods.isCtrlDown()) {
        if (cc != nullptr)
            cc->resetParamToDefault(owner_.paramId_);
        else if (auto* p = owner_.apvts_.getParameter(owner_.paramId_)) {
            p->beginChangeGesture();
            p->setValueNotifyingHost(p->getDefaultValue());
            p->endChangeGesture();
        }
        owner_.repaint();
        return;
    }
    juce::Slider::mouseDown(e);
}

void ZetaRotaryKnob::InnerSlider::mouseDoubleClick(const juce::MouseEvent& e) {
    if (e.mods.isPopupMenu() || e.mods.isAltDown())
        return;
    auto* cc = processorMidiCc(owner_.apvts_);
    if (cc != nullptr) {
        if (!cc->isLocked(owner_.paramId_))
            cc->resetParamToDefault(owner_.paramId_);
        owner_.repaint();
        return;
    }
    juce::Slider::mouseDoubleClick(e);
}

void ZetaRotaryKnob::InnerSlider::mouseDrag(const juce::MouseEvent& e) {
    if (!menuClick_)
        juce::Slider::mouseDrag(e);
}

void ZetaRotaryKnob::InnerSlider::mouseUp(const juce::MouseEvent& e) {
    if (!menuClick_)
        juce::Slider::mouseUp(e);
    menuClick_ = false;
}

void ZetaRotaryKnob::mouseDown(const juce::MouseEvent& e) {
    if ((e.mods.isPopupMenu() || e.mods.isAltDown()) && onMenu_)
        onMenu_(paramId_, *this);
}

void ZetaRotaryKnob::resized() {
    slider_.setBounds(getLocalBounds());
}

void ZetaRotaryKnob::paint(juce::Graphics& g) {
    const auto b = getLocalBounds().toFloat();
    const bool compact = (b.getHeight() < 52.0f);

    const float topLabelH = compact ? 11.0f : 13.0f;
    const float botValH   = compact ? 10.0f : 13.0f;
    const float dialSpace = std::max(16.0f, b.getHeight() - topLabelH - botValH);
    const float radius    = std::min(b.getWidth() * 0.44f, dialSpace * 0.46f);
    const float cx        = b.getCentreX();
    const float cy        = b.getY() + topLabelH + dialSpace * 0.5f;

    // Top parameter label
    g.setColour(ZetaPalette::inkNormal);
    g.setFont(ZetaFonts::instance().labelBold(compact ? 9.5f : 10.2f));
    g.drawText(label_, 0, 0, getWidth(), static_cast<int>(topLabelH), juce::Justification::centred, false);

    // Normalized value [0..1]
    float norm = 0.0f;
    juce::String valStr;
    if (auto* p = apvts_.getParameter(paramId_)) {
        if (const auto* cc = processorMidiCc(apvts_)) {
            norm = std::clamp(p->convertTo0to1(cc->valueFor(paramId_)), 0.0f, 1.0f);
            valStr = cc->formattedValueFor(paramId_);
        } else {
            norm = std::clamp(p->getValue(), 0.0f, 1.0f);
            valStr = p->getCurrentValueAsText();
        }
    } else {
        norm = static_cast<float>(slider_.valueToProportionOfLength(slider_.getValue()));
        valStr = juce::String(slider_.getValue(), 2);
    }

    constexpr float startAng = -2.3561945f; // -135 deg
    constexpr float endAng   =  2.3561945f; // +135 deg
    const float curAng       = startAng + norm * (endAng - startAng);

    // Background arc track
    juce::Path bgArc;
    bgArc.addCentredArc(cx, cy, radius, radius, 0.0f, startAng, endAng, true);
    g.setColour(ZetaPalette::trackDark);
    g.strokePath(bgArc, juce::PathStrokeType(3.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    // Active illuminated value arc
    const float anchorAng = bipolar_ ? 0.0f : startAng;
    if (std::abs(curAng - anchorAng) > 0.02f) {
        juce::Path valArc;
        valArc.addCentredArc(cx, cy, radius, radius, 0.0f,
                             std::min(anchorAng, curAng), std::max(anchorAng, curAng), true);
        g.setColour(accent_.withAlpha(0.26f));
        g.strokePath(valArc, juce::PathStrokeType(5.4f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        g.setColour(accent_);
        g.strokePath(valArc, juce::PathStrokeType(2.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    // Machined gunmetal rotary cap
    const float capR = std::max(6.0f, radius - 4.2f);
    juce::ColourGradient capGrad(ZetaPalette::knobBodyTop, cx, cy - capR,
                                 ZetaPalette::knobBodyBot, cx, cy + capR, false);
    g.setGradientFill(capGrad);
    g.fillEllipse(cx - capR, cy - capR, capR * 2.0f, capR * 2.0f);

    g.setColour(ZetaPalette::cardBorder.brighter(0.2f));
    g.drawEllipse(cx - capR, cy - capR, capR * 2.0f, capR * 2.0f, 1.0f);

    // Pointer line (JUCE 12-o'clock angle convention: x = sin(a), y = -cos(a))
    const float px0 = cx + std::sin(curAng) * (capR * 0.28f);
    const float py0 = cy - std::cos(curAng) * (capR * 0.28f);
    const float px1 = cx + std::sin(curAng) * (capR * 0.88f);
    const float py1 = cy - std::cos(curAng) * (capR * 0.88f);
    g.setColour(ZetaPalette::inkBright);
    g.drawLine(px0, py0, px1, py1, 1.9f);

    // Bottom numeric readout
    g.setColour(ZetaPalette::inkMuted.brighter(0.25f));
    g.setFont(ZetaFonts::instance().mono(compact ? 8.8f : 9.4f));
    g.drawText(valStr, 0, static_cast<int>(b.getHeight() - botValH),
               getWidth(), static_cast<int>(botValH), juce::Justification::centred, true);
}

// ============================================================================
// ZetaVerticalFader
// ============================================================================

ZetaVerticalFader::ZetaVerticalFader(juce::AudioProcessorValueTreeState& apvts,
                                     const juce::String& paramId,
                                     const juce::String& shortLabel,
                                     const juce::String& tooltipText,
                                     ParamMenuFn onMenu,
                                     juce::Colour accent,
                                     bool bipolarCenter)
    : apvts_(apvts),
      paramId_(paramId),
      label_(shortLabel),
      onMenu_(std::move(onMenu)),
      accent_(accent),
      bipolar_(bipolarCenter),
      slider_(*this) {
    setTitle(shortLabel);
    setTooltip(tooltipText);

    slider_.setSliderStyle(juce::Slider::LinearVertical);
    slider_.setTextBoxStyle(juce::Slider::NoTextBox, true, 0, 0);
    slider_.setTooltip(tooltipText);
    slider_.setAlpha(0.0f);
    slider_.onValueChange = [this]() { repaint(); };
    addAndMakeVisible(slider_);

    bindParam(paramId, tooltipText, bipolarCenter);
}

ZetaVerticalFader::~ZetaVerticalFader() = default;

void ZetaVerticalFader::bindParam(const juce::String& newParamId,
                                  const juce::String& newTooltip,
                                  bool bipolarCenter) {
    attachment_.reset();
    paramId_ = newParamId;
    bipolar_ = bipolarCenter;
    if (newTooltip.isNotEmpty()) {
        setTooltip(newTooltip);
        slider_.setTooltip(newTooltip);
    }
    if (auto* p = apvts_.getParameter(paramId_)) {
        attachment_ = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(apvts_, paramId_, slider_);
        slider_.setDoubleClickReturnValue(true, static_cast<double>(p->convertFrom0to1(p->getDefaultValue())));
    }
    repaint();
}

void ZetaVerticalFader::InnerSlider::mouseDown(const juce::MouseEvent& e) {
    menuClick_ = e.mods.isPopupMenu() || e.mods.isAltDown();
    if (menuClick_) {
        if (owner_.onMenu_)
            owner_.onMenu_(owner_.paramId_, owner_);
        return;
    }
    auto* cc = processorMidiCc(owner_.apvts_);
    if (cc != nullptr && cc->isLocked(owner_.paramId_))
        return;
    if (e.mods.isCommandDown() || e.mods.isCtrlDown()) {
        if (cc != nullptr)
            cc->resetParamToDefault(owner_.paramId_);
        else if (auto* p = owner_.apvts_.getParameter(owner_.paramId_)) {
            p->beginChangeGesture();
            p->setValueNotifyingHost(p->getDefaultValue());
            p->endChangeGesture();
        }
        owner_.repaint();
        return;
    }
    juce::Slider::mouseDown(e);
}

void ZetaVerticalFader::InnerSlider::mouseDoubleClick(const juce::MouseEvent& e) {
    if (e.mods.isPopupMenu() || e.mods.isAltDown())
        return;
    auto* cc = processorMidiCc(owner_.apvts_);
    if (cc != nullptr) {
        if (!cc->isLocked(owner_.paramId_))
            cc->resetParamToDefault(owner_.paramId_);
        owner_.repaint();
        return;
    }
    juce::Slider::mouseDoubleClick(e);
}

void ZetaVerticalFader::InnerSlider::mouseDrag(const juce::MouseEvent& e) {
    if (!menuClick_)
        juce::Slider::mouseDrag(e);
}

void ZetaVerticalFader::InnerSlider::mouseUp(const juce::MouseEvent& e) {
    if (!menuClick_)
        juce::Slider::mouseUp(e);
    menuClick_ = false;
}

void ZetaVerticalFader::resized() {
    slider_.setBounds(getLocalBounds().withTrimmedTop(14).withTrimmedBottom(14));
}

void ZetaVerticalFader::mouseDown(const juce::MouseEvent& e) {
    if ((e.mods.isPopupMenu() || e.mods.isAltDown()) && onMenu_)
        onMenu_(paramId_, *this);
}

void ZetaVerticalFader::paint(juce::Graphics& g) {
    const auto b = getLocalBounds().toFloat();
    constexpr float topH = 14.0f;
    constexpr float botH = 14.0f;

    g.setColour(ZetaPalette::inkNormal);
    g.setFont(ZetaFonts::instance().labelBold(9.6f));
    g.drawText(label_, 0, 0, getWidth(), static_cast<int>(topH), juce::Justification::centred, false);

    float norm = 0.0f;
    if (auto* p = apvts_.getParameter(paramId_)) {
        if (const auto* cc = processorMidiCc(apvts_))
            norm = std::clamp(p->convertTo0to1(cc->valueFor(paramId_)), 0.0f, 1.0f);
        else
            norm = std::clamp(p->getValue(), 0.0f, 1.0f);
    } else {
        norm = static_cast<float>(slider_.valueToProportionOfLength(slider_.getValue()));
    }

    const float trackTop = topH + 5.0f;
    const float trackBot = b.getHeight() - botH - 5.0f;
    const float trackH   = std::max(20.0f, trackBot - trackTop);
    const float cx       = b.getCentreX();

    // Calibration tick marks
    g.setColour(ZetaPalette::cardBorder);
    for (int t = 0; t <= 4; ++t) {
        const float ty = trackTop + (trackH * static_cast<float>(t)) * 0.25f;
        const float tickW = (t == 2) ? 16.0f : 11.0f;
        g.drawHorizontalLine(static_cast<int>(ty), cx - tickW * 0.5f, cx + tickW * 0.5f);
    }

    // Recessed fader slot
    const juce::Rectangle<float> slot(cx - 3.5f, trackTop, 7.0f, trackH);
    g.setColour(ZetaPalette::trackDark);
    g.fillRoundedRectangle(slot, 3.0f);
    g.setColour(ZetaPalette::oledRim);
    g.drawRoundedRectangle(slot, 3.0f, 1.0f);

    const float thumbY = trackBot - norm * trackH;
    const float anchorY = bipolar_ ? (trackTop + trackH * 0.5f) : trackBot;

    if (std::abs(thumbY - anchorY) > 1.0f) {
        const float y0 = std::min(anchorY, thumbY);
        const float y1 = std::max(anchorY, thumbY);
        g.setColour(accent_.withAlpha(0.88f));
        g.fillRoundedRectangle(cx - 2.2f, y0, 4.4f, y1 - y0, 2.0f);
    }

    // Studio fader cap
    const float capW = std::min(24.0f, b.getWidth() - 6.0f);
    const juce::Rectangle<float> cap(cx - capW * 0.5f, thumbY - 5.5f, capW, 11.0f);
    juce::ColourGradient capGrad(ZetaPalette::knobBodyTop.brighter(0.15f), cap.getX(), cap.getY(),
                                 ZetaPalette::knobBodyBot, cap.getX(), cap.getBottom(), false);
    g.setGradientFill(capGrad);
    g.fillRoundedRectangle(cap, 2.5f);
    g.setColour(ZetaPalette::cardBorder.brighter(0.3f));
    g.drawRoundedRectangle(cap, 2.5f, 1.0f);
    g.setColour(accent_);
    g.fillRect(cap.getX() + 3.0f, thumbY - 0.8f, cap.getWidth() - 6.0f, 1.6f);

    // Bottom formatted musical readout (dB, ms/s, %)
    juce::String txt;
    if (auto* p = apvts_.getParameter(paramId_)) {
        if (const auto* cc = processorMidiCc(apvts_))
            txt = cc->formattedValueFor(paramId_);
        else
            txt = p->getCurrentValueAsText();
    } else {
        const int dispPct = static_cast<int>(std::lround(norm * 100.0f));
        txt = bipolar_
            ? ((dispPct >= 50 ? "+" : "") + juce::String((dispPct - 50) * 2) + "%")
            : (juce::String(dispPct) + "%");
    }
    g.setColour(ZetaPalette::inkMuted.brighter(0.24f));
    g.setFont(ZetaFonts::instance().mono(8.4f));
    g.drawText(txt, 0, static_cast<int>(b.getHeight() - botH), getWidth(), static_cast<int>(botH),
               juce::Justification::centred, true);
}

// ============================================================================
// ZetaMatrixBar
// ============================================================================

ZetaMatrixBar::ZetaMatrixBar(juce::AudioProcessorValueTreeState& apvts,
                             const juce::String& paramId,
                             const juce::String& tooltipText,
                             ParamMenuFn onMenu,
                             juce::Colour accent,
                             bool bipolar)
    : apvts_(apvts),
      paramId_(paramId),
      onMenu_(std::move(onMenu)),
      accent_(accent),
      bipolar_(bipolar),
      slider_(*this) {
    setTooltip(tooltipText);
    slider_.setSliderStyle(juce::Slider::LinearHorizontal);
    slider_.setTextBoxStyle(juce::Slider::NoTextBox, true, 0, 0);
    slider_.setTooltip(tooltipText);
    slider_.setAlpha(0.0f);
    slider_.onValueChange = [this]() { repaint(); };
    addAndMakeVisible(slider_);

    if (auto* p = apvts_.getParameter(paramId_)) {
        attachment_ = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(apvts_, paramId_, slider_);
        slider_.setDoubleClickReturnValue(true, static_cast<double>(p->convertFrom0to1(p->getDefaultValue())));
    }
}

ZetaMatrixBar::~ZetaMatrixBar() = default;

void ZetaMatrixBar::InnerSlider::mouseDown(const juce::MouseEvent& e) {
    menuClick_ = e.mods.isPopupMenu() || e.mods.isAltDown();
    if (menuClick_) {
        if (owner_.onMenu_)
            owner_.onMenu_(owner_.paramId_, owner_);
        return;
    }
    auto* cc = processorMidiCc(owner_.apvts_);
    if (cc != nullptr && cc->isLocked(owner_.paramId_))
        return;
    if (e.mods.isCommandDown() || e.mods.isCtrlDown()) {
        if (cc != nullptr)
            cc->resetParamToDefault(owner_.paramId_);
        else if (auto* p = owner_.apvts_.getParameter(owner_.paramId_)) {
            p->beginChangeGesture();
            p->setValueNotifyingHost(p->getDefaultValue());
            p->endChangeGesture();
        }
        owner_.repaint();
        return;
    }
    juce::Slider::mouseDown(e);
}

void ZetaMatrixBar::InnerSlider::mouseDoubleClick(const juce::MouseEvent& e) {
    if (e.mods.isPopupMenu() || e.mods.isAltDown())
        return;
    auto* cc = processorMidiCc(owner_.apvts_);
    if (cc != nullptr) {
        if (!cc->isLocked(owner_.paramId_))
            cc->resetParamToDefault(owner_.paramId_);
        owner_.repaint();
        return;
    }
    juce::Slider::mouseDoubleClick(e);
}

void ZetaMatrixBar::InnerSlider::mouseDrag(const juce::MouseEvent& e) {
    if (!menuClick_) juce::Slider::mouseDrag(e);
}

void ZetaMatrixBar::InnerSlider::mouseUp(const juce::MouseEvent& e) {
    if (!menuClick_) juce::Slider::mouseUp(e);
    menuClick_ = false;
}

void ZetaMatrixBar::resized() {
    slider_.setBounds(getLocalBounds());
}

void ZetaMatrixBar::paint(juce::Graphics& g) {
    const auto b = getLocalBounds().toFloat().reduced(0.5f);
    g.setColour(ZetaPalette::oledBg);
    g.fillRoundedRectangle(b, 3.0f);

    float norm = 0.5f;
    if (auto* p = apvts_.getParameter(paramId_)) {
        if (const auto* cc = processorMidiCc(apvts_))
            norm = std::clamp(p->convertTo0to1(cc->valueFor(paramId_)), 0.0f, 1.0f);
        else
            norm = std::clamp(p->getValue(), 0.0f, 1.0f);
    }

    const auto inner = b.reduced(2.0f);
    const float xCur = inner.getX() + norm * inner.getWidth();
    const float xAnc = bipolar_ ? inner.getCentreX() : inner.getX();

    if (std::abs(xCur - xAnc) > 0.5f) {
        const float x0 = std::min(xAnc, xCur);
        const float x1 = std::max(xAnc, xCur);
        const juce::Colour col = (bipolar_ && norm < 0.5f) ? ZetaPalette::cyan : accent_;
        g.setColour(col.withAlpha(0.45f));
        g.fillRoundedRectangle(x0, inner.getY(), x1 - x0, inner.getHeight(), 2.0f);
    }
    if (bipolar_) {
        g.setColour(ZetaPalette::cardBorder);
        g.drawVerticalLine(static_cast<int>(inner.getCentreX()), inner.getY(), inner.getBottom());
    }

    g.setColour(ZetaPalette::oledRim);
    g.drawRoundedRectangle(b, 3.0f, 1.0f);

    const int pct = bipolar_
        ? static_cast<int>(std::lround((norm - 0.5f) * 200.0f))
        : static_cast<int>(std::lround(norm * 100.0f));
    const juce::String txt = (bipolar_ && pct > 0 ? "+" : "") + juce::String(pct) + "%";
    g.setColour(std::abs(pct) > 0 ? ZetaPalette::inkBright : ZetaPalette::inkMuted);
    g.setFont(ZetaFonts::instance().mono(9.5f));
    g.drawText(txt, getLocalBounds(), juce::Justification::centred, false);
}

// ============================================================================
// ZetaParamCombo
// ============================================================================

ZetaParamCombo::ZetaParamCombo(juce::AudioProcessorValueTreeState& apvts,
                               const juce::String& paramId,
                               const juce::String& tooltipText,
                               ParamMenuFn onMenu,
                               juce::Colour accent)
    : apvts_(apvts),
      paramId_(paramId),
      onMenu_(std::move(onMenu)),
      laf_(accent),
      combo_(*this) {
    setTooltip(tooltipText);
    combo_.setLookAndFeel(&laf_);
    combo_.setTooltip(tooltipText);
    combo_.setWantsKeyboardFocus(false);
    addAndMakeVisible(combo_);

    bindParam(paramId, tooltipText);
}

ZetaParamCombo::~ZetaParamCombo() {
    attachment_.reset();
    combo_.setLookAndFeel(nullptr);
}

void ZetaParamCombo::InnerCombo::mouseDown(const juce::MouseEvent& e) {
    if (e.mods.isPopupMenu() || e.mods.isAltDown()) {
        if (owner_.onMenu_)
            owner_.onMenu_(owner_.paramId_, owner_);
        return;
    }
    juce::ComboBox::mouseDown(e);
}

void ZetaParamCombo::rebuildItemsFromParameter() {
    combo_.clear(juce::dontSendNotification);
    if (auto* choice = dynamic_cast<juce::AudioParameterChoice*>(apvts_.getParameter(paramId_))) {
        for (int i = 0; i < choice->choices.size(); ++i)
            combo_.addItem(choice->choices[i], i + 1);
    } else if (auto* intParam = dynamic_cast<juce::AudioParameterInt*>(apvts_.getParameter(paramId_))) {
        const auto rng = intParam->getRange();
        int id = 1;
        for (int v = rng.getStart(); v <= rng.getEnd(); ++v) {
            const float n = intParam->convertTo0to1(static_cast<float>(v));
            combo_.addItem(static_cast<juce::RangedAudioParameter*>(intParam)->getText(n, 32), id++);
        }
    }
}

void ZetaParamCombo::bindParam(const juce::String& newParamId, const juce::String& newTooltip) {
    attachment_.reset();
    paramId_ = newParamId;
    if (newTooltip.isNotEmpty()) {
        setTooltip(newTooltip);
        combo_.setTooltip(newTooltip);
    }
    rebuildItemsFromParameter();
    if (apvts_.getParameter(paramId_) != nullptr)
        attachment_ = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(apvts_, paramId_, combo_);
}

void ZetaParamCombo::resized() {
    combo_.setBounds(getLocalBounds());
}

void ZetaParamCombo::ComboLaf::drawComboBox(juce::Graphics& g, int w, int h, bool /*isDown*/,
                                            int /*bx*/, int /*by*/, int /*bw*/, int /*bh*/,
                                            juce::ComboBox& box) {
    const juce::Rectangle<float> r(0.5f, 0.5f, static_cast<float>(w) - 1.0f, static_cast<float>(h) - 1.0f);
    g.setColour(ZetaPalette::oledBg);
    g.fillRoundedRectangle(r, 3.2f);
    g.setColour(box.isMouseOver() ? accent_ : ZetaPalette::oledRim.brighter(0.15f));
    g.drawRoundedRectangle(r, 3.2f, 1.0f);

    // Crisp chevron arrow
    const float ax = static_cast<float>(w) - 12.0f;
    const float ay = static_cast<float>(h) * 0.5f - 1.5f;
    juce::Path p;
    p.startNewSubPath(ax - 3.5f, ay);
    p.lineTo(ax, ay + 3.8f);
    p.lineTo(ax + 3.5f, ay);
    g.setColour(accent_);
    g.strokePath(p, juce::PathStrokeType(1.4f));
}

juce::Font ZetaParamCombo::ComboLaf::getComboBoxFont(juce::ComboBox&) {
    return ZetaFonts::instance().labelBold(10.8f);
}

juce::Font ZetaParamCombo::ComboLaf::getPopupMenuFont() {
    return ZetaFonts::instance().labelRegular(12.0f);
}

// ============================================================================
// OLED Scopes
// ============================================================================

ZetaWaveSpectrumScope::ZetaWaveSpectrumScope() {
    setTitle("Waveshaper & Harmonic FFT Scope");
    setTooltip("Real-time bandlimited waveshaped single-cycle waveform and 48-harmonic FFT spectrum");
}

void ZetaWaveSpectrumScope::updateData(int oscIndex,
                                       const juce::String& waveTitle,
                                       const juce::String& modeTitle,
                                       const std::array<float, zeta::ZetaShapedWavetable::kPreviewPoints>& wave,
                                       const std::array<float, zeta::ZetaShapedWavetable::kSpectrumBars>& spec) {
    oscIdx_ = oscIndex;
    waveTitle_ = waveTitle;
    modeTitle_ = modeTitle;
    wave_ = wave;
    spec_ = spec;
    repaint();
}

void ZetaWaveSpectrumScope::paint(juce::Graphics& g) {
    const auto r = getLocalBounds().toFloat();
    drawOledWell(g, r);

    const auto plot = r.reduced(6.0f, 18.0f).withY(r.getY() + 18.0f);

    // 1. Background 48-bar Harmonic FFT Spectrum (Ice Cyan)
    const int nBars = static_cast<int>(spec_.size());
    const float barStep = plot.getWidth() / static_cast<float>(nBars);
    for (int i = 0; i < nBars; ++i) {
        const float mag = std::clamp(spec_[static_cast<size_t>(i)], 0.0f, 1.0f);
        if (mag < 0.01f)
            continue;
        const float bh = mag * plot.getHeight() * 0.86f;
        const float bx = plot.getX() + static_cast<float>(i) * barStep;
        g.setColour(ZetaPalette::cyan.withAlpha(0.24f));
        g.fillRect(bx, plot.getBottom() - bh, std::max(1.5f, barStep - 1.2f), bh);
        g.setColour(ZetaPalette::cyanBright.withAlpha(0.55f));
        g.fillRect(bx, plot.getBottom() - bh, std::max(1.5f, barStep - 1.2f), 1.5f);
    }

    // 2. Foreground Waveshaped Single-Cycle Waveform (Champagne Amber)
    juce::Path wp;
    juce::Path fillPath;
    const int nPts = static_cast<int>(wave_.size());
    const float midY = plot.getCentreY();
    const float ampH = plot.getHeight() * 0.44f;

    for (int i = 0; i < nPts; ++i) {
        const float px = plot.getX() + (static_cast<float>(i) / static_cast<float>(nPts - 1)) * plot.getWidth();
        const float py = midY - std::clamp(wave_[static_cast<size_t>(i)], -1.1f, 1.1f) * ampH;
        if (i == 0) {
            wp.startNewSubPath(px, py);
            fillPath.startNewSubPath(px, midY);
            fillPath.lineTo(px, py);
        } else {
            wp.lineTo(px, py);
            fillPath.lineTo(px, py);
        }
    }
    fillPath.lineTo(plot.getRight(), midY);
    fillPath.closeSubPath();

    g.setColour(ZetaPalette::amber.withAlpha(0.14f));
    g.fillPath(fillPath);

    g.setColour(ZetaPalette::amber.withAlpha(0.35f));
    g.strokePath(wp, juce::PathStrokeType(3.6f));
    g.setColour(ZetaPalette::amberBright);
    g.strokePath(wp, juce::PathStrokeType(1.6f));

    // Top HUD telemetry strip
    g.setColour(ZetaPalette::amber);
    g.setFont(ZetaFonts::instance().mono(9.5f));
    g.drawText("OSC " + juce::String(oscIdx_ + 1) + " • " + waveTitle_.toUpperCase(),
               static_cast<int>(r.getX() + 7.0f), static_cast<int>(r.getY() + 3.0f),
               static_cast<int>(r.getWidth() - 72.0f), 13, juce::Justification::centredLeft, true);

    g.setColour(ZetaPalette::cyanBright);
    g.drawText(modeTitle_,
               static_cast<int>(r.getRight() - 68.0f), static_cast<int>(r.getY() + 3.0f),
               61, 13, juce::Justification::centredRight, false);
}

// ============================================================================
// ZetaFilterResponseScope
// ============================================================================

ZetaFilterResponseScope::ZetaFilterResponseScope() {
    setTitle("Dual Filter Frequency Response");
    setTooltip("Real-time 20 Hz - 20 kHz transfer response showing 36 dB/72 dB slopes and Separation twin resonant peaks");
}

void ZetaFilterResponseScope::updateFilters(const zeta::FilterParams& f1, const zeta::FilterParams& f2, int routing) {
    f1_ = f1;
    f2_ = f2;
    routing_ = routing;
    repaint();
}

void ZetaFilterResponseScope::paint(juce::Graphics& g) {
    const auto r = getLocalBounds().toFloat();
    drawOledWell(g, r);

    const auto plot = r.reduced(8.0f, 16.0f).withY(r.getY() + 14.0f);
    constexpr int kPts = 160;
    constexpr float kSr = 48000.0f;

    auto dbToY = [&](float db) noexcept {
        const float clamped = std::clamp(db, -42.0f, 22.0f);
        const float norm = (clamped + 42.0f) / 64.0f;
        return plot.getBottom() - norm * plot.getHeight();
    };

    const bool f1On = (f1_.type != 0);
    const bool f2On = (f2_.type != 0);

    juce::Path p1, p2, pComb, fillComb;
    for (int i = 0; i < kPts; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(kPts - 1);
        const float freq = 20.0f * std::pow(1000.0f, t);
        const float px = plot.getX() + t * plot.getWidth();

        const float db1 = f1On ? zeta::ZetaStereoFilter::magnitudeResponseDb(f1_, kSr, freq) : 0.0f;
        const float db2 = f2On ? zeta::ZetaStereoFilter::magnitudeResponseDb(f2_, kSr, freq) : 0.0f;

        float combDb = 0.0f;
        if (!f1On && !f2On) {
            combDb = 0.0f;
        } else if (routing_ != 0) {
            combDb = db1 + db2;
        } else {
            const float lin1 = f1On ? std::pow(10.0f, db1 * 0.05f) : 0.0f;
            const float lin2 = f2On ? std::pow(10.0f, db2 * 0.05f) : 0.0f;
            combDb = 20.0f * std::log10(std::max(1e-4f, 0.7f * (lin1 + lin2)));
        }

        const float y1 = dbToY(db1);
        const float y2 = dbToY(db2);
        const float yc = dbToY(combDb);

        if (i == 0) {
            p1.startNewSubPath(px, y1);
            p2.startNewSubPath(px, y2);
            pComb.startNewSubPath(px, yc);
            fillComb.startNewSubPath(px, plot.getBottom());
            fillComb.lineTo(px, yc);
        } else {
            p1.lineTo(px, y1);
            p2.lineTo(px, y2);
            pComb.lineTo(px, yc);
            fillComb.lineTo(px, yc);
        }
    }
    fillComb.lineTo(plot.getRight(), plot.getBottom());
    fillComb.closeSubPath();

    g.setColour(ZetaPalette::amber.withAlpha(0.13f));
    g.fillPath(fillComb);

    if (f1On) {
        g.setColour(ZetaPalette::amber.withAlpha(0.65f));
        g.strokePath(p1, juce::PathStrokeType(1.4f));
    }
    if (f2On) {
        g.setColour(ZetaPalette::cyan.withAlpha(0.65f));
        g.strokePath(p2, juce::PathStrokeType(1.4f));
    }

    g.setColour(ZetaPalette::inkBright);
    g.strokePath(pComb, juce::PathStrokeType(1.8f));

    // Frequency markers & header badge
    g.setColour(ZetaPalette::inkMuted);
    g.setFont(ZetaFonts::instance().mono(8.5f));
    g.drawText("100Hz", static_cast<int>(plot.getX() + plot.getWidth() * 0.21f), static_cast<int>(r.getBottom() - 12.0f), 36, 11, juce::Justification::centred);
    g.drawText("1kHz",  static_cast<int>(plot.getX() + plot.getWidth() * 0.54f), static_cast<int>(r.getBottom() - 12.0f), 34, 11, juce::Justification::centred);
    g.drawText("10kHz", static_cast<int>(plot.getX() + plot.getWidth() * 0.86f), static_cast<int>(r.getBottom() - 12.0f), 38, 11, juce::Justification::centred);

    const juce::String badge = juce::String("F1: ") + zeta::filterTypeName(f1_.type)
                             + (routing_ != 0 ? "  ->  " : "  ||  ")
                             + "F2: " + zeta::filterTypeName(f2_.type);
    g.setColour(ZetaPalette::amberBright);
    g.setFont(ZetaFonts::instance().mono(9.2f));
    g.drawText(badge, static_cast<int>(r.getX() + 8.0f), static_cast<int>(r.getY() + 2.0f),
               static_cast<int>(r.getWidth() - 16.0f), 13, juce::Justification::centredLeft, false);
}

// ============================================================================
// ZetaEnvelopeScope
// ============================================================================

ZetaEnvelopeScope::ZetaEnvelopeScope() {
    setTitle("6-Stage Sloped Envelope Curve");
    setTooltip("Live 6-stage envelope contour: Delay -> Attack -> Slope Time/Level -> Decay -> Sustain -> Release");
    zeta::ZetaEnvelope::buildPreviewCurve(eg_, curve_.data(), static_cast<int>(curve_.size()));
}

void ZetaEnvelopeScope::updateEnvelope(int egIndex, const zeta::EgParams& eg) {
    egIdx_ = egIndex;
    eg_ = eg;
    zeta::ZetaEnvelope::buildPreviewCurve(eg_, curve_.data(), static_cast<int>(curve_.size()));
    repaint();
}

void ZetaEnvelopeScope::paint(juce::Graphics& g) {
    const auto r = getLocalBounds().toFloat();
    drawOledWell(g, r);

    const auto plot = r.reduced(8.0f, 17.0f).withY(r.getY() + 18.0f);
    juce::Path p, fill;
    const int n = static_cast<int>(curve_.size());
    for (int i = 0; i < n; ++i) {
        const float px = plot.getX() + (static_cast<float>(i) / static_cast<float>(n - 1)) * plot.getWidth();
        const float py = plot.getBottom() - curve_[static_cast<size_t>(i)] * plot.getHeight();
        if (i == 0) {
            p.startNewSubPath(px, py);
            fill.startNewSubPath(px, plot.getBottom());
            fill.lineTo(px, py);
        } else {
            p.lineTo(px, py);
            fill.lineTo(px, py);
        }
    }
    fill.lineTo(plot.getRight(), plot.getBottom());
    fill.closeSubPath();

    g.setColour(ZetaPalette::amber.withAlpha(0.18f));
    g.fillPath(fill);
    g.setColour(ZetaPalette::amberBright);
    g.strokePath(p, juce::PathStrokeType(1.8f));

    // Glowing stage breakpoint nodes matching buildPreviewCurve widths
    {
        const float wDly = (eg_.delay > 0.002f) ? (0.025f + 0.16f * std::clamp(eg_.delay, 0.0f, 1.0f)) : 0.0f;
        const float wAtk = 0.012f + 0.23f * std::clamp(eg_.attack, 0.0f, 1.0f);
        const float wSlp = (eg_.slopeTime > 0.002f) ? (0.035f + 0.18f * std::clamp(eg_.slopeTime, 0.0f, 1.0f)) : 0.0f;
        const float wDec = 0.055f + 0.23f * std::clamp(eg_.decay, 0.0f, 1.0f);
        const float wSus = 0.18f;
        const float wRel = 0.045f + 0.23f * std::clamp(eg_.release, 0.0f, 1.0f);
        const float tot  = std::max(1e-4f, wDly + wAtk + wSlp + wDec + wSus + wRel);
        const float slpL = (wSlp > 0.0f) ? std::clamp(eg_.slopeLevel, 0.0f, 1.0f) : 1.0f;
        const float susL = std::clamp(eg_.sustain, 0.0f, 1.0f);

        auto drawNode = [&](float wx, float wy, juce::Colour nc) {
            const float nx = plot.getX() + (wx / tot) * plot.getWidth();
            const float ny = plot.getBottom() - wy * plot.getHeight();
            g.setColour(nc.withAlpha(0.32f));
            g.fillEllipse(nx - 4.5f, ny - 4.5f, 9.0f, 9.0f);
            g.setColour(nc);
            g.fillEllipse(nx - 2.3f, ny - 2.3f, 4.6f, 4.6f);
        };
        if (wDly > 0.0f) drawNode(wDly, 0.0f, ZetaPalette::cyanBright);
        drawNode(wDly + wAtk, 1.0f, ZetaPalette::amberBright);
        if (wSlp > 0.0f) drawNode(wDly + wAtk + wSlp, slpL, ZetaPalette::cyanBright);
        drawNode(wDly + wAtk + wSlp + wDec, susL, ZetaPalette::emerald);
        drawNode(wDly + wAtk + wSlp + wDec + wSus, susL, ZetaPalette::emerald);
        drawNode(tot, 0.0f, ZetaPalette::amber);
    }

    static constexpr const char* kNames[8] = {"EG 1", "EG 2", "EG 3", "EG 4", "EG 5", "EG 6", "AMP EG", "PITCH EG"};
    g.setColour(ZetaPalette::amber);
    g.setFont(ZetaFonts::instance().mono(9.2f));
    g.drawText(juce::String(kNames[std::clamp(egIdx_, 0, 7)]) + " • 6-STAGE SLOPED CONTOUR",
               static_cast<int>(r.getX() + 7.0f), static_cast<int>(r.getY() + 2.0f),
               static_cast<int>(r.getWidth() - 14.0f), 12, juce::Justification::centredLeft, false);
}

// ============================================================================
// ZetaLfoMorphScope
// ============================================================================

ZetaLfoMorphScope::ZetaLfoMorphScope(const zeta::ZetaWaveLibrary& lib) : lib_(lib) {
    setTitle("Dual-Wave Morphing LFO Scope");
    setTooltip("Live resultant cycle of LFO Wave 1 combined with Wave 2 via Morph");
    zeta::ZetaLfo::buildPreviewCycle(lib_, lfo_, cycle_.data(), static_cast<int>(cycle_.size()));
}

void ZetaLfoMorphScope::updateLfo(int lfoIndex, const zeta::LfoParams& lfo) {
    lfoIdx_ = lfoIndex;
    lfo_ = lfo;
    zeta::ZetaLfo::buildPreviewCycle(lib_, lfo_, cycle_.data(), static_cast<int>(cycle_.size()));
    repaint();
}

void ZetaLfoMorphScope::paint(juce::Graphics& g) {
    const auto r = getLocalBounds().toFloat();
    drawOledWell(g, r);

    const auto plot = r.reduced(7.0f, 15.0f).withY(r.getY() + 14.0f);
    const float midY = plot.getCentreY();
    const float ampH = plot.getHeight() * 0.44f;

    juce::Path p;
    const int n = static_cast<int>(cycle_.size());
    for (int i = 0; i < n; ++i) {
        const float px = plot.getX() + (static_cast<float>(i) / static_cast<float>(n - 1)) * plot.getWidth();
        const float py = midY - cycle_[static_cast<size_t>(i)] * ampH;
        if (i == 0) p.startNewSubPath(px, py); else p.lineTo(px, py);
    }

    g.setColour(ZetaPalette::cyan.withAlpha(0.32f));
    g.strokePath(p, juce::PathStrokeType(3.4f));
    g.setColour(ZetaPalette::cyanBright);
    g.strokePath(p, juce::PathStrokeType(1.6f));

    const juce::String title = (lfoIdx_ < 6 ? ("LFO " + juce::String(lfoIdx_ + 1)) : ("GLB " + juce::String(lfoIdx_ - 5)))
                             + " • MORPH " + juce::String(static_cast<int>(std::lround(lfo_.morph * 100.0f))) + "%";
    g.setColour(ZetaPalette::cyanBright);
    g.setFont(ZetaFonts::instance().mono(9.0f));
    g.drawText(title, static_cast<int>(r.getX() + 7.0f), static_cast<int>(r.getY() + 2.0f),
               static_cast<int>(r.getWidth() - 14.0f), 12, juce::Justification::centredLeft, false);
}

// ============================================================================
// ZetaEqSimScope
// ============================================================================

ZetaEqSimScope::ZetaEqSimScope() {
    setTitle("7-Band Graphic EQ & Cabinet Simulator Response");
    setTooltip("Composite frequency response of the 7-Band Master Graphic EQ and 30-Curve Cabinet Simulator");
}

void ZetaEqSimScope::updateFx(const zeta::FxParams& fx) {
    fx_ = fx;
    repaint();
}

void ZetaEqSimScope::paint(juce::Graphics& g) {
    const auto r = getLocalBounds().toFloat();
    drawOledWell(g, r);

    const auto plot = r.reduced(8.0f, 18.0f).withY(r.getY() + 18.0f);
    const float midY = plot.getCentreY();
    g.setColour(ZetaPalette::cardBorder);
    g.drawHorizontalLine(static_cast<int>(midY), plot.getX(), plot.getRight());

    juce::Path p, fill;
    constexpr int kPts = 140;
    for (int i = 0; i < kPts; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(kPts - 1);
        const float freq = 25.0f * std::pow(800.0f, t);
        const float db = zeta::ZetaFxRack::computeEqSimResponseDb(fx_, 48000.0f, freq);
        const float px = plot.getX() + t * plot.getWidth();
        const float py = midY - (std::clamp(db, -18.0f, 18.0f) / 18.0f) * (plot.getHeight() * 0.44f);
        if (i == 0) {
            p.startNewSubPath(px, py);
            fill.startNewSubPath(px, midY);
            fill.lineTo(px, py);
        } else {
            p.lineTo(px, py);
            fill.lineTo(px, py);
        }
    }
    fill.lineTo(plot.getRight(), midY);
    fill.closeSubPath();

    g.setColour(ZetaPalette::amber.withAlpha(0.18f));
    g.fillPath(fill);
    g.setColour(ZetaPalette::amberBright);
    g.strokePath(p, juce::PathStrokeType(1.8f));

    g.setColour(ZetaPalette::amber);
    g.setFont(ZetaFonts::instance().mono(9.2f));
    const juce::String hdr = juce::String("EQ: ") + zeta::eqModeName(fx_.eqMode)
                           + "  |  CAB: " + zeta::cabSimName(fx_.cabSim);
    g.drawText(hdr, static_cast<int>(r.getX() + 7.0f), static_cast<int>(r.getY() + 3.0f),
               static_cast<int>(r.getWidth() - 14.0f), 13, juce::Justification::centredLeft, true);
}

// ============================================================================
// ZetaXyMorphPad
// ============================================================================

ZetaXyMorphPad::ZetaXyMorphPad(juce::AudioProcessorValueTreeState& apvts, ParamMenuFn onMenu)
    : apvts_(apvts), onMenu_(std::move(onMenu)) {
    setTitle("2D X-Y Vector Morph Pad");
    setTooltip("Drag to morph X and Y modulation axes simultaneously; double-click to center; right-click for CC Learn");
    syncFromApvts();
}

juce::Rectangle<float> ZetaXyMorphPad::padArea() const noexcept {
    return getLocalBounds().toFloat().reduced(4.0f).withTrimmedBottom(16.0f);
}

void ZetaXyMorphPad::syncFromApvts() {
    float nx = xVal_;
    float ny = yVal_;
    const auto* cc = processorMidiCc(apvts_);
    if (auto* px = apvts_.getParameter("xy_x")) {
        nx = px->getValue();
        if (cc != nullptr)
            nx = std::clamp(px->convertTo0to1(cc->valueFor("xy_x")), 0.0f, 1.0f);
    }
    if (auto* py = apvts_.getParameter("xy_y")) {
        ny = py->getValue();
        if (cc != nullptr)
            ny = std::clamp(py->convertTo0to1(cc->valueFor("xy_y")), 0.0f, 1.0f);
    }
    if (std::abs(nx - xVal_) > 0.002f || std::abs(ny - yVal_) > 0.002f) {
        xVal_ = nx;
        yVal_ = ny;
        repaint();
    }
}

void ZetaXyMorphPad::setXYFromPosition(juce::Point<float> pos) {
    const auto area = padArea().reduced(6.0f);
    if (area.getWidth() <= 4.0f || area.getHeight() <= 4.0f)
        return;
    const float nx = std::clamp((pos.x - area.getX()) / area.getWidth(), 0.0f, 1.0f);
    const float ny = std::clamp(1.0f - (pos.y - area.getY()) / area.getHeight(), 0.0f, 1.0f);
    xVal_ = nx;
    yVal_ = ny;
    if (auto* px = apvts_.getParameter("xy_x")) px->setValueNotifyingHost(nx);
    if (auto* py = apvts_.getParameter("xy_y")) py->setValueNotifyingHost(ny);
    repaint();
}

void ZetaXyMorphPad::mouseDown(const juce::MouseEvent& e) {
    if (e.mods.isPopupMenu() || e.mods.isAltDown()) {
        if (auto* cc = processorMidiCc(apvts_)) {
            cc->showMenu({"xy_x", "xy_y"}, *this);
            return;
        }
        if (onMenu_)
            onMenu_("xy_x", *this);
        return;
    }
    dragging_ = true;
    if (auto* px = apvts_.getParameter("xy_x")) px->beginChangeGesture();
    if (auto* py = apvts_.getParameter("xy_y")) py->beginChangeGesture();
    setXYFromPosition(e.position);
}

void ZetaXyMorphPad::mouseDrag(const juce::MouseEvent& e) {
    if (dragging_)
        setXYFromPosition(e.position);
}

void ZetaXyMorphPad::mouseUp(const juce::MouseEvent&) {
    if (!dragging_)
        return;
    dragging_ = false;
    if (auto* px = apvts_.getParameter("xy_x")) px->endChangeGesture();
    if (auto* py = apvts_.getParameter("xy_y")) py->endChangeGesture();
}

void ZetaXyMorphPad::mouseDoubleClick(const juce::MouseEvent& e) {
    if (e.mods.isPopupMenu() || e.mods.isAltDown())
        return;
    if (auto* px = apvts_.getParameter("xy_x")) {
        px->beginChangeGesture();
        px->setValueNotifyingHost(0.5f);
        px->endChangeGesture();
    }
    if (auto* py = apvts_.getParameter("xy_y")) {
        py->beginChangeGesture();
        py->setValueNotifyingHost(0.5f);
        py->endChangeGesture();
    }
    syncFromApvts();
}

void ZetaXyMorphPad::paint(juce::Graphics& g) {
    const auto area = padArea();
    drawOledWell(g, area);

    // Concentric radar rings & crosshair
    const float cx = area.getCentreX();
    const float cy = area.getCentreY();
    const float maxR = std::min(area.getWidth(), area.getHeight()) * 0.42f;
    g.setColour(ZetaPalette::oledGrid.brighter(0.15f));
    g.drawEllipse(cx - maxR, cy - maxR, maxR * 2.0f, maxR * 2.0f, 1.0f);
    g.drawEllipse(cx - maxR * 0.5f, cy - maxR * 0.5f, maxR, maxR, 1.0f);

    const auto inner = area.reduced(6.0f);
    const float px = inner.getX() + xVal_ * inner.getWidth();
    const float py = inner.getBottom() - yVal_ * inner.getHeight();

    g.setColour(ZetaPalette::cyan.withAlpha(0.30f));
    g.drawVerticalLine(static_cast<int>(px), area.getY() + 2.0f, area.getBottom() - 2.0f);
    g.setColour(ZetaPalette::amber.withAlpha(0.30f));
    g.drawHorizontalLine(static_cast<int>(py), area.getX() + 2.0f, area.getRight() - 2.0f);

    // Glowing cursor orb
    g.setColour(ZetaPalette::amber.withAlpha(0.28f));
    g.fillEllipse(px - 12.0f, py - 12.0f, 24.0f, 24.0f);
    g.setColour(ZetaPalette::amberBright);
    g.fillEllipse(px - 5.5f, py - 5.5f, 11.0f, 11.0f);
    g.setColour(ZetaPalette::inkBright);
    g.fillEllipse(px - 2.2f, py - 2.2f, 4.4f, 4.4f);

    // Bottom X / Y telemetry readout
    g.setColour(ZetaPalette::inkNormal);
    g.setFont(ZetaFonts::instance().mono(9.4f));
    const juce::String coords = "X:" + juce::String(static_cast<int>(std::lround(xVal_ * 100.0f))) + "%   "
                              + "Y:" + juce::String(static_cast<int>(std::lround(yVal_ * 100.0f))) + "%";
    g.drawText(coords, 0, getHeight() - 15, getWidth(), 14, juce::Justification::centred, false);
}

// ============================================================================
// ZetaPerformanceDeck (Pitch Wheel, Mod Wheel & 61-Key Interactive Keyboard)
// ============================================================================

ZetaPerformanceDeck::ZetaPerformanceDeck(zeta_plugin::OpenZetaProcessor& proc) : proc_(proc) {
    setTitle("Performance Wheels & 61-Key MIDI Keyboard");
    setTooltip("Click or drag Pitch Bend Wheel, Mod Wheel, or 61-Key Keyboard (C2..C7) to audition sounds");
}

bool ZetaPerformanceDeck::isBlackKey(int midiNote) noexcept {
    const int pc = midiNote % 12;
    return pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10;
}

bool ZetaPerformanceDeck::isNoteHeld(int midiNote) const noexcept {
    if (midiNote == mouseHeldNote_)
        return true;
    if (midiNote < 0 || midiNote > 127)
        return false;
    if (midiNote < 64)
        return (heldLo_ & (1ull << static_cast<uint64_t>(midiNote))) != 0u;
    return (heldHi_ & (1ull << static_cast<uint64_t>(midiNote - 64))) != 0u;
}

juce::Rectangle<float> ZetaPerformanceDeck::pitchWheelRect() const noexcept {
    return {12.0f, 8.0f, 34.0f, static_cast<float>(getHeight()) - 22.0f};
}

juce::Rectangle<float> ZetaPerformanceDeck::modWheelRect() const noexcept {
    return {56.0f, 8.0f, 34.0f, static_cast<float>(getHeight()) - 22.0f};
}

juce::Rectangle<float> ZetaPerformanceDeck::keybedRect() const noexcept {
    return {106.0f, 6.0f, static_cast<float>(getWidth()) - 116.0f, static_cast<float>(getHeight()) - 12.0f};
}

void ZetaPerformanceDeck::updateFromSnapshot(uint64_t heldLo, uint64_t heldHi, int pitchBend14, int modWheel7) {
    if (dragTarget_ == DragTarget::PitchWheel) pitchBend14 = bend14_;
    if (dragTarget_ == DragTarget::ModWheel)   modWheel7 = mod7_;
    if (heldLo == heldLo_ && heldHi == heldHi_ && pitchBend14 == bend14_ && modWheel7 == mod7_)
        return;
    heldLo_ = heldLo;
    heldHi_ = heldHi;
    bend14_ = pitchBend14;
    mod7_ = modWheel7;
    repaint();
}

int ZetaPerformanceDeck::noteAtPoint(juce::Point<float> pt) const noexcept {
    const auto kb = keybedRect();
    if (!kb.contains(pt))
        return -1;

    // Count total white keys in 61-key range C2..C7 = 36 white keys
    constexpr int kWhiteCount = 36;
    const float whiteW = kb.getWidth() / static_cast<float>(kWhiteCount);
    const float blackW = whiteW * 0.62f;
    const float blackH = kb.getHeight() * 0.60f;

    // Check black keys first (sit on top)
    if (pt.y <= kb.getY() + blackH) {
        int whiteIdx = 0;
        for (int i = 0; i < kNumKeys; ++i) {
            const int note = kFirstNote + i;
            if (!isBlackKey(note)) {
                ++whiteIdx;
                continue;
            }
            const float cx = kb.getX() + static_cast<float>(whiteIdx) * whiteW;
            const juce::Rectangle<float> br(cx - blackW * 0.5f, kb.getY(), blackW, blackH);
            if (br.contains(pt))
                return note;
        }
    }

    // Otherwise resolve white key
    const int targetWhite = std::clamp(static_cast<int>((pt.x - kb.getX()) / whiteW), 0, kWhiteCount - 1);
    int wIdx = 0;
    for (int i = 0; i < kNumKeys; ++i) {
        const int note = kFirstNote + i;
        if (isBlackKey(note))
            continue;
        if (wIdx == targetWhite)
            return note;
        ++wIdx;
    }
    return -1;
}

void ZetaPerformanceDeck::mouseDown(const juce::MouseEvent& e) {
    if (e.mods.isPopupMenu() || e.mods.isAltDown() || !e.mods.isLeftButtonDown())
        return;

    if (pitchWheelRect().contains(e.position)) {
        dragTarget_ = DragTarget::PitchWheel;
        mouseDrag(e);
        return;
    }
    if (modWheelRect().contains(e.position)) {
        dragTarget_ = DragTarget::ModWheel;
        mouseDrag(e);
        return;
    }
    const int n = noteAtPoint(e.position);
    if (n >= 0) {
        dragTarget_ = DragTarget::Keys;
        mouseHeldNote_ = n;
        const auto kb = keybedRect();
        const int vel = std::clamp(static_cast<int>(45.0f + 82.0f * ((e.position.y - kb.getY()) / kb.getHeight())), 32, 127);
        proc_.sendUiNoteOn(n, vel);
        repaint();
    }
}

void ZetaPerformanceDeck::mouseDrag(const juce::MouseEvent& e) {
    if (dragTarget_ == DragTarget::None || (e.mods.isRightButtonDown() && !e.mods.isLeftButtonDown()))
        return;
    if (dragTarget_ == DragTarget::PitchWheel) {
        const auto r = pitchWheelRect().reduced(0.0f, 5.0f);
        const float norm = std::clamp(1.0f - (e.position.y - r.getY()) / std::max(1.0f, r.getHeight()), 0.0f, 1.0f);
        bend14_ = static_cast<int>(std::lround(norm * 16383.0f));
        proc_.sendUiPitchBend(bend14_);
        repaint();
    } else if (dragTarget_ == DragTarget::ModWheel) {
        const auto r = modWheelRect().reduced(0.0f, 5.0f);
        const float norm = std::clamp(1.0f - (e.position.y - r.getY()) / std::max(1.0f, r.getHeight()), 0.0f, 1.0f);
        mod7_ = static_cast<int>(std::lround(norm * 127.0f));
        proc_.sendUiModWheel(mod7_);
        repaint();
    } else if (dragTarget_ == DragTarget::Keys) {
        const int n = noteAtPoint(e.position);
        if (n != mouseHeldNote_) {
            if (mouseHeldNote_ >= 0)
                proc_.sendUiNoteOff(mouseHeldNote_);
            mouseHeldNote_ = n;
            if (mouseHeldNote_ >= 0)
                proc_.sendUiNoteOn(mouseHeldNote_, 104);
            repaint();
        }
    }
}

void ZetaPerformanceDeck::releaseActiveInputs() {
    bool changed = false;
    if (dragTarget_ == DragTarget::PitchWheel || bend14_ != 8192) {
        if (dragTarget_ == DragTarget::PitchWheel) {
            bend14_ = 8192;
            proc_.sendUiPitchBend(8192);
            changed = true;
        }
    }
    if (mouseHeldNote_ >= 0) {
        proc_.sendUiNoteOff(mouseHeldNote_);
        mouseHeldNote_ = -1;
        changed = true;
    }
    dragTarget_ = DragTarget::None;
    if (changed)
        repaint();
}

void ZetaPerformanceDeck::mouseUp(const juce::MouseEvent& e) {
    if (dragTarget_ == DragTarget::None || (e.mods.isRightButtonDown() && !e.mods.isLeftButtonDown()))
        return;
    releaseActiveInputs();
}

void ZetaPerformanceDeck::mouseDoubleClick(const juce::MouseEvent& e) {
    if (e.mods.isPopupMenu() || e.mods.isAltDown())
        return;
    if (pitchWheelRect().contains(e.position)) {
        bend14_ = 8192;
        proc_.sendUiPitchBend(8192);
        repaint();
        return;
    }
    if (modWheelRect().contains(e.position)) {
        mod7_ = 0;
        proc_.sendUiModWheel(0);
        repaint();
    }
}

void ZetaPerformanceDeck::paint(juce::Graphics& g) {
    drawModuleCard(g, getLocalBounds().toFloat());

    auto drawWheel = [&](juce::Rectangle<float> r, float norm01, const char* lbl, juce::Colour col) {
        g.setColour(ZetaPalette::trackDark);
        g.fillRoundedRectangle(r, 4.0f);
        g.setColour(ZetaPalette::cardBorder);
        g.drawRoundedRectangle(r, 4.0f, 1.0f);

        const float yPos = r.getBottom() - 7.0f - std::clamp(norm01, 0.0f, 1.0f) * (r.getHeight() - 14.0f);
        g.setColour(ZetaPalette::knobBodyTop.brighter(0.15f));
        g.fillRoundedRectangle(r.getX() + 3.0f, yPos - 4.0f, r.getWidth() - 6.0f, 8.0f, 2.0f);
        g.setColour(col);
        g.fillRect(r.getX() + 5.0f, yPos - 1.0f, r.getWidth() - 10.0f, 2.0f);

        g.setColour(ZetaPalette::inkMuted);
        g.setFont(ZetaFonts::instance().labelBold(9.0f));
        g.drawText(lbl, static_cast<int>(r.getX() - 4.0f), getHeight() - 14, static_cast<int>(r.getWidth() + 8.0f), 12,
                   juce::Justification::centred, false);
    };

    drawWheel(pitchWheelRect(), static_cast<float>(bend14_) / 16383.0f, "PITCH", ZetaPalette::amber);
    drawWheel(modWheelRect(), static_cast<float>(mod7_) / 127.0f, "MOD", ZetaPalette::cyan);

    // 61-key MIDI keyboard
    const auto kb = keybedRect();
    constexpr int kWhiteCount = 36;
    const float whiteW = kb.getWidth() / static_cast<float>(kWhiteCount);
    const float blackW = whiteW * 0.62f;
    const float blackH = kb.getHeight() * 0.60f;

    int wIdx = 0;
    for (int i = 0; i < kNumKeys; ++i) {
        const int note = kFirstNote + i;
        if (isBlackKey(note))
            continue;
        const float kx = kb.getX() + static_cast<float>(wIdx) * whiteW;
        const juce::Rectangle<float> kr(kx + 0.5f, kb.getY(), whiteW - 1.0f, kb.getHeight());
        const bool held = isNoteHeld(note);

        juce::Colour topCol = held ? ZetaPalette::amberBright : juce::Colour(0xffe4e8f0);
        juce::Colour botCol = held ? ZetaPalette::amber : juce::Colour(0xffc3cad6);
        g.setGradientFill(juce::ColourGradient(topCol, kr.getX(), kr.getY(), botCol, kr.getX(), kr.getBottom(), false));
        g.fillRoundedRectangle(kr, 2.0f);

        if (note % 12 == 0) {
            g.setColour(held ? ZetaPalette::chassisBg : ZetaPalette::inkMuted.darker(0.3f));
            g.setFont(ZetaFonts::instance().mono(8.2f));
            g.drawText("C" + juce::String(note / 12 - 1),
                       static_cast<int>(kr.getX()), static_cast<int>(kr.getBottom() - 13.0f),
                       static_cast<int>(kr.getWidth()), 11, juce::Justification::centred, false);
        }
        ++wIdx;
    }

    wIdx = 0;
    for (int i = 0; i < kNumKeys; ++i) {
        const int note = kFirstNote + i;
        if (!isBlackKey(note)) {
            ++wIdx;
            continue;
        }
        const float cx = kb.getX() + static_cast<float>(wIdx) * whiteW;
        const juce::Rectangle<float> br(cx - blackW * 0.5f, kb.getY(), blackW, blackH);
        const bool held = isNoteHeld(note);

        juce::Colour topCol = held ? ZetaPalette::amberBright : juce::Colour(0xff262d3b);
        juce::Colour botCol = held ? ZetaPalette::amber : juce::Colour(0xff0d1017);
        g.setGradientFill(juce::ColourGradient(topCol, br.getX(), br.getY(), botCol, br.getX(), br.getBottom(), false));
        g.fillRoundedRectangle(br, 2.0f);
        g.setColour(juce::Colour(0xff05070a));
        g.drawRoundedRectangle(br, 2.0f, 0.8f);
    }
}

} // namespace zeta_ui
