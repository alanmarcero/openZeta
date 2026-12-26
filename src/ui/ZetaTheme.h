// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "ZetaBinaryData.h"
#include <juce_graphics/juce_graphics.h>

namespace zeta_ui {

struct ZetaPalette {
    static inline const juce::Colour chassisBg      {0xff0b0e13};
    static inline const juce::Colour headerTop      {0xff161b24};
    static inline const juce::Colour headerBot      {0xff0e1219};
    static inline const juce::Colour cardTop        {0xff151a23};
    static inline const juce::Colour cardBot        {0xff0f131b};
    static inline const juce::Colour subCardBg      {0xff0c1017};
    static inline const juce::Colour cardBorder     {0xff252e3d};
    static inline const juce::Colour cardHighlight  {0x14ffffff};

    static inline const juce::Colour oledBg         {0xff06080c};
    static inline const juce::Colour oledGrid       {0xff161e2b};
    static inline const juce::Colour oledRim        {0xff222b3a};

    // Champagne-Amber primary spectral accent & Ice-Cyan secondary accent
    static inline const juce::Colour amber          {0xfff5a623};
    static inline const juce::Colour amberBright    {0xffffcb6b};
    static inline const juce::Colour amberDim       {0xff6b4710};
    static inline const juce::Colour cyan           {0xff36d6f5};
    static inline const juce::Colour cyanBright     {0xff8cf0ff};
    static inline const juce::Colour cyanDim        {0xff145363};
    static inline const juce::Colour emerald        {0xff3ee09c};
    static inline const juce::Colour coral          {0xfff0544f};

    static inline const juce::Colour inkBright      {0xfff0f4fa};
    static inline const juce::Colour inkNormal      {0xffc6cfdd};
    static inline const juce::Colour inkMuted       {0xff7b8698};
    static inline const juce::Colour knobBodyTop    {0xff2b3342};
    static inline const juce::Colour knobBodyBot    {0xff141821};
    static inline const juce::Colour trackDark      {0xff07090e};
};

class ZetaFonts final {
public:
    static const ZetaFonts& instance() {
        static const ZetaFonts kInst;
        return kInst;
    }

    juce::Font displayBold(float heightPx) const {
        return juce::Font(juce::FontOptions(archivoCondBold_).withHeight(heightPx));
    }
    juce::Font sectionHeader(float heightPx) const {
        return juce::Font(juce::FontOptions(archivoSemiCondBold_).withHeight(heightPx));
    }
    juce::Font labelBold(float heightPx) const {
        return juce::Font(juce::FontOptions(jostSemiBold_).withHeight(heightPx));
    }
    juce::Font labelRegular(float heightPx) const {
        return juce::Font(juce::FontOptions(jostMedium_).withHeight(heightPx));
    }
    juce::Font mono(float heightPx) const {
        return juce::Font(juce::FontOptions(jetBrainsMono_).withHeight(heightPx));
    }

private:
    ZetaFonts()
        : archivoCondBold_(juce::Typeface::createSystemTypefaceFor(
              ZetaBinaryData::ArchivoCondensedBold_ttf, ZetaBinaryData::ArchivoCondensedBold_ttfSize)),
          archivoSemiCondBold_(juce::Typeface::createSystemTypefaceFor(
              ZetaBinaryData::ArchivoSemiCondensedBold_ttf, ZetaBinaryData::ArchivoSemiCondensedBold_ttfSize)),
          jostSemiBold_(juce::Typeface::createSystemTypefaceFor(
              ZetaBinaryData::JostSemiBold_ttf, ZetaBinaryData::JostSemiBold_ttfSize)),
          jostMedium_(juce::Typeface::createSystemTypefaceFor(
              ZetaBinaryData::JostMedium_ttf, ZetaBinaryData::JostMedium_ttfSize)),
          jetBrainsMono_(juce::Typeface::createSystemTypefaceFor(
              ZetaBinaryData::JetBrainsMonoMedium_ttf, ZetaBinaryData::JetBrainsMonoMedium_ttfSize)) {}

    juce::Typeface::Ptr archivoCondBold_;
    juce::Typeface::Ptr archivoSemiCondBold_;
    juce::Typeface::Ptr jostSemiBold_;
    juce::Typeface::Ptr jostMedium_;
    juce::Typeface::Ptr jetBrainsMono_;
};

inline void drawModuleCard(juce::Graphics& g,
                           juce::Rectangle<float> bounds,
                           const juce::String& title = {},
                           juce::Colour accent = ZetaPalette::amber) {
    juce::ColourGradient grad(ZetaPalette::cardTop, bounds.getX(), bounds.getY(),
                              ZetaPalette::cardBot, bounds.getX(), bounds.getBottom(), false);
    g.setGradientFill(grad);
    g.fillRoundedRectangle(bounds, 5.0f);

    g.setColour(ZetaPalette::cardBorder);
    g.drawRoundedRectangle(bounds.reduced(0.5f), 5.0f, 1.0f);

    g.setColour(ZetaPalette::cardHighlight);
    g.drawHorizontalLine(static_cast<int>(bounds.getY() + 1.0f), bounds.getX() + 5.0f, bounds.getRight() - 5.0f);

    if (title.isNotEmpty()) {
        // Accent pill bar
        g.setColour(accent);
        g.fillRoundedRectangle(bounds.getX() + 10.0f, bounds.getY() + 9.0f, 3.0f, 13.0f, 1.5f);

        g.setColour(ZetaPalette::inkBright);
        g.setFont(ZetaFonts::instance().sectionHeader(13.5f));
        g.drawText(title,
                   static_cast<int>(bounds.getX() + 18.0f),
                   static_cast<int>(bounds.getY() + 6.0f),
                   260, 19,
                   juce::Justification::centredLeft, false);
    }
}

inline void drawOledWell(juce::Graphics& g, juce::Rectangle<float> r) {
    g.setColour(ZetaPalette::oledBg);
    g.fillRoundedRectangle(r, 4.0f);

    // Subtle scanline/grid texture
    g.setColour(ZetaPalette::oledGrid);
    const int x0 = static_cast<int>(r.getX()) + 1;
    const int x1 = static_cast<int>(r.getRight()) - 1;
    for (int i = 1; i <= 3; ++i) {
        const int gy = static_cast<int>(r.getY() + (r.getHeight() * static_cast<float>(i)) * 0.25f);
        g.drawHorizontalLine(gy, static_cast<float>(x0), static_cast<float>(x1));
    }
    for (int i = 1; i <= 5; ++i) {
        const int gx = static_cast<int>(r.getX() + (r.getWidth() * static_cast<float>(i)) / 6.0f);
        g.drawVerticalLine(gx, r.getY() + 1.0f, r.getBottom() - 1.0f);
    }

    g.setColour(ZetaPalette::oledRim);
    g.drawRoundedRectangle(r.reduced(0.5f), 4.0f, 1.0f);
}

} // namespace zeta_ui
