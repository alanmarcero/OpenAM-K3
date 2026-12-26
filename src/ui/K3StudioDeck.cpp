// SPDX-License-Identifier: MPL-2.0
#include "ui/K3StudioDeck.h"

#include <algorithm>
#include <cmath>

namespace k3_ui {

namespace {

juce::Colour sectionAccentFor(const juce::String& sec) noexcept {
    if (sec == "OSC 1")  return juce::Colour(0xff24c6c9);
    if (sec == "OSC 2")  return juce::Colour(0xff38b2f2);
    if (sec == "MIX")    return juce::Colour(0xfff09b36);
    if (sec == "VCF")    return juce::Colour(0xffff6e40);
    if (sec == "VCA")    return juce::Colour(0xff4cd98b);
    if (sec == "CHORUS") return juce::Colour(0xffb57cff);
    if (sec == "LFO")    return juce::Colour(0xff2ed8c3);
    return juce::Colour(0xfff2b84b); // TOUCH
}

} // namespace

// ============================================================================
// K3StudioKnob
// ============================================================================
K3StudioKnob::K3StudioKnob(k3_plugin::OpenAMK3Processor& proc,
                           const k3_params::Spec& spec,
                           juce::Colour accentCol)
    : proc_(proc),
      spec_(spec),
      param_(proc.apvts().getParameter(spec.id)),
      accent_(accentCol),
      cachedVal_(spec.defaultVal)
{
    setTitle(spec.name);
    setTooltip(juce::String(spec.tooltip)
               + " (Double-click to reset; Shift-drag for fine adjust; Right-click or Alt-click for Lock / CC / Value)");
    setWantsKeyboardFocus(false);
}

K3StudioKnob::~K3StudioKnob() {
    if (gestureOpen_ && param_ != nullptr) {
        gestureOpen_ = false;
        param_->endChangeGesture();
    }
}

void K3StudioKnob::syncFromState(int activeCursorParamNum, bool showCcBadge) {
    int nextVal = cachedVal_;
    if (param_ != nullptr)
        nextVal = std::clamp(static_cast<int>(std::lround(proc_.midiCc().valueFor(spec_.id))),
                             spec_.minVal, spec_.maxVal);
    const int nextCc = showCcBadge ? proc_.midiCc().assignment(spec_.id) : -1;
    const bool nextLocked = proc_.midiCc().isLocked(spec_.id);
    const bool nextCursor = (activeCursorParamNum == spec_.k3ParamNum);

    if (nextVal != cachedVal_ || nextCc != ccNum_ || nextLocked != locked_ || nextCursor != isCursorActive_) {
        cachedVal_ = nextVal;
        ccNum_ = nextCc;
        locked_ = nextLocked;
        isCursorActive_ = nextCursor;
        repaint();
    }
}

void K3StudioKnob::paint(juce::Graphics& g) {
    const auto b = getLocalBounds().toFloat();
    const auto& fonts = K3Fonts::instance();
    const bool isToggle = (spec_.minVal == 0 && spec_.maxVal == 1);

    // Subtle highlight frame when selected as the active hardware parameter
    if (isCursorActive_) {
        g.setColour(accent_.withAlpha(0.14f));
        g.fillRoundedRectangle(b.reduced(1.5f), 4.0f);
        g.setColour(accent_.withAlpha(0.55f));
        g.drawRoundedRectangle(b.reduced(1.5f), 4.0f, 1.0f);
    }

    // Parameter number + short label header
    g.setFont(fonts.condensedBold(9.4f));
    g.setColour(isCursorActive_ ? juce::Colours::white : juce::Colour(0xffc3cdd8));
    const juce::String hdr = (spec_.k3ParamNum <= 39)
        ? (juce::String(spec_.k3ParamNum).paddedLeft('0', 2) + " " + spec_.shortLabel)
        : juce::String(spec_.shortLabel);
    g.drawText(hdr, juce::Rectangle<float>(b.getX() + 2.0f, b.getY() + 2.0f, b.getWidth() - 4.0f, 12.0f),
               juce::Justification::centred, true);

    if (isToggle) {
        // Illuminated hardware toggle button style inside cell
        const bool on = (cachedVal_ != 0);
        const juce::Rectangle<float> pad(b.getCentreX() - 24.0f, b.getY() + 26.0f, 48.0f, 26.0f);
        g.setColour(juce::Colour(0xff0b0d11));
        g.fillRoundedRectangle(pad.expanded(1.2f), 3.5f);
        juce::ColourGradient pg(on ? accent_.brighter(0.10f) : juce::Colour(0xff323842), pad.getX(), pad.getY(),
                                on ? accent_.darker(0.35f)   : juce::Colour(0xff20242c), pad.getX(), pad.getBottom(), false);
        g.setGradientFill(pg);
        g.fillRoundedRectangle(pad, 3.0f);
        g.setColour(juce::Colours::white.withAlpha(on ? 0.35f : 0.14f));
        g.drawRoundedRectangle(pad.reduced(0.5f), 2.8f, 0.8f);
        g.setFont(fonts.condensedBold(11.0f));
        g.setColour(on ? juce::Colour(0xff0c1116) : juce::Colour(0xffcdd6e0));
        g.drawText(on ? "ON" : "OFF", pad, juce::Justification::centred, false);
    } else {
        const float cx = b.getCentreX();
        const float cy = b.getY() + 41.0f;
        const float rad = 18.5f;
        constexpr float kStartAng = -2.35619449f;
        constexpr float kEndAng   =  2.35619449f;

        const float span = std::max(1.0f, float(spec_.maxVal - spec_.minVal));
        const float norm = std::clamp(float(cachedVal_ - spec_.minVal) / span, 0.0f, 1.0f);
        const float valAng = kStartAng + norm * (kEndAng - kStartAng);

        // Background track arc
        juce::Path trackArc;
        trackArc.addCentredArc(cx, cy, rad + 3.2f, rad + 3.2f, 0.0f, kStartAng, kEndAng, true);
        g.setColour(juce::Colour(0xff0d1015));
        g.strokePath(trackArc, juce::PathStrokeType(2.8f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

        // Glowing value arc (center-origin for bipolar params!)
        const float originNorm = (spec_.minVal < 0) ? (float(-spec_.minVal) / span) : 0.0f;
        const float originAng = kStartAng + originNorm * (kEndAng - kStartAng);
        if (std::abs(valAng - originAng) > 0.02f) {
            juce::Path valArc;
            valArc.addCentredArc(cx, cy, rad + 3.2f, rad + 3.2f, 0.0f,
                                 std::min(originAng, valAng), std::max(originAng, valAng), true);
            g.setColour(accent_);
            g.strokePath(valArc, juce::PathStrokeType(2.8f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        }

        // Rotary knob body + shadow
        const juce::Rectangle<float> knob(cx - rad, cy - rad, rad * 2.0f, rad * 2.0f);
        g.setColour(juce::Colour(0x88000000));
        g.fillEllipse(knob.translated(1.0f, 2.0f));

        g.setColour(juce::Colour(0xff14181e));
        g.fillEllipse(knob);

        const auto cap = knob.reduced(2.2f);
        juce::ColourGradient cg(juce::Colour(dragging_ ? 0xff5a6370 : 0xff49515d), cap.getX(), cap.getY(),
                                juce::Colour(0xff232830), cap.getRight(), cap.getBottom(), false);
        g.setGradientFill(cg);
        g.fillEllipse(cap);
        g.setColour(juce::Colours::white.withAlpha(0.18f));
        g.drawEllipse(cap.reduced(0.4f), 0.8f);

        // Pointer line (JUCE arc angle 0 = 12 o'clock, clockwise positive -> sin(a), -cos(a))
        const float px0 = cx + std::sin(valAng) * (rad * 0.28f);
        const float py0 = cy - std::cos(valAng) * (rad * 0.28f);
        const float px1 = cx + std::sin(valAng) * (rad * 0.80f);
        const float py1 = cy - std::cos(valAng) * (rad * 0.80f);
        g.setColour(accent_.brighter(0.35f));
        g.drawLine(px0, py0, px1, py1, 2.1f);
    }

    // Bottom readout pill
    const juce::Rectangle<float> valBox(b.getX() + 3.5f, b.getBottom() - 18.5f, b.getWidth() - 7.0f, 15.0f);
    g.setColour(juce::Colour(0xff0d1015));
    g.fillRoundedRectangle(valBox, 2.5f);
    g.setColour(locked_ ? juce::Colour(0xfff2b441).withAlpha(0.65f) : juce::Colour(0xff262c36));
    g.drawRoundedRectangle(valBox, 2.5f, 0.8f);

    g.setFont(fonts.mono(9.0f));
    g.setColour(locked_ ? juce::Colour(0xfff7cf78) : accent_.brighter(0.38f));
    g.drawText(k3_params::formatSpecValue(spec_, cachedVal_), valBox.reduced(2.0f, 0.0f),
               juce::Justification::centred, true);

    if (ccNum_ >= 0) {
        const juce::Rectangle<float> ccPill(b.getRight() - 25.0f, b.getY() + 14.0f, 23.0f, 10.0f);
        g.setColour(juce::Colour(0xd9122926));
        g.fillRoundedRectangle(ccPill, 2.0f);
        g.setFont(fonts.mono(7.2f));
        g.setColour(juce::Colour(0xff44e39b));
        g.drawText("C" + juce::String(ccNum_), ccPill, juce::Justification::centred, false);
    }
}

void K3StudioKnob::mouseDown(const juce::MouseEvent& e) {
    menuGesture_ = e.mods.isPopupMenu() || e.mods.isAltDown();
    if (menuGesture_) {
        if (onContextMenu)
            onContextMenu(spec_.id, *this);
        return;
    }
    if (!e.mods.isLeftButtonDown() || param_ == nullptr)
        return;

    if (onSelected)
        onSelected(spec_.k3ParamNum);

    if (proc_.midiCc().isLocked(spec_.id))
        return;

    if (spec_.minVal == 0 && spec_.maxVal == 1) {
        param_->beginChangeGesture();
        param_->setValueNotifyingHost(cachedVal_ == 0 ? 1.0f : 0.0f);
        param_->endChangeGesture();
        proc_.pushUndoSnapshot(spec_.id);
        syncFromState(proc_.activeParamCursor(), proc_.extendedSettings().ccBadgesEnabled);
        return;
    }

    dragging_ = true;
    dragLastY_ = e.position.y;
    dragNormAccum_ = param_->getValue();
    gestureOpen_ = true;
    param_->beginChangeGesture();
    repaint();
}

void K3StudioKnob::mouseDrag(const juce::MouseEvent& e) {
    if (menuGesture_ || !dragging_ || !gestureOpen_ || param_ == nullptr)
        return;
    const float dy = dragLastY_ - e.position.y;
    dragLastY_ = e.position.y;
    const float sens = e.mods.isShiftDown() ? 420.0f : 135.0f;
    dragNormAccum_ = std::clamp(dragNormAccum_ + dy / sens, 0.0f, 1.0f);

    const int plain = std::clamp(
        spec_.minVal + static_cast<int>(std::lround(dragNormAccum_ * float(spec_.maxVal - spec_.minVal))),
        spec_.minVal, spec_.maxVal);
    const float quantizedNorm = std::clamp(param_->convertTo0to1(static_cast<float>(plain)), 0.0f, 1.0f);
    if (std::abs(param_->getValue() - quantizedNorm) > 1e-5f)
        param_->setValueNotifyingHost(quantizedNorm);
    syncFromState(proc_.activeParamCursor(), proc_.extendedSettings().ccBadgesEnabled);
}

void K3StudioKnob::mouseUp(const juce::MouseEvent&) {
    dragging_ = false;
    if (gestureOpen_ && param_ != nullptr) {
        gestureOpen_ = false;
        param_->endChangeGesture();
        proc_.pushUndoSnapshot(spec_.id);
    }
    repaint();
}

void K3StudioKnob::mouseDoubleClick(const juce::MouseEvent& e) {
    if (e.mods.isPopupMenu() || e.mods.isAltDown() || param_ == nullptr || proc_.midiCc().isLocked(spec_.id))
        return;
    proc_.midiCc().resetParamToDefault(spec_.id);
    proc_.pushUndoSnapshot(spec_.id);
    syncFromState(proc_.activeParamCursor(), proc_.extendedSettings().ccBadgesEnabled);
}

void K3StudioKnob::mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) {
    if (!proc_.extendedSettings().scrollWheelEnabled || param_ == nullptr || proc_.midiCc().isLocked(spec_.id) || std::abs(wheel.deltaY) < 1e-4f)
        return;
    if (onSelected)
        onSelected(spec_.k3ParamNum);
    const int step = (wheel.deltaY > 0.0f) ? 1 : -1;
    const int mult = (!e.mods.isShiftDown() && (spec_.maxVal - spec_.minVal) >= 60) ? 2 : 1;
    const int next = std::clamp(cachedVal_ + step * mult, spec_.minVal, spec_.maxVal);
    if (next == cachedVal_)
        return;
    param_->beginChangeGesture();
    param_->setValueNotifyingHost(std::clamp(param_->convertTo0to1(static_cast<float>(next)), 0.0f, 1.0f));
    param_->endChangeGesture();
    proc_.pushUndoSnapshot(spec_.id);
    syncFromState(proc_.activeParamCursor(), proc_.extendedSettings().ccBadgesEnabled);
}

// ============================================================================
// K3ScopeDisplay
// ============================================================================
K3ScopeDisplay::K3ScopeDisplay() {
    setTitle("Live Output & Wavetable Oscilloscope");
    setTooltip("Live Stereo Output Oscilloscope with overlaid OSC 1 (cyan) & OSC 2 (amber) digital wave previews.");
    setWantsKeyboardFocus(false);
}

void K3ScopeDisplay::updateFromSnapshot(const k3_plugin::UiSnapshot& snap) {
    scope_ = snap.scope;
    osc1Wave_ = snap.osc1WavePreview;
    osc2Wave_ = snap.osc2WavePreview;
    osc1Idx_ = snap.patch.osc1Wave;
    osc2Idx_ = snap.patch.osc2Wave;
    repaint();
}

void K3ScopeDisplay::paint(juce::Graphics& g) {
    const auto b = getLocalBounds().toFloat();
    const auto& fonts = K3Fonts::instance();

    g.setColour(juce::Colour(0xff080b0f));
    g.fillRoundedRectangle(b, 5.0f);
    g.setColour(juce::Colour(0xff26313d));
    g.drawRoundedRectangle(b.reduced(0.6f), 5.0f, 1.1f);

    const auto screen = b.reduced(6.0f);

    // Subtle CRT graticule grid
    g.setColour(juce::Colour(0xff142429));
    for (int i = 1; i < 8; ++i) {
        const float gx = screen.getX() + (float(i) / 8.0f) * screen.getWidth();
        g.drawVerticalLine(static_cast<int>(gx), screen.getY(), screen.getBottom());
    }
    g.drawHorizontalLine(static_cast<int>(screen.getCentreY()), screen.getX(), screen.getRight());

    // Header captions
    g.setFont(fonts.condensedBold(8.8f));
    g.setColour(juce::Colour(0xff24e0d0));
    g.drawText("DWM1: " + juce::String(osc1Idx_).paddedLeft('0', 2) + " " + k3::waveDisplayName(osc1Idx_),
               juce::Rectangle<float>(screen.getX() + 2.0f, screen.getY(), screen.getWidth() * 0.5f, 11.0f),
               juce::Justification::centredLeft, true);
    g.setColour(juce::Colour(0xfff5a43b));
    g.drawText("DWM2: " + juce::String(osc2Idx_).paddedLeft('0', 2) + " " + k3::waveDisplayName(osc2Idx_),
               juce::Rectangle<float>(screen.getCentreX(), screen.getY(), screen.getWidth() * 0.5f - 2.0f, 11.0f),
               juce::Justification::centredRight, true);

    // Miniature OSC 1 & OSC 2 single-cycle reference traces in bottom strip
    const float refStripY = screen.getBottom() - 19.5f;
    g.setColour(juce::Colour(0xff192630));
    g.drawHorizontalLine(static_cast<int>(refStripY - 1.0f), screen.getX(), screen.getRight());
    g.drawVerticalLine(static_cast<int>(screen.getCentreX()), refStripY + 1.0f, screen.getBottom() - 1.0f);

    auto drawMiniWave = [&](const std::array<float, 128>& wv, juce::Rectangle<float> area, juce::Colour col) {
        juce::Path p;
        for (int i = 0; i < 128; ++i) {
            const float x = area.getX() + (float(i) / 127.0f) * area.getWidth();
            const float y = area.getCentreY() - std::clamp(wv[static_cast<size_t>(i)], -1.0f, 1.0f) * (area.getHeight() * 0.43f);
            if (i == 0) p.startNewSubPath(x, y); else p.lineTo(x, y);
        }
        g.setColour(col.withAlpha(0.78f));
        g.strokePath(p, juce::PathStrokeType(1.3f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    };
    drawMiniWave(osc1Wave_, {screen.getX() + 3.0f, refStripY + 1.5f, screen.getWidth() * 0.46f, 17.0f},
                 juce::Colour(0xff24e0d0));
    drawMiniWave(osc2Wave_, {screen.getRight() - screen.getWidth() * 0.46f - 3.0f, refStripY + 1.5f,
                             screen.getWidth() * 0.46f, 17.0f},
                 juce::Colour(0xfff5a43b));

    // Main live stereo output phosphor waveform (window-peak auto-ranged so hot chords never flat-clip)
    const juce::Rectangle<float> waveArea(screen.getX(), screen.getY() + 13.0f,
                                          screen.getWidth(), screen.getHeight() - 35.0f);

    // Rising zero-crossing trigger for stable trace
    int trig = 0;
    for (int i = 1; i < 80; ++i) {
        if (scope_[static_cast<size_t>(i - 1)] <= 0.0f && scope_[static_cast<size_t>(i)] > 0.0f) {
            trig = i;
            break;
        }
    }

    constexpr int kPts = 176;
    float peak = 0.01f;
    for (int i = 0; i < kPts; ++i)
        peak = std::max(peak, std::abs(scope_[static_cast<size_t>((trig + i) & 255)]));
    const float autoGain = (peak > 0.86f) ? (0.86f / peak) : 1.0f;

    juce::Path trace;
    for (int i = 0; i < kPts; ++i) {
        const float s = std::clamp(scope_[static_cast<size_t>((trig + i) & 255)] * autoGain, -0.96f, 0.96f);
        const float x = waveArea.getX() + (float(i) / float(kPts - 1)) * waveArea.getWidth();
        const float y = waveArea.getCentreY() - s * (waveArea.getHeight() * 0.46f);
        if (i == 0) trace.startNewSubPath(x, y); else trace.lineTo(x, y);
    }

    g.setColour(juce::Colour(0xff28f0dc).withAlpha(0.24f));
    g.strokePath(trace, juce::PathStrokeType(3.4f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    g.setColour(juce::Colour(0xff6efcf2));
    g.strokePath(trace, juce::PathStrokeType(1.55f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

// ============================================================================
// K3StudioDeck
// ============================================================================
K3StudioDeck::K3StudioDeck(k3_plugin::OpenAMK3Processor& processor)
    : proc_(processor)
{
    const auto& specs = k3_params::allSpecs();
    knobs_.reserve(specs.size());

    // Exact 3-row visual ordering:
    //   Row 0 (11): OSC 1 (4) | OSC 2 (3) | MIX (4) + Oscilloscope
    //   Row 1 (14): VCF (8) | VCA (5) | CHORUS (1)
    //   Row 2 (14): LFO (6) | TOUCH (8)
    static constexpr const char* kOrderedIds[39] = {
        // Row 0 (11)
        "osc1_wave", "osc1_range", "porta_speed", "porta_on",
        "osc2_wave", "osc2_coarse", "osc2_fine",
        "balance", "auto_bend", "pitch_bend_range", "mono_mode",
        // Row 1 (14)
        "vcf_cutoff", "vcf_reso", "low_cut_hpf", "vcf_env", "vcf_attack", "vcf_decay", "vcf_sustain", "vcf_release",
        "vca_level", "vca_attack", "vca_decay", "vca_sustain", "vca_release",
        "chorus",
        // Row 2 (14): LFO 25..30 | TOUCH 31..38 (6P-16 verified ascending hardware order)
        "lfo_shape", "lfo_speed", "delay_time", "lfo_to_osc", "lfo_to_vcf", "lfo_to_vca",
        "key_to_vcf", "key_to_vca", "press_to_bal", "press_to_vcf", "press_to_vca", "press_to_lfo", "vel_to_vcf", "vel_to_vca"
    };

    for (const char* id : kOrderedIds) {
        const auto* s = k3_params::findSpecById(id);
        jassert(s != nullptr);
        if (s == nullptr)
            continue;
        auto knob = std::make_unique<K3StudioKnob>(proc_, *s, sectionAccentFor(s->section));
        knob->onSelected = [this](int pNum) { proc_.selectActiveParamCursor(pNum); };
        knob->onContextMenu = [this](const juce::String& pid, juce::Component& anchor) {
            if (onParamContextMenu)
                onParamContextMenu(pid, anchor);
        };
        addAndMakeVisible(*knob);
        knobs_.push_back(std::move(knob));
    }

    addAndMakeVisible(scopeDisplay_);
}

void K3StudioDeck::updateFromSnapshot(const k3_plugin::UiSnapshot& snap, bool showCcBadges) {
    scopeDisplay_.updateFromSnapshot(snap);
    for (auto& k : knobs_)
        k->syncFromState(snap.activeParamNum, showCcBadges);
}

void K3StudioDeck::resized() {
    sections_.clear();
    if (knobs_.size() < 39u)
        return;

    // Row 0: 11 controls across x = 14..894 (cellW = 80, y = 20, h = 88) + Scope at x = 904..1166
    constexpr int r0Y = 20;
    constexpr int r0H = 88;
    constexpr int r0W = 80;
    for (int i = 0; i < 11; ++i)
        knobs_[static_cast<size_t>(i)]->setBounds(14 + i * r0W, r0Y, r0W - 2, r0H);
    scopeDisplay_.setBounds(904, 8, 262, 102);

    // Row 1: 14 controls across x = 14..1162 (cellW = 82, y = 126, h = 88)
    constexpr int r1Y = 126;
    constexpr int r1H = 88;
    constexpr int r1W = 82;
    for (int i = 0; i < 14; ++i)
        knobs_[static_cast<size_t>(11 + i)]->setBounds(14 + i * r1W, r1Y, r1W - 2, r1H);

    // Row 2: 14 controls across x = 14..1162 (cellW = 82, y = 234, h = 88)
    constexpr int r2Y = 234;
    constexpr int r2H = 88;
    constexpr int r2W = 82;
    for (int i = 0; i < 14; ++i)
        knobs_[static_cast<size_t>(25 + i)]->setBounds(14 + i * r2W, r2Y, r2W - 2, r2H);

    auto makeBox = [](const char* title, const char* secKey, int x, int y, int w, int h) -> SectionBox {
        return {title, sectionAccentFor(secKey), juce::Rectangle<float>(float(x), float(y), float(w), float(h))};
    };

    sections_.push_back(makeBox("DWM OSCILLATOR 1",          "OSC 1",  12,           6, 4 * r0W - 2,  104));
    sections_.push_back(makeBox("DWM OSCILLATOR 2",          "OSC 2",  12 + 4 * r0W, 6, 3 * r0W - 2,  104));
    sections_.push_back(makeBox("MIX & PITCH AUTO-BEND",     "MIX",    12 + 7 * r0W, 6, 4 * r0W - 2,  104));

    sections_.push_back(makeBox("SSM2044 4-POLE ANALOG VCF & HPF", "VCF",    12,            113, 8 * r1W - 2, 103));
    sections_.push_back(makeBox("BA6110 VCA & ENVELOPE",           "VCA",    12 + 8 * r1W,  113, 5 * r1W - 2, 103));
    sections_.push_back(makeBox("MN3009 BBD",                      "CHORUS", 12 + 13 * r1W, 113, 1 * r1W - 2, 103));

    sections_.push_back(makeBox("LFO & DELAY MODULATION",          "LFO",    12,            221, 6 * r2W - 2, 103));
    sections_.push_back(makeBox("VELOCITY, AFTERTOUCH & KEYBOARD SCALING", "TOUCH", 12 + 6 * r2W, 221, 8 * r2W - 2, 103));
}

void K3StudioDeck::paint(juce::Graphics& g) {
    const auto b = getLocalBounds().toFloat();
    const auto& fonts = K3Fonts::instance();

    juce::ColourGradient bg(juce::Colour(0xff151920), 0.0f, 0.0f,
                            juce::Colour(0xff101319), 0.0f, b.getHeight(), false);
    g.setGradientFill(bg);
    g.fillRect(b);

    for (const auto& s : sections_) {
        g.setColour(juce::Colour(0xff191e26));
        g.fillRoundedRectangle(s.bounds, 4.0f);
        g.setColour(juce::Colour(0xff28303b));
        g.drawRoundedRectangle(s.bounds, 4.0f, 1.0f);

        // Colored top rule & header title
        g.setColour(s.accent.withAlpha(0.85f));
        g.fillRoundedRectangle(s.bounds.getX() + 6.0f, s.bounds.getY() + 2.0f, s.bounds.getWidth() - 12.0f, 1.8f, 0.9f);

        g.setFont(fonts.condensedBold(8.8f));
        g.setColour(s.accent.brighter(0.30f));
        g.drawText(s.title,
                   juce::Rectangle<float>(s.bounds.getX() + 7.0f, s.bounds.getY() + 3.5f,
                                          s.bounds.getWidth() - 14.0f, 10.5f),
                   juce::Justification::centredLeft, true);
    }

    g.setColour(juce::Colour(0xff262d37));
    g.fillRect(0.0f, b.getHeight() - 1.0f, b.getWidth(), 1.0f);
}

// ============================================================================
// K3AdditiveDeck
// ============================================================================
K3AdditiveDeck::DrawbarCanvas::DrawbarCanvas(k3_plugin::OpenAMK3Processor& proc)
    : proc_(proc)
{
    setTitle("128-Harmonic Additive Drawbars");
    setWantsKeyboardFocus(false);
}

void K3AdditiveDeck::DrawbarCanvas::setHighBank(bool highBank) noexcept {
    if (highBank_ != highBank) {
        highBank_ = highBank;
        repaint();
    }
}

void K3AdditiveDeck::DrawbarCanvas::setHarmonics(const k3::AdditiveHarmonics& h) noexcept {
    if (harmonics_ != h && !dragging_) {
        harmonics_ = h;
        repaint();
    }
}

juce::String K3AdditiveDeck::DrawbarCanvas::getTooltip() {
    if (hoveredBar_ >= 0 && hoveredBar_ < 64) {
        const int harmIdx = (highBank_ ? 64 : 0) + hoveredBar_;
        const int lv = harmonics_[static_cast<size_t>(harmIdx)];
        return "User Additive Harmonic #" + juce::String(harmIdx + 1)
             + " - Level " + juce::String(lv) + "/31 (Drag to draw spectrum; Right-click to zero partial)";
    }
    return "User Additive Wave #32 Drawbars: Drag across bars to sculpt harmonics H1..H128 (0..31); Right-click to zero.";
}

int K3AdditiveDeck::DrawbarCanvas::barIndexAtX(float x) const noexcept {
    const float padX = 6.0f;
    const float usableW = std::max(64.0f, float(getWidth()) - padX * 2.0f);
    const int idx = static_cast<int>(((x - padX) / usableW) * 64.0f);
    return std::clamp(idx, 0, 63);
}

uint8_t K3AdditiveDeck::DrawbarCanvas::levelAtY(float y) const noexcept {
    const float topPad = 8.0f;
    const float botPad = 18.0f;
    const float h = std::max(20.0f, float(getHeight()) - topPad - botPad);
    const float norm = std::clamp(1.0f - ((y - topPad) / h), 0.0f, 1.0f);
    return static_cast<uint8_t>(std::clamp<int>(static_cast<int>(std::lround(norm * 31.0f)), 0, 31));
}

void K3AdditiveDeck::DrawbarCanvas::applyPoint(juce::Point<float> pt, bool zeroOut) {
    const int bar = barIndexAtX(pt.x);
    const int harmIdx = (highBank_ ? 64 : 0) + bar;
    const uint8_t lv = zeroOut ? 0u : levelAtY(pt.y);
    harmonics_[static_cast<size_t>(harmIdx)] = lv;
    proc_.setAdditiveHarmonic(harmIdx, lv, false);
    hoveredBar_ = bar;
    repaint();
}

void K3AdditiveDeck::DrawbarCanvas::mouseMove(const juce::MouseEvent& e) {
    const int next = barIndexAtX(e.position.x);
    if (next != hoveredBar_) {
        hoveredBar_ = next;
        repaint();
    }
}

void K3AdditiveDeck::DrawbarCanvas::mouseExit(const juce::MouseEvent&) {
    if (hoveredBar_ != -1) {
        hoveredBar_ = -1;
        repaint();
    }
}

void K3AdditiveDeck::DrawbarCanvas::mouseDown(const juce::MouseEvent& e) {
    dragging_ = true;
    rightZeroDrag_ = e.mods.isPopupMenu() || e.mods.isAltDown();
    applyPoint(e.position, rightZeroDrag_);
}

void K3AdditiveDeck::DrawbarCanvas::mouseDrag(const juce::MouseEvent& e) {
    if (dragging_)
        applyPoint(e.position, rightZeroDrag_);
}

void K3AdditiveDeck::DrawbarCanvas::mouseUp(const juce::MouseEvent&) {
    if (dragging_) {
        dragging_ = false;
        proc_.pushUndoSnapshot("additive_draw");
    }
}

void K3AdditiveDeck::DrawbarCanvas::paint(juce::Graphics& g) {
    const auto b = getLocalBounds().toFloat();
    const auto& fonts = K3Fonts::instance();

    g.setColour(juce::Colour(0xff0a0d12));
    g.fillRoundedRectangle(b, 4.0f);
    g.setColour(juce::Colour(0xff26303c));
    g.drawRoundedRectangle(b.reduced(0.5f), 4.0f, 1.0f);

    const float padX = 6.0f;
    const float topY = 8.0f;
    const float botPad = 18.0f;
    const float barAreaH = b.getHeight() - topY - botPad;
    const float usableW = b.getWidth() - padX * 2.0f;
    const float colW = usableW / 64.0f;

    // Horizontal level guide lines (8, 16, 24, 31)
    g.setColour(juce::Colour(0xff16212b));
    for (int lv : {8, 16, 24, 31}) {
        const float gy = topY + (1.0f - float(lv) / 31.0f) * barAreaH;
        g.drawHorizontalLine(static_cast<int>(gy), padX, b.getRight() - padX);
    }

    const int baseHarm = highBank_ ? 64 : 0;
    g.setFont(fonts.mono(8.0f));

    for (int i = 0; i < 64; ++i) {
        const int hNum = baseHarm + i + 1;
        const uint8_t lv = harmonics_[static_cast<size_t>(hNum - 1)];
        const float x = padX + float(i) * colW;
        const juce::Rectangle<float> slot(x + 1.1f, topY, std::max(2.0f, colW - 2.2f), barAreaH);

        const bool isOctave = (hNum & (hNum - 1)) == 0; // 1, 2, 4, 8, 16, 32, 64, 128
        const bool isOdd = (hNum & 1) != 0;

        g.setColour(hoveredBar_ == i ? juce::Colour(0xff1c2530) : juce::Colour(0xff11161e));
        g.fillRoundedRectangle(slot, 1.2f);

        if (lv > 0u) {
            const float fillH = (float(lv) / 31.0f) * barAreaH;
            const juce::Rectangle<float> bar(slot.getX(), slot.getBottom() - fillH, slot.getWidth(), fillH);
            const juce::Colour barCol = isOctave ? juce::Colour(0xfff5a43b)
                                      : (isOdd   ? juce::Colour(0xff28e8d5)
                                                 : juce::Colour(0xff3498e6));
            juce::ColourGradient grad(barCol.brighter(0.18f), bar.getX(), bar.getY(),
                                      barCol.darker(0.35f), bar.getX(), bar.getBottom(), false);
            g.setGradientFill(grad);
            g.fillRoundedRectangle(bar, 1.2f);
        }

        if (hNum == 1 || isOctave || (hNum % 8 == 0)) {
            g.setColour(isOctave ? juce::Colour(0xfff5b963) : juce::Colour(0xff7f8d9c));
            g.drawText(juce::String(hNum),
                       juce::Rectangle<float>(x - 6.0f, b.getBottom() - 15.0f, colW + 12.0f, 12.0f),
                       juce::Justification::centred, false);
        }
    }
}

K3AdditiveDeck::WavePreviewBox::WavePreviewBox() {
    setTitle("Reconstructed Additive Single-Cycle Waveform");
    setTooltip("Live single-cycle DFT reconstruction of User Additive Wave #32 across all 128 harmonics.");
    setWantsKeyboardFocus(false);
}

void K3AdditiveDeck::WavePreviewBox::update(const std::array<float, 128>& wave,
                                            const k3::AdditiveHarmonics& harms)
{
    int count = 0;
    for (uint8_t lv : harms) {
        if (lv > 0u)
            ++count;
    }
    if (wave_ != wave || activePartials_ != count) {
        wave_ = wave;
        activePartials_ = count;
        repaint();
    }
}

void K3AdditiveDeck::WavePreviewBox::paint(juce::Graphics& g) {
    const auto b = getLocalBounds().toFloat();
    const auto& fonts = K3Fonts::instance();

    g.setColour(juce::Colour(0xff090c11));
    g.fillRoundedRectangle(b, 4.0f);
    g.setColour(juce::Colour(0xff26313d));
    g.drawRoundedRectangle(b.reduced(0.5f), 4.0f, 1.0f);

    const auto area = b.reduced(8.0f);
    g.setColour(juce::Colour(0xff16262c));
    g.drawHorizontalLine(static_cast<int>(area.getCentreY()), area.getX(), area.getRight());
    g.drawVerticalLine(static_cast<int>(area.getCentreX()), area.getY() + 14.0f, area.getBottom() - 4.0f);

    g.setFont(fonts.condensedBold(9.2f));
    g.setColour(juce::Colour(0xff9eb0c2));
    g.drawText("WAVE #32 SINGLE CYCLE",
               juce::Rectangle<float>(area.getX(), area.getY(), area.getWidth() * 0.65f, 12.0f),
               juce::Justification::centredLeft, false);
    g.setFont(fonts.mono(8.5f));
    g.setColour(juce::Colour(0xfff5a43b));
    g.drawText(juce::String(activePartials_) + " HARM",
               juce::Rectangle<float>(area.getRight() - 62.0f, area.getY(), 62.0f, 12.0f),
               juce::Justification::centredRight, false);

    const juce::Rectangle<float> plot(area.getX(), area.getY() + 16.0f, area.getWidth(), area.getHeight() - 20.0f);
    juce::Path p;
    for (int i = 0; i < 128; ++i) {
        const float x = plot.getX() + (float(i) / 127.0f) * plot.getWidth();
        const float y = plot.getCentreY() - std::clamp(wave_[static_cast<size_t>(i)], -1.0f, 1.0f) * (plot.getHeight() * 0.44f);
        if (i == 0) p.startNewSubPath(x, y); else p.lineTo(x, y);
    }

    g.setColour(juce::Colour(0xfff5a43b).withAlpha(0.24f));
    g.strokePath(p, juce::PathStrokeType(3.4f));
    g.setColour(juce::Colour(0xffffbe5c));
    g.strokePath(p, juce::PathStrokeType(1.6f));
}

K3AdditiveDeck::K3AdditiveDeck(k3_plugin::OpenAMK3Processor& processor)
    : proc_(processor),
      drawbars_(processor)
{
    setLookAndFeel(&deckLaf_);

    auto setupBtn = [this](GuardedButton& b, const char* title, const char* tip, juce::Colour onCol) {
        b.setTitle(title);
        b.setTooltip(tip);
        b.setWantsKeyboardFocus(false);
        b.setColour(juce::TextButton::buttonColourId, juce::Colour(0xff232933));
        b.setColour(juce::TextButton::buttonOnColourId, onCol);
        b.setColour(juce::TextButton::textColourOffId, juce::Colour(0xffdce3ec));
        b.setColour(juce::TextButton::textColourOnId, juce::Colour(0xff0d1218));
        addAndMakeVisible(b);
    };

    const juce::Colour teal(0xff24c6c9);
    const juce::Colour amber(0xfff09b36);

    setupBtn(bankLowBtn_,  "Low Harmonics 1..64",   "Edit lower 64 harmonics (H1..H64)", teal);
    setupBtn(bankHighBtn_, "High Harmonics 65..128","Edit upper 64 harmonics (H65..H128)", teal);
    bankLowBtn_.setToggleState(true, juce::dontSendNotification);
    bankLowBtn_.onClick = [this]() {
        drawbars_.setHighBank(false);
        bankLowBtn_.setToggleState(true, juce::dontSendNotification);
        bankHighBtn_.setToggleState(false, juce::dontSendNotification);
    };
    bankHighBtn_.onClick = [this]() {
        drawbars_.setHighBank(true);
        bankLowBtn_.setToggleState(false, juce::dontSendNotification);
        bankHighBtn_.setToggleState(true, juce::dontSendNotification);
    };

    setupBtn(sawBtn_,   "Sawtooth Spectrum",      "Fill Additive Wave #32 with a bright Sawtooth harmonic series", amber);
    setupBtn(sqrBtn_,   "Square Spectrum",        "Fill Additive Wave #32 with odd-harmonic Square partials", amber);
    setupBtn(bellBtn_,  "Digital Bell Spectrum",  "Fill Additive Wave #32 with inharmonic metallic Bell partials", amber);
    setupBtn(vocalBtn_, "Vocal Formant Spectrum", "Fill Additive Wave #32 with 3-formant Vocal choir partials", amber);
    setupBtn(organBtn_, "Drawbar Organ Spectrum", "Fill Additive Wave #32 with classic 9-drawbar Organ harmonics", amber);
    setupBtn(metalBtn_, "Metallic Spectrum",      "Fill Additive Wave #32 with high-clang Metallic partials", amber);
    setupBtn(clearBtn_, "Clear Harmonics",        "Reset Additive Wave #32 to fundamental sine (H1=31)", amber);

    sawBtn_.onClick   = [this]() { proc_.applyAdditivePreset(k3::AdditivePreset::Saw); };
    sqrBtn_.onClick   = [this]() { proc_.applyAdditivePreset(k3::AdditivePreset::Square); };
    bellBtn_.onClick  = [this]() { proc_.applyAdditivePreset(k3::AdditivePreset::Bell); };
    vocalBtn_.onClick = [this]() { proc_.applyAdditivePreset(k3::AdditivePreset::VocalFormant); };
    organBtn_.onClick = [this]() { proc_.applyAdditivePreset(k3::AdditivePreset::Organ); };
    metalBtn_.onClick = [this]() { proc_.applyAdditivePreset(k3::AdditivePreset::Metallic); };
    clearBtn_.onClick = [this]() { proc_.applyAdditivePreset(k3::AdditivePreset::Clear); };

    setupBtn(useOsc1Btn_, "Assign Wave 32 to OSC 1", "Set OSC 1 Waveform to 32 (User Additive Wave)", teal);
    setupBtn(useOsc2Btn_, "Assign Wave 32 to OSC 2", "Set OSC 2 Waveform to 32 (User Additive Wave)", teal);
    useOsc1Btn_.onClick = [this]() { assignWave32ToOsc("osc1_wave"); };
    useOsc2Btn_.onClick = [this]() { assignWave32ToOsc("osc2_wave"); };

    addAndMakeVisible(drawbars_);
    addAndMakeVisible(previewBox_);
}

K3AdditiveDeck::~K3AdditiveDeck() {
    setLookAndFeel(nullptr);
}

void K3AdditiveDeck::assignWave32ToOsc(const char* oscParamId) {
    if (proc_.midiCc().isLocked(oscParamId))
        return;
    if (auto* p = proc_.apvts().getParameter(oscParamId)) {
        p->beginChangeGesture();
        p->setValueNotifyingHost(std::clamp(p->convertTo0to1(32.0f), 0.0f, 1.0f));
        p->endChangeGesture();
        proc_.pushUndoSnapshot(oscParamId);
    }
}

void K3AdditiveDeck::updateFromSnapshot(const k3_plugin::UiSnapshot& snap) {
    drawbars_.setHarmonics(snap.harmonics);
    previewBox_.update(snap.additiveWavePreview, snap.harmonics);
    useOsc1Btn_.setToggleState(snap.patch.osc1Wave == 32, juce::dontSendNotification);
    useOsc2Btn_.setToggleState(snap.patch.osc2Wave == 32, juce::dontSendNotification);
}

void K3AdditiveDeck::resized() {
    bankLowBtn_.setBounds(336,  7, 94,  22);
    bankHighBtn_.setBounds(434, 7, 102, 22);

    sawBtn_.setBounds(548,   7, 50, 22);
    sqrBtn_.setBounds(602,   7, 62, 22);
    bellBtn_.setBounds(668,  7, 50, 22);
    vocalBtn_.setBounds(722, 7, 56, 22);
    organBtn_.setBounds(782, 7, 56, 22);
    metalBtn_.setBounds(842, 7, 56, 22);
    clearBtn_.setBounds(902, 7, 54, 22);

    useOsc1Btn_.setBounds(968,  7, 94, 22);
    useOsc2Btn_.setBounds(1066, 7, 98, 22);

    drawbars_.setBounds(14, 35, 926, 138);
    previewBox_.setBounds(948, 35, 218, 138);
}

void K3AdditiveDeck::paint(juce::Graphics& g) {
    const auto b = getLocalBounds().toFloat();
    const auto& fonts = K3Fonts::instance();

    juce::ColourGradient bg(juce::Colour(0xff13171e), 0.0f, 0.0f,
                            juce::Colour(0xff0e1117), 0.0f, b.getHeight(), false);
    g.setGradientFill(bg);
    g.fillRect(b);

    g.setColour(juce::Colour(0xfff09b36));
    g.fillRect(14.0f, 2.0f, 310.0f, 1.8f);

    g.setFont(fonts.condensedBold(11.5f));
    g.setColour(juce::Colour(0xfff5c176));
    g.drawText("USER ADDITIVE WAVE #32 / 128-HARMONIC DFT DRAWBARS",
               juce::Rectangle<float>(14.0f, 7.0f, 316.0f, 22.0f),
               juce::Justification::centredLeft, false);

    g.setColour(juce::Colour(0xff262e38));
    g.fillRect(0.0f, b.getHeight() - 1.0f, b.getWidth(), 1.0f);
}

} // namespace k3_ui
