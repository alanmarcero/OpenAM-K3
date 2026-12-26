// SPDX-License-Identifier: MPL-2.0
#include "ui/K3LedDisplay.h"
#include "plugin/K3Params.h"
#include "ui/K3Fonts.h"

#include <algorithm>
#include <cstring>

namespace k3_ui {

K3LedDisplay::K3LedDisplay() {
    setTitle("K3 Twin 7-Segment LED Display");
    setTooltip("Twin 7-Segment LED Display: Left shows active Tone (click to open Patch Browser); Right shows active K3 Parameter & Value (scroll wheel to adjust).");
    setWantsKeyboardFocus(false);
}

void K3LedDisplay::updateFromSnapshot(const k3_plugin::UiSnapshot& snap) {
    juce::String nextParamText = "10 VCF CUTOFF";
    if (const auto* spec = k3_params::findSpecByK3Num(snap.activeParamNum)) {
        const juce::String numPrefix = (snap.activeParamNum <= 39)
            ? (juce::String(snap.activeParamNum).paddedLeft('0', 2) + " ")
            : juce::String("SW ");
        nextParamText = numPrefix + juce::String(spec->name).toUpperCase()
                      + " : " + k3_params::formatSpecValue(*spec, snap.activeParamValue);
    }

    const juce::String nextPatch = juce::String::fromUTF8(snap.patchName);
    const juce::String nextBank = juce::String::fromUTF8(snap.bankName);

    const bool changed = (leftChars_ != snap.leftLedChars)
                      || (rightChars_ != snap.rightLedChars)
                      || (patchName_ != nextPatch)
                      || (bankName_ != nextBank)
                      || (paramReadout_ != nextParamText)
                      || (romLoaded_ != snap.romLoaded)
                      || (midiActive_ != snap.midiActivity);
    if (!changed)
        return;

    leftChars_ = snap.leftLedChars;
    rightChars_ = snap.rightLedChars;
    patchName_ = nextPatch;
    bankName_ = nextBank;
    paramReadout_ = nextParamText;
    romLoaded_ = snap.romLoaded;
    midiActive_ = snap.midiActivity;
    repaint();
}

// Segment bit order: bit0=A(top), bit1=B(topR), bit2=C(botR), bit3=D(bot), bit4=E(botL), bit5=F(topL), bit6=G(mid)
uint8_t K3LedDisplay::charTo7SegMask(char c) noexcept {
    switch (c) {
        case '0': case 'O': return 0x3Fu;
        case '1':           return 0x06u;
        case '2':           return 0x5Bu;
        case '3':           return 0x4Fu;
        case '4':           return 0x66u;
        case '5': case 'S': return 0x6Du;
        case '6':           return 0x7Du;
        case '7':           return 0x07u;
        case '8':           return 0x7Fu;
        case '9':           return 0x6Fu;
        case '-':           return 0x40u;
        case 'A':           return 0x77u;
        case 'b': case 'B': return 0x7Cu;
        case 'C':           return 0x39u;
        case 'd': case 'D': return 0x5Eu;
        case 'E':           return 0x79u;
        case 'F':           return 0x71u;
        case 'I':           return 0x30u;
        case 'n': case 'N': return 0x54u;
        case 'o':           return 0x5Cu;
        case 'P':           return 0x73u;
        case 'r': case 'R': return 0x50u;
        case 'U':           return 0x3Eu;
        default:            return 0x00u;
    }
}

void K3LedDisplay::draw7SegDigit(juce::Graphics& g,
                                 juce::Rectangle<float> box,
                                 uint8_t segMask,
                                 juce::Colour litCol,
                                 juce::Colour dimCol)
{
    const float slant = 1.6f;
    const float t = std::max(2.1f, box.getWidth() * 0.135f);
    const float x0 = box.getX() + 1.5f;
    const float x1 = box.getRight() - 1.5f;
    const float y0 = box.getY() + 1.5f;
    const float ym = box.getCentreY();
    const float y1 = box.getBottom() - 1.5f;

    auto drawHoriz = [&](float y, float skew, bool on) {
        juce::Path p;
        const float ht = t * 0.5f;
        p.startNewSubPath(x0 + t * 0.45f + skew, y);
        p.lineTo(x0 + t + skew, y - ht);
        p.lineTo(x1 - t + skew, y - ht);
        p.lineTo(x1 - t * 0.45f + skew, y);
        p.lineTo(x1 - t + skew, y + ht);
        p.lineTo(x0 + t + skew, y + ht);
        p.closeSubPath();

        if (on) {
            g.setColour(litCol.withAlpha(0.24f));
            g.strokePath(p, juce::PathStrokeType(2.8f));
            g.setColour(litCol);
            g.fillPath(p);
            g.setColour(juce::Colours::white.withAlpha(0.32f));
            g.fillPath(p, juce::AffineTransform::scale(0.88f, 0.55f, box.getCentreX() + skew, y));
        } else {
            g.setColour(dimCol);
            g.fillPath(p);
        }
    };

    auto drawVert = [&](float xBase, float ya, float yb, float skewTop, float skewBot, bool on) {
        juce::Path p;
        const float ht = t * 0.5f;
        const float xt = xBase + skewTop;
        const float xb = xBase + skewBot;
        p.startNewSubPath(xt, ya + t * 0.40f);
        p.lineTo(xt + ht, ya + t * 0.95f);
        p.lineTo(xb + ht, yb - t * 0.95f);
        p.lineTo(xb, yb - t * 0.40f);
        p.lineTo(xb - ht, yb - t * 0.95f);
        p.lineTo(xt - ht, ya + t * 0.95f);
        p.closeSubPath();

        if (on) {
            g.setColour(litCol.withAlpha(0.24f));
            g.strokePath(p, juce::PathStrokeType(2.6f));
            g.setColour(litCol);
            g.fillPath(p);
        } else {
            g.setColour(dimCol);
            g.fillPath(p);
        }
    };

    drawHoriz(y0 + t * 0.4f,  slant,       (segMask & 0x01u) != 0u); // A
    drawVert(x1 - t * 0.45f, y0, ym, slant, 0.0f,  (segMask & 0x02u) != 0u); // B
    drawVert(x1 - t * 0.45f, ym, y1, 0.0f, -slant, (segMask & 0x04u) != 0u); // C
    drawHoriz(y1 - t * 0.4f, -slant,       (segMask & 0x08u) != 0u); // D
    drawVert(x0 + t * 0.45f, ym, y1, 0.0f, -slant, (segMask & 0x10u) != 0u); // E
    drawVert(x0 + t * 0.45f, y0, ym, slant, 0.0f,  (segMask & 0x20u) != 0u); // F
    drawHoriz(ym,             0.0f,        (segMask & 0x40u) != 0u); // G
}

void K3LedDisplay::paint(juce::Graphics& g) {
    const auto b = getLocalBounds().toFloat();
    const auto& fonts = K3Fonts::instance();

    // Outer recessed anodized aluminum bezel
    g.setColour(juce::Colour(0xff0b0d10));
    g.fillRoundedRectangle(b, 5.0f);

    const auto glass = b.reduced(2.5f);
    juce::ColourGradient glassGrad(juce::Colour(0xff130c0e), glass.getX(), glass.getY(),
                                   juce::Colour(0xff090b0f), glass.getX(), glass.getBottom(), false);
    g.setGradientFill(glassGrad);
    g.fillRoundedRectangle(glass, 3.8f);

    // Subtle smoked acrylic diagonal sheen
    {
        juce::Path sheen;
        sheen.startNewSubPath(glass.getX() + 6.0f, glass.getY() + 1.0f);
        sheen.lineTo(glass.getX() + glass.getWidth() * 0.42f, glass.getY() + 1.0f);
        sheen.lineTo(glass.getX() + glass.getWidth() * 0.28f, glass.getBottom() - 1.0f);
        sheen.lineTo(glass.getX() + 2.0f, glass.getBottom() - 1.0f);
        sheen.closeSubPath();
        g.setColour(juce::Colours::white.withAlpha(0.03f));
        g.fillPath(sheen);
    }

    g.setColour(juce::Colour(0xff2b313a));
    g.drawRoundedRectangle(b.reduced(0.6f), 5.0f, 1.2f);
    g.setColour(juce::Colour(0xff24c6c9).withAlpha(0.45f));
    g.drawLine(glass.getX() + 8.0f, glass.getY() + 1.0f, glass.getRight() - 8.0f, glass.getY() + 1.0f, 1.0f);

    // Center divider between TONE display and PARAM / VALUE display
    const float splitX = glass.getX() + glass.getWidth() * 0.44f;
    g.setColour(juce::Colour(0xff242a33));
    g.drawLine(splitX, glass.getY() + 7.0f, splitX, glass.getBottom() - 7.0f, 1.0f);

    // Left Window: TONE 7-segment display
    g.setFont(fonts.condensedBold(9.5f));
    g.setColour(juce::Colour(0xff92a1b0));
    g.drawText("TONE NUMBER", juce::Rectangle<float>(glass.getX() + 10.0f, glass.getY() + 5.0f, 96.0f, 11.0f),
               juce::Justification::centredLeft, false);

    // Engine badge indicator inside glass
    g.setFont(fonts.mono(8.5f));
    g.setColour(romLoaded_ ? juce::Colour(0xff30e3ca) : juce::Colour(0xfff5a638));
    g.drawText(romLoaded_ ? "8031 ROM" : "PURE DSP",
               juce::Rectangle<float>(splitX - 64.0f, glass.getY() + 5.0f, 56.0f, 11.0f),
               juce::Justification::centredRight, false);

    const float digitY = glass.getY() + 19.0f;
    const float digitH = 39.0f;
    const float leftW = 24.0f;
    const float leftGap = 5.0f;
    const float leftStartX = glass.getX() + 20.0f;

    const juce::Colour redLit(0xffff4a2b);
    const juce::Colour redDim(0xff291212);
    for (int i = 0; i < 4; ++i) {
        const juce::Rectangle<float> dBox(leftStartX + float(i) * (leftW + leftGap), digitY, leftW, digitH);
        draw7SegDigit(g, dBox, charTo7SegMask(leftChars_[static_cast<size_t>(i)]), redLit, redDim);
    }

    // Active patch name & bank caption beneath TONE digits
    g.setFont(fonts.geometricSemiBold(11.0f));
    g.setColour(juce::Colour(0xffffbfa8));
    g.drawText(patchName_.toUpperCase(),
               juce::Rectangle<float>(glass.getX() + 10.0f, glass.getBottom() - 21.0f, splitX - glass.getX() - 18.0f, 15.0f),
               juce::Justification::centredLeft, true);

    // Right Window: PARAMETER & VALUE 7-segment display
    g.setFont(fonts.condensedBold(9.5f));
    g.setColour(juce::Colour(0xff92a1b0));
    g.drawText("PARAMETER", juce::Rectangle<float>(splitX + 12.0f, glass.getY() + 5.0f, 80.0f, 11.0f),
               juce::Justification::centredLeft, false);
    g.drawText("VALUE", juce::Rectangle<float>(splitX + 118.0f, glass.getY() + 5.0f, 64.0f, 11.0f),
               juce::Justification::centredLeft, false);

    // MIDI RX LED indicator top-right
    const juce::Rectangle<float> midiLed(glass.getRight() - 18.0f, glass.getY() + 7.0f, 7.0f, 7.0f);
    g.setColour(midiActive_ ? juce::Colour(0xff30f0c8) : juce::Colour(0xff1c2b2c));
    g.fillEllipse(midiLed);
    if (midiActive_) {
        g.setColour(juce::Colour(0xff30f0c8).withAlpha(0.30f));
        g.fillEllipse(midiLed.expanded(2.5f));
    }
    g.setFont(fonts.condensedBold(8.5f));
    g.setColour(juce::Colour(0xff7f8c99));
    g.drawText("MIDI", juce::Rectangle<float>(glass.getRight() - 46.0f, glass.getY() + 5.0f, 26.0f, 11.0f),
               juce::Justification::centredRight, false);

    const float rightStartX = splitX + 14.0f;
    const float rightW = 22.5f;
    const float rightGap = 4.5f;
    const juce::Colour amberLit(0xffff9f2e);
    const juce::Colour amberDim(0xff261b10);
    const juce::Colour cyanLit(0xff2ef0d8);
    const juce::Colour cyanDim(0xff0f2426);

    for (int i = 0; i < 6; ++i) {
        const float extraSplit = (i >= 2) ? 10.0f : 0.0f;
        const juce::Rectangle<float> dBox(rightStartX + float(i) * (rightW + rightGap) + extraSplit,
                                          digitY, rightW, digitH);
        const bool isParamIdx = (i < 2);
        draw7SegDigit(g, dBox,
                      charTo7SegMask(rightChars_[static_cast<size_t>(i)]),
                      isParamIdx ? amberLit : cyanLit,
                      isParamIdx ? amberDim : cyanDim);
    }

    // Live parameter text readout beneath PARAM/VALUE digits
    g.setFont(fonts.mono(10.2f));
    g.setColour(juce::Colour(0xff9cf5eb));
    g.drawText(paramReadout_,
               juce::Rectangle<float>(splitX + 12.0f, glass.getBottom() - 21.0f, glass.getRight() - splitX - 20.0f, 15.0f),
               juce::Justification::centredLeft, true);
}

void K3LedDisplay::mouseDown(const juce::MouseEvent& e) {
    if (e.mods.isPopupMenu() || e.mods.isAltDown() || !e.mods.isLeftButtonDown())
        return;
    const float splitX = float(getWidth()) * 0.44f;
    if (e.position.x < splitX && onToneClicked)
        onToneClicked();
}

void K3LedDisplay::mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails& wheel) {
    if (!scrollEnabled_ || std::abs(wheel.deltaY) < 1e-4f || !onParamWheel)
        return;
    onParamWheel(wheel.deltaY > 0.0f ? 1 : -1);
}

} // namespace k3_ui
