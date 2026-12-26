// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "K3BinaryData.h"
#include <juce_graphics/juce_graphics.h>

namespace k3_ui {

// Bundled static typefaces for consistent cross-platform hardware silkscreen & LED typography.
class K3Fonts final {
public:
    static const K3Fonts& instance() {
        static const K3Fonts inst;
        return inst;
    }

    juce::Font condensedBold(float heightPx) const { return makeFont(condensed_, heightPx); }
    juce::Font semiCondBold(float heightPx) const { return makeFont(semiCond_, heightPx); }
    juce::Font boldItalic(float heightPx) const { return makeFont(boldItalic_, heightPx); }
    juce::Font geometricBold(float heightPx) const { return makeFont(jostBold_, heightPx); }
    juce::Font geometricSemiBold(float heightPx) const { return makeFont(jostSemiBold_, heightPx); }
    juce::Font mono(float heightPx) const { return makeFont(mono_, heightPx); }

private:
    K3Fonts()
        : condensed_(juce::Typeface::createSystemTypefaceFor(
              K3BinaryData::ArchivoCondensedBold_ttf, K3BinaryData::ArchivoCondensedBold_ttfSize)),
          semiCond_(juce::Typeface::createSystemTypefaceFor(
              K3BinaryData::ArchivoSemiCondensedBold_ttf, K3BinaryData::ArchivoSemiCondensedBold_ttfSize)),
          boldItalic_(juce::Typeface::createSystemTypefaceFor(
              K3BinaryData::ArchivoBoldItalic_ttf, K3BinaryData::ArchivoBoldItalic_ttfSize)),
          jostBold_(juce::Typeface::createSystemTypefaceFor(
              K3BinaryData::JostBold_ttf, K3BinaryData::JostBold_ttfSize)),
          jostSemiBold_(juce::Typeface::createSystemTypefaceFor(
              K3BinaryData::JostSemiBold_ttf, K3BinaryData::JostSemiBold_ttfSize)),
          mono_(juce::Typeface::createSystemTypefaceFor(
              K3BinaryData::JetBrainsMonoMedium_ttf, K3BinaryData::JetBrainsMonoMedium_ttfSize)) {}

    static juce::Font makeFont(const juce::Typeface::Ptr& tf, float h) {
        if (tf != nullptr)
            return juce::Font(juce::FontOptions(tf).withHeight(h));
        return juce::Font(juce::FontOptions(h));
    }

    juce::Typeface::Ptr condensed_;
    juce::Typeface::Ptr semiCond_;
    juce::Typeface::Ptr boldItalic_;
    juce::Typeface::Ptr jostBold_;
    juce::Typeface::Ptr jostSemiBold_;
    juce::Typeface::Ptr mono_;
};

// Shared SUITE-039 menu-click guarded button base (right-click & Alt-click never trigger onClick).
class GuardedButton : public juce::TextButton {
public:
    using juce::TextButton::TextButton;

    std::function<void(const juce::MouseEvent&)> onContextMenu;

    void mouseDown(const juce::MouseEvent& e) override {
        menuGesture_ = e.mods.isPopupMenu() || e.mods.isAltDown();
        if (menuGesture_) {
            if (onContextMenu)
                onContextMenu(e);
            return;
        }
        juce::TextButton::mouseDown(e);
    }

    void mouseDrag(const juce::MouseEvent& e) override {
        if (!menuGesture_)
            juce::TextButton::mouseDrag(e);
    }

    void mouseUp(const juce::MouseEvent& e) override {
        if (!menuGesture_)
            juce::TextButton::mouseUp(e);
    }

    void mouseDoubleClick(const juce::MouseEvent& e) override {
        if (!e.mods.isPopupMenu() && !e.mods.isAltDown())
            juce::TextButton::mouseDoubleClick(e);
    }

private:
    bool menuGesture_ = false;
};

} // namespace k3_ui
