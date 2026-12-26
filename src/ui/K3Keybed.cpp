// SPDX-License-Identifier: MPL-2.0
#include "ui/K3Keybed.h"
#include "ui/K3Fonts.h"

#include <algorithm>
#include <cmath>

namespace k3_ui {

// ============================================================================
// K3Keybed::WheelControl
// ============================================================================
K3Keybed::WheelControl::WheelControl(const juce::String& label, bool springCenter, juce::Colour accent)
    : label_(label),
      springCenter_(springCenter),
      accent_(accent),
      norm_(springCenter ? 0.5f : 0.0f)
{
    setTitle(label + " Wheel");
    setTooltip(springCenter
                   ? "Pitch Bend Wheel (Drag vertically to bend pitch; springs back to center on release)"
                   : "Modulation Wheel (CC 1 - Drag vertically to introduce LFO vibrato; double-click for 0)");
    setWantsKeyboardFocus(false);
}

void K3Keybed::WheelControl::setNormalizedValue(float norm01) noexcept {
    if (dragging_)
        return;
    const float clamped = std::clamp(norm01, 0.0f, 1.0f);
    if (std::abs(norm_ - clamped) > 0.004f) {
        norm_ = clamped;
        repaint();
    }
}

void K3Keybed::WheelControl::applyMouseY(float y) {
    const float top = 8.0f;
    const float h = std::max(20.0f, float(getHeight()) - 26.0f);
    norm_ = std::clamp(1.0f - ((y - top) / h), 0.0f, 1.0f);
    if (onValueChanged)
        onValueChanged(norm_);
    repaint();
}

void K3Keybed::WheelControl::mouseDown(const juce::MouseEvent& e) {
    if (e.mods.isPopupMenu() || e.mods.isAltDown() || !e.mods.isLeftButtonDown())
        return;
    dragging_ = true;
    applyMouseY(e.position.y);
}

void K3Keybed::WheelControl::mouseDrag(const juce::MouseEvent& e) {
    if (dragging_ && !(e.mods.isRightButtonDown() && !e.mods.isLeftButtonDown()))
        applyMouseY(e.position.y);
}

void K3Keybed::WheelControl::releaseDrag() {
    if (!dragging_)
        return;
    dragging_ = false;
    if (springCenter_) {
        norm_ = 0.5f;
        if (onValueChanged)
            onValueChanged(0.5f);
        repaint();
    }
}

void K3Keybed::WheelControl::mouseUp(const juce::MouseEvent& e) {
    if (!dragging_ || (e.mods.isRightButtonDown() && !e.mods.isLeftButtonDown()))
        return;
    releaseDrag();
}

void K3Keybed::WheelControl::mouseDoubleClick(const juce::MouseEvent& e) {
    if (e.mods.isPopupMenu() || e.mods.isAltDown())
        return;
    norm_ = springCenter_ ? 0.5f : 0.0f;
    if (onValueChanged)
        onValueChanged(norm_);
    repaint();
}

void K3Keybed::WheelControl::paint(juce::Graphics& g) {
    const auto b = getLocalBounds().toFloat();
    const auto& fonts = K3Fonts::instance();

    const juce::Rectangle<float> well(b.getX() + 4.0f, b.getY() + 4.0f, b.getWidth() - 8.0f, b.getHeight() - 20.0f);
    g.setColour(juce::Colour(0xff080a0e));
    g.fillRoundedRectangle(well, 4.0f);
    g.setColour(juce::Colour(0xff2c333e));
    g.drawRoundedRectangle(well, 4.0f, 1.0f);

    // Molded 3D cylinder shading
    const auto inner = well.reduced(3.0f);
    juce::ColourGradient cyl(juce::Colour(0xff181c22), inner.getX(), inner.getY(),
                             juce::Colour(0xff181c22), inner.getX(), inner.getBottom(), false);
    cyl.addColour(0.50, juce::Colour(0xff3a414d));
    g.setGradientFill(cyl);
    g.fillRoundedRectangle(inner, 2.5f);

    // Horizontal ribs
    for (int i = 1; i < 11; ++i) {
        const float ry = inner.getY() + (float(i) / 11.0f) * inner.getHeight();
        g.setColour(juce::Colours::black.withAlpha(0.32f));
        g.drawHorizontalLine(static_cast<int>(ry), inner.getX() + 1.0f, inner.getRight() - 1.0f);
    }

    // Glowing position notch
    const float travel = inner.getHeight() - 10.0f;
    const float ny = inner.getBottom() - 5.0f - norm_ * travel;
    const juce::Rectangle<float> thumb(inner.getX() + 1.0f, ny - 3.0f, inner.getWidth() - 2.0f, 6.0f);
    g.setColour(juce::Colour(0xff111419));
    g.fillRoundedRectangle(thumb.expanded(0.8f), 1.5f);
    g.setColour(accent_);
    g.fillRoundedRectangle(thumb, 1.2f);

    g.setFont(fonts.condensedBold(9.0f));
    g.setColour(juce::Colour(0xffaeb8c4));
    g.drawText(label_, juce::Rectangle<float>(0.0f, b.getBottom() - 14.0f, b.getWidth(), 13.0f),
               juce::Justification::centred, false);
}

// ============================================================================
// K3Keybed::KeysCanvas
// ============================================================================
K3Keybed::KeysCanvas::KeysCanvas(k3_plugin::OpenAMK3Processor& proc)
    : proc_(proc)
{
    setTitle("61-Key Velocity & Aftertouch Keyboard");
    setTooltip("61-Key Keyboard (C1..C6): Vertical click position controls velocity; vertical drag while holding sends Aftertouch pressure.");
    setWantsKeyboardFocus(false);
}

bool K3Keybed::KeysCanvas::isBlackKey(int midiNote) noexcept {
    const int pc = ((midiNote % 12) + 12) % 12;
    return pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10;
}

bool K3Keybed::KeysCanvas::isNoteLit(int midiNote) const noexcept {
    if (midiNote == mouseNote_)
        return true;
    if (midiNote < 0 || midiNote > 127)
        return false;
    if (midiNote < 64)
        return (heldLo_ & (1ULL << midiNote)) != 0u;
    return (heldHi_ & (1ULL << (midiNote - 64))) != 0u;
}

void K3Keybed::KeysCanvas::setHeldMasks(uint64_t lo, uint64_t hi) noexcept {
    if (heldLo_ != lo || heldHi_ != hi) {
        heldLo_ = lo;
        heldHi_ = hi;
        repaint();
    }
}

void K3Keybed::KeysCanvas::releaseActiveMouseNote() {
    leftDragging_ = false;
    if (mouseNote_ >= 0) {
        proc_.sendUiNoteOff(mouseNote_);
        proc_.sendUiChannelAftertouch(0);
        mouseNote_ = -1;
        repaint();
    }
}

int K3Keybed::KeysCanvas::noteAtPoint(juce::Point<float> pt, int& outVelocity) const noexcept {
    const float w = float(getWidth());
    const float h = float(getHeight());
    if (w <= 10.0f || h <= 10.0f)
        return -1;
    if (pt.x < 0.0f || pt.x >= w || pt.y < 0.0f || pt.y >= h)
        return -1;

    constexpr int kNumWhite = 36; // C1..C6 inclusive
    const float whiteW = w / float(kNumWhite);
    const float blackW = whiteW * 0.62f;
    const float blackH = h * 0.60f;

    // Check black keys first
    if (pt.y >= 0.0f && pt.y <= blackH) {
        int whiteIdx = 0;
        for (int n = kFirstNote; n <= kLastNote; ++n) {
            if (!isBlackKey(n)) {
                ++whiteIdx;
                continue;
            }
            const float bx = float(whiteIdx) * whiteW - blackW * 0.5f;
            if (pt.x >= bx && pt.x <= bx + blackW) {
                const float vNorm = std::clamp(pt.y / blackH, 0.15f, 1.0f);
                outVelocity = std::clamp(static_cast<int>(std::lround(28.0f + vNorm * 99.0f)), 1, 127);
                return n;
            }
        }
    }

    // White keys
    const int targetWhite = std::clamp(static_cast<int>(pt.x / whiteW), 0, kNumWhite - 1);
    int whiteIdx = 0;
    for (int n = kFirstNote; n <= kLastNote; ++n) {
        if (isBlackKey(n))
            continue;
        if (whiteIdx == targetWhite) {
            const float vNorm = std::clamp(pt.y / h, 0.15f, 1.0f);
            outVelocity = std::clamp(static_cast<int>(std::lround(24.0f + vNorm * 103.0f)), 1, 127);
            return n;
        }
        ++whiteIdx;
    }
    return -1;
}

void K3Keybed::KeysCanvas::mouseDown(const juce::MouseEvent& e) {
    if (e.mods.isPopupMenu() || e.mods.isAltDown() || !e.mods.isLeftButtonDown())
        return;
    int vel = 100;
    const int note = noteAtPoint(e.position, vel);
    releaseActiveMouseNote();
    leftDragging_ = true;
    if (note >= 0) {
        mouseNote_ = note;
        proc_.sendUiNoteOn(note, vel);
        repaint();
    }
}

void K3Keybed::KeysCanvas::mouseDrag(const juce::MouseEvent& e) {
    if (!leftDragging_ || (e.mods.isRightButtonDown() && !e.mods.isLeftButtonDown()))
        return;
    int vel = 100;
    const int note = noteAtPoint(e.position, vel);
    if (note != mouseNote_) {
        if (mouseNote_ >= 0) {
            proc_.sendUiNoteOff(mouseNote_);
            proc_.sendUiChannelAftertouch(0);
        }
        mouseNote_ = note;
        if (note >= 0)
            proc_.sendUiNoteOn(note, vel);
        repaint();
    } else if (mouseNote_ >= 0) {
        const float pressNorm = std::clamp(e.position.y / std::max(1.0f, float(getHeight())), 0.0f, 1.0f);
        proc_.sendUiChannelAftertouch(static_cast<int>(std::lround(pressNorm * 127.0f)));
    }
}

void K3Keybed::KeysCanvas::mouseUp(const juce::MouseEvent& e) {
    if (!leftDragging_ || (e.mods.isRightButtonDown() && !e.mods.isLeftButtonDown()))
        return;
    releaseActiveMouseNote();
}

void K3Keybed::KeysCanvas::paint(juce::Graphics& g) {
    const auto b = getLocalBounds().toFloat();
    const auto& fonts = K3Fonts::instance();
    constexpr int kNumWhite = 36;
    const float whiteW = b.getWidth() / float(kNumWhite);
    const float blackW = whiteW * 0.62f;
    const float blackH = b.getHeight() * 0.60f;

    // White keys
    int whiteIdx = 0;
    for (int n = kFirstNote; n <= kLastNote; ++n) {
        if (isBlackKey(n))
            continue;
        const bool lit = isNoteLit(n);
        const juce::Rectangle<float> kr(float(whiteIdx) * whiteW + 0.5f, 0.0f, whiteW - 1.0f, b.getHeight() - 1.0f);

        juce::Colour topC = lit ? juce::Colour(0xff9cf7ef) : juce::Colour(0xfff4f5f7);
        juce::Colour botC = lit ? juce::Colour(0xff30d5c8) : juce::Colour(0xffd6dce3);
        juce::ColourGradient wg(topC, kr.getX(), kr.getY(), botC, kr.getX(), kr.getBottom(), false);
        g.setGradientFill(wg);
        g.fillRoundedRectangle(kr, 2.2f);

        g.setColour(juce::Colour(0xff14181f));
        g.drawRoundedRectangle(kr, 2.2f, 0.75f);

        if ((n % 12) == 0) {
            const int oct = (n / 12) - 1;
            g.setFont(fonts.condensedBold(8.5f));
            g.setColour(lit ? juce::Colour(0xff0b181a) : juce::Colour(0xff6b7582));
            g.drawText("C" + juce::String(oct),
                       juce::Rectangle<float>(kr.getX(), kr.getBottom() - 14.0f, kr.getWidth(), 12.0f),
                       juce::Justification::centred, false);
        }
        ++whiteIdx;
    }

    // Top red felt strip shadow
    g.setColour(juce::Colour(0xff7a1e24));
    g.fillRect(0.0f, 0.0f, b.getWidth(), 2.5f);

    // Black keys
    whiteIdx = 0;
    for (int n = kFirstNote; n <= kLastNote; ++n) {
        if (!isBlackKey(n)) {
            ++whiteIdx;
            continue;
        }
        const bool lit = isNoteLit(n);
        const float bx = float(whiteIdx) * whiteW - blackW * 0.5f;
        const juce::Rectangle<float> bk(bx, 1.5f, blackW, blackH);

        g.setColour(juce::Colour(0x77000000));
        g.fillRoundedRectangle(bk.translated(1.0f, 2.0f), 2.0f);

        juce::Colour topC = lit ? juce::Colour(0xff3ce8d8) : juce::Colour(0xff2c313a);
        juce::Colour botC = lit ? juce::Colour(0xff168f88) : juce::Colour(0xff111419);
        juce::ColourGradient bg(topC, bk.getX(), bk.getY(), botC, bk.getX(), bk.getBottom(), false);
        g.setGradientFill(bg);
        g.fillRoundedRectangle(bk, 1.8f);

        g.setColour(juce::Colours::white.withAlpha(lit ? 0.40f : 0.14f));
        g.drawRoundedRectangle(bk.reduced(1.2f, 1.5f), 1.2f, 0.7f);
    }
}

// ============================================================================
// K3Keybed
// ============================================================================
K3Keybed::K3Keybed(k3_plugin::OpenAMK3Processor& processor)
    : proc_(processor),
      pitchWheel_("PITCH", true, juce::Colour(0xff24c6c9)),
      modWheel_("MOD", false, juce::Colour(0xfff09b36)),
      keysCanvas_(processor)
{
    pitchWheel_.onValueChanged = [this](float norm01) {
        proc_.sendUiPitchBend(static_cast<int>(std::lround(norm01 * 16383.0f)));
    };
    modWheel_.onValueChanged = [this](float norm01) {
        proc_.sendUiModWheel(static_cast<int>(std::lround(norm01 * 127.0f)));
    };

    addAndMakeVisible(pitchWheel_);
    addAndMakeVisible(modWheel_);
    addAndMakeVisible(keysCanvas_);
}

void K3Keybed::updateFromSnapshot(const k3_plugin::UiSnapshot& snap) {
    pitchWheel_.setNormalizedValue(float(snap.pitchBend14) / 16383.0f);
    modWheel_.setNormalizedValue(float(snap.modWheel7) / 127.0f);
    keysCanvas_.setHeldMasks(snap.heldNotesLo, snap.heldNotesHi);
}

void K3Keybed::releaseMouseNotes() {
    pitchWheel_.releaseDrag();
    modWheel_.releaseDrag();
    keysCanvas_.releaseActiveMouseNote();
}

void K3Keybed::resized() {
    pitchWheel_.setBounds(18, 10, 48, 118);
    modWheel_.setBounds(74, 10, 48, 118);
    keysCanvas_.setBounds(136, 10, 1030, 118);
}

void K3Keybed::paint(juce::Graphics& g) {
    const auto b = getLocalBounds().toFloat();
    juce::ColourGradient bg(juce::Colour(0xff14171d), 0.0f, 0.0f,
                            juce::Colour(0xff0b0d11), 0.0f, b.getHeight(), false);
    g.setGradientFill(bg);
    g.fillRect(b);

    // Recessed keybed cheek & well
    g.setColour(juce::Colour(0xff08090c));
    g.fillRoundedRectangle(133.0f, 7.0f, 1036.0f, 123.0f, 3.0f);
    g.setColour(juce::Colour(0xff272e38));
    g.drawLine(128.0f, 8.0f, 128.0f, b.getHeight() - 8.0f, 1.0f);
}

} // namespace k3_ui
