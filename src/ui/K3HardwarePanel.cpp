// SPDX-License-Identifier: MPL-2.0
#include "ui/K3HardwarePanel.h"
#include "plugin/K3Params.h"

#include <algorithm>
#include <cmath>

namespace k3_ui {

namespace {

constexpr const char* kBankLabels[5] = {"BANK A", "BANK B", "BANK C", "BANK D", "BANK E"};
constexpr const char* kGroupLabels[7] = {"OSC 1", "OSC 2", "MIX", "VCF", "VCA", "LFO", "CHORUS"};
constexpr const char* kGroupTips[7] = {
    "Jump to OSC 1 parameters (01 Wave, 02 Range, 03 Portamento)",
    "Jump to OSC 2 parameters (07 Wave, 08 Coarse, 09 Fine)",
    "Jump to Mix & Pitch parameters (04 Balance, 06 Auto-Bend, 05 Bend Range)",
    "Jump to SSM2044 VCF & HPF parameters (10 Cutoff .. 18 Release)",
    "Jump to BA6110 VCA parameters (19 Level .. 24 Release)",
    "Jump to LFO & Touch parameters (25 Shape .. 38 Key Scaling)",
    "Jump to Stereo MN3009 BBD Chorus mode (39 Chorus)"
};

int groupForParamNum(int pNum) noexcept {
    if (pNum >= 1 && pNum <= 3) return 0;
    if (pNum == 101) return 0;
    if (pNum >= 7 && pNum <= 9) return 1;
    if ((pNum >= 4 && pNum <= 6) || pNum == 102) return 2;
    if (pNum >= 10 && pNum <= 18) return 3;
    if (pNum >= 19 && pNum <= 24) return 4;
    if (pNum >= 25 && pNum <= 38) return 5;
    if (pNum == 39) return 6;
    return 3;
}

} // namespace

// ============================================================================
// K3AlphaDial
// ============================================================================
K3AlphaDial::K3AlphaDial() {
    setTitle("K3 Alpha Dial");
    setTooltip("Alpha Data Dial: Drag vertically or use scroll wheel to edit the active K3 parameter; double-click to reset to default; right-click for CC / Lock / Value.");
    setWantsKeyboardFocus(false);
}

void K3AlphaDial::setAngleRadians(float angleRad) noexcept {
    if (std::abs(angleRad_ - angleRad) > 0.005f) {
        angleRad_ = angleRad;
        repaint();
    }
}

void K3AlphaDial::paint(juce::Graphics& g) {
    const auto b = getLocalBounds().toFloat();
    const float rad = std::min(b.getWidth(), b.getHeight()) * 0.44f;
    const float cx = b.getCentreX();
    const float cy = b.getCentreY() + 2.0f;

    // Outer encoder tick ring
    for (int i = 0; i < 24; ++i) {
        const float a = float(i) * (juce::MathConstants<float>::twoPi / 24.0f);
        const float r0 = rad + 3.5f;
        const float r1 = rad + ((i % 3 == 0) ? 7.0f : 5.2f);
        g.setColour((i % 6 == 0) ? juce::Colour(0xff24c6c9).withAlpha(0.85f)
                                 : juce::Colour(0xff7f8a96).withAlpha(0.45f));
        g.drawLine(cx + std::cos(a) * r0, cy + std::sin(a) * r0,
                   cx + std::cos(a) * r1, cy + std::sin(a) * r1, 1.1f);
    }

    // Cast shadow
    const juce::Rectangle<float> disc(cx - rad, cy - rad, rad * 2.0f, rad * 2.0f);
    g.setColour(juce::Colour(0x99000000));
    g.fillEllipse(disc.translated(1.8f, 3.2f));

    // Knurled dark outer skirt
    g.setColour(juce::Colour(0xff14171c));
    g.fillEllipse(disc);
    g.setColour(juce::Colour(0xff3b424d));
    g.drawEllipse(disc.reduced(0.8f), 1.3f);

    // Spun brushed-aluminum top platter
    const auto face = disc.reduced(4.5f);
    juce::ColourGradient alum(juce::Colour(0xff6b737f), face.getX(), face.getY(),
                              juce::Colour(0xff292e36), face.getRight(), face.getBottom(), false);
    alum.addColour(0.45, juce::Colour(0xff4a515c));
    alum.addColour(0.55, juce::Colour(0xff5b6370));
    g.setGradientFill(alum);
    g.fillEllipse(face);

    // Concentric machined lathe rings
    for (float f = 0.28f; f < 0.92f; f += 0.16f) {
        g.setColour(juce::Colours::white.withAlpha(0.05f));
        g.drawEllipse(face.reduced(face.getWidth() * (1.0f - f) * 0.5f), 0.7f);
    }
    g.setColour(juce::Colours::white.withAlpha(0.22f));
    g.drawEllipse(face.reduced(0.6f), 0.9f);

    // Recessed finger dimple rotating with parameter changes
    const float dimpleOrbit = rad * 0.54f;
    const float dx = cx + std::cos(angleRad_) * dimpleOrbit;
    const float dy = cy + std::sin(angleRad_) * dimpleOrbit;
    const float dr = rad * 0.22f;
    const juce::Rectangle<float> dimple(dx - dr, dy - dr, dr * 2.0f, dr * 2.0f);
    juce::ColourGradient dg(juce::Colour(0xff14171c), dimple.getX(), dimple.getY(),
                            juce::Colour(0xff3f4652), dimple.getRight(), dimple.getBottom(), false);
    g.setGradientFill(dg);
    g.fillEllipse(dimple);
    g.setColour(juce::Colour(0xff24c6c9).withAlpha(0.55f));
    g.drawEllipse(dimple.reduced(0.5f), 0.9f);
}

void K3AlphaDial::mouseDown(const juce::MouseEvent& e) {
    menuGesture_ = e.mods.isPopupMenu() || e.mods.isAltDown();
    if (menuGesture_) {
        if (onContextMenu)
            onContextMenu(e);
        return;
    }
    if (!e.mods.isLeftButtonDown())
        return;
    dragging_ = true;
    lastDragY_ = e.position.y;
    dragAccumPx_ = 0.0f;
}

void K3AlphaDial::mouseDrag(const juce::MouseEvent& e) {
    if (menuGesture_ || !dragging_ || (e.mods.isRightButtonDown() && !e.mods.isLeftButtonDown()))
        return;
    const float dy = lastDragY_ - e.position.y;
    lastDragY_ = e.position.y;
    const float stepPx = e.mods.isShiftDown() ? 14.0f : 5.5f;
    dragAccumPx_ += dy;
    const int steps = static_cast<int>(dragAccumPx_ / stepPx);
    if (steps != 0) {
        dragAccumPx_ -= float(steps) * stepPx;
        angleRad_ += float(steps) * 0.22f;
        if (onStep)
            onStep(steps);
        repaint();
    }
}

void K3AlphaDial::mouseUp(const juce::MouseEvent& e) {
    if (e.mods.isRightButtonDown() && !e.mods.isLeftButtonDown())
        return;
    dragging_ = false;
    menuGesture_ = false;
}

void K3AlphaDial::mouseDoubleClick(const juce::MouseEvent& e) {
    if (e.mods.isPopupMenu() || e.mods.isAltDown())
        return;
    if (onDoubleClickReset)
        onDoubleClickReset();
}

void K3AlphaDial::mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails& wheel) {
    if (!scrollEnabled_ || std::abs(wheel.deltaY) < 1e-4f)
        return;
    const int step = (wheel.deltaY > 0.0f) ? 1 : -1;
    angleRad_ += float(step) * 0.22f;
    if (onStep)
        onStep(step);
    repaint();
}

// ============================================================================
// K3HardwarePanel::HardwareLaf
// ============================================================================
void K3HardwarePanel::HardwareLaf::drawButtonBackground(juce::Graphics& g,
                                                        juce::Button& b,
                                                        const juce::Colour&,
                                                        bool hover,
                                                        bool down)
{
    const auto r = b.getLocalBounds().toFloat().reduced(0.8f);
    const bool lit = b.getToggleState();
    const juce::Colour accent = b.findColour(juce::TextButton::buttonOnColourId);

    // Recessed membrane bezel well
    g.setColour(juce::Colour(0xff0d0f13));
    g.fillRoundedRectangle(r, 3.0f);

    const auto pad = down ? r.reduced(1.4f).translated(0.0f, 0.7f) : r.reduced(1.4f);
    juce::Colour topC = lit ? accent.brighter(0.08f) : juce::Colour(0xff303640);
    juce::Colour botC = lit ? accent.darker(0.32f)   : juce::Colour(0xff21262e);
    if (hover) {
        topC = topC.brighter(0.10f);
        botC = botC.brighter(0.08f);
    }
    juce::ColourGradient grad(topC, pad.getX(), pad.getY(), botC, pad.getX(), pad.getBottom(), false);
    g.setGradientFill(grad);
    g.fillRoundedRectangle(pad, 2.2f);

    // Top specular bevel + bottom K3 color stripe
    g.setColour(juce::Colours::white.withAlpha(lit ? 0.30f : 0.14f));
    g.drawRoundedRectangle(pad.reduced(0.4f), 2.0f, 0.8f);

    // Embedded top LED bar on membrane pads
    const juce::Rectangle<float> ledBar(pad.getCentreX() - 7.0f, pad.getY() + 2.4f, 14.0f, 2.4f);
    g.setColour(lit ? juce::Colour(0xffffe9d6) : accent.withAlpha(0.32f));
    g.fillRoundedRectangle(ledBar, 1.0f);
}

juce::Font K3HardwarePanel::HardwareLaf::getTextButtonFont(juce::TextButton&, int buttonHeight) {
    return K3Fonts::instance().condensedBold(std::clamp(float(buttonHeight) * 0.44f, 9.5f, 12.0f));
}

void K3HardwarePanel::HardwareLaf::drawLinearSlider(juce::Graphics& g,
                                                    int x, int y, int w, int h,
                                                    float sliderPos,
                                                    float /*minSliderPos*/,
                                                    float /*maxSliderPos*/,
                                                    juce::Slider::SliderStyle,
                                                    juce::Slider& slider)
{
    const float cy = float(y) + float(h) * 0.5f;
    const float x0 = float(x) + 6.0f;
    const float x1 = float(x + w) - 6.0f;
    const juce::Rectangle<float> slot(x0, cy - 2.5f, std::max(10.0f, x1 - x0), 5.0f);

    for (int i = 0; i <= 8; ++i) {
        const float tx = slot.getX() + (float(i) / 8.0f) * slot.getWidth();
        g.setColour(juce::Colour(0xff8a95a3).withAlpha((i % 4 == 0) ? 0.65f : 0.32f));
        g.fillRect(tx - 0.4f, slot.getY() - 4.0f, 0.8f, 2.8f);
    }

    g.setColour(juce::Colour(0xff0b0d11));
    g.fillRoundedRectangle(slot, 1.8f);

    const float fillW = std::clamp(sliderPos - slot.getX(), 0.0f, slot.getWidth());
    g.setColour(juce::Colour(0xff24c6c9).withAlpha(0.80f));
    g.fillRoundedRectangle(slot.getX() + 0.5f, slot.getY() + 1.0f, fillW, slot.getHeight() - 2.0f, 1.2f);

    // Molded 1986 K3 fader cap with cyan center line
    const float capW = 13.0f;
    const float capH = std::min(18.0f, float(h) - 2.0f);
    const float cx = std::clamp(sliderPos, slot.getX(), slot.getRight());
    const juce::Rectangle<float> cap(cx - capW * 0.5f, cy - capH * 0.5f, capW, capH);
    g.setColour(juce::Colour(0x88000000));
    g.fillRoundedRectangle(cap.translated(1.0f, 1.8f), 1.8f);
    juce::ColourGradient cg(juce::Colour(slider.isMouseOverOrDragging() ? 0xff525a66 : 0xff424954),
                            cap.getX(), cap.getY(),
                            juce::Colour(0xff20242b), cap.getX(), cap.getBottom(), false);
    g.setGradientFill(cg);
    g.fillRoundedRectangle(cap, 1.6f);
    g.setColour(juce::Colour(0xff24c6c9));
    g.fillRect(cap.getCentreX() - 0.9f, cap.getY() + 2.0f, 1.8f, cap.getHeight() - 4.0f);
}

// ============================================================================
// K3HardwarePanel
// ============================================================================
namespace {
suite::AnalogUnisonStrip::Theme makeK3UnisonTheme() {
    suite::AnalogUnisonStrip::Theme t;
    t.layout = suite::AnalogUnisonStrip::LayoutKind::WideStrip;
    t.controlKind = suite::AnalogUnisonStrip::ControlKind::HorizontalFader;
    t.wellTop = juce::Colour(0xff1a1e24);
    t.wellBot = juce::Colour(0xff13161b);
    t.wellBorder = juce::Colour(0x447d8c9d);
    t.ruleCol = juce::Colour(0xff24c6c9);
    t.headerInk = juce::Colour(0xffe1e7ee);
    t.labelInk = juce::Colour(0xffaab4c0);
    t.valueInk = juce::Colour(0xff7ef4ea);
    t.btnOnTop = juce::Colour(0xffe87f24);
    t.btnOnBot = juce::Colour(0xffb55912);
    t.analogOnTop = juce::Colour(0xff22b8bd);
    t.analogOnBot = juce::Colour(0xff167f85);
    t.trackFill = juce::Colour(0xff24c6c9);
    t.capAccent = juce::Colour(0xfff09b36);
    return t;
}
} // namespace

K3HardwarePanel::K3HardwarePanel(k3_plugin::OpenAMK3Processor& processor)
    : proc_(processor),
      unisonStrip_(processor.apvts(), makeK3UnisonTheme())
{
    setLookAndFeel(&hwLaf_);

    ledDisplay_.onToneClicked = [this]() {
        if (onOpenPatchBrowser)
            onOpenPatchBrowser();
    };
    ledDisplay_.onParamWheel = [this](int delta) { proc_.stepActiveParamValue(delta); };
    addAndMakeVisible(ledDisplay_);

    // Panel Master Volume & Stereo Chorus horizontal sliders
    auto setupFader = [this](GuardedSlider& s, const char* title, const char* tip, const char* paramId) {
        s.setSliderStyle(juce::Slider::LinearHorizontal);
        s.setTextBoxStyle(juce::Slider::NoTextBox, true, 0, 0);
        s.setTitle(title);
        s.setTooltip(tip);
        s.setWantsKeyboardFocus(false);
        s.onContextMenu = [this, &s, paramId](const juce::MouseEvent&) {
            if (onParamContextMenu)
                onParamContextMenu(paramId, s);
        };
        s.isLocked = [this, paramId]() { return proc_.midiCc().isLocked(paramId); };
        s.onResetDefault = [this, paramId]() {
            if (!proc_.midiCc().isLocked(paramId)) {
                proc_.midiCc().resetParamToDefault(paramId);
                proc_.pushUndoSnapshot(paramId);
            }
        };
        addAndMakeVisible(s);
    };
    setupFader(panelVolSlider_, "Panel Volume",
               "Front-Panel Volume Fader (double-click to reset; right-click for CC / Lock / Value)",
               k3_params::kMasterVolId);
    setupFader(panelChorusSlider_, "Stereo BBD Chorus",
               "MN3009 Stereo BBD Chorus / Ensemble Selector (0=Off, 1..7=Chorus 1..7; right-click for CC / Lock / Value)",
               "chorus");

    volAttach_ = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        proc_.apvts(), k3_params::kMasterVolId, panelVolSlider_);
    chorusAttach_ = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        proc_.apvts(), "chorus", panelChorusSlider_);

    auto stylePad = [this](GuardedButton& b, const juce::String& title, const juce::String& tip, juce::Colour onCol) {
        b.setTitle(title);
        b.setTooltip(tip);
        b.setWantsKeyboardFocus(false);
        b.setColour(juce::TextButton::buttonOnColourId, onCol);
        b.setColour(juce::TextButton::textColourOffId, juce::Colour(0xffdce3ec));
        b.setColour(juce::TextButton::textColourOnId, juce::Colour(0xffffffff));
        addAndMakeVisible(b);
    };

    const juce::Colour tealOn(0xff1daab0);
    const juce::Colour amberOn(0xffd97824);
    const juce::Colour crimsonOn(0xffcc3d33);

    stylePad(internalBtn_, "Internal Memory", "Select 50-Tone Internal Memory Bank", tealOn);
    internalBtn_.onClick = [this]() { proc_.setCartridgeSelected(false); };

    stylePad(cartBtn_, "Cartridge Memory", "Select 50-Tone External Cartridge Bank", amberOn);
    cartBtn_.onClick = [this]() { proc_.setCartridgeSelected(true); };

    stylePad(portaBtn_, "Portamento On", "Toggle Portamento pitch glide (right-click for CC / Lock / Value)", tealOn);
    portaBtn_.onClick = [this]() {
        if (proc_.midiCc().isLocked("porta_on"))
            return;
        if (auto* p = proc_.apvts().getParameter("porta_on")) {
            p->beginChangeGesture();
            p->setValueNotifyingHost(p->getValue() < 0.5f ? 1.0f : 0.0f);
            p->endChangeGesture();
            proc_.pushUndoSnapshot("porta_on");
        }
    };
    portaBtn_.onContextMenu = [this](const juce::MouseEvent&) {
        if (onParamContextMenu)
            onParamContextMenu("porta_on", portaBtn_);
    };

    stylePad(soloBtn_, "Solo Mono Mode", "Toggle Solo Monophonic vs 24-Voice Polyphonic mode (right-click for CC / Lock / Value)", amberOn);
    soloBtn_.onClick = [this]() {
        if (proc_.midiCc().isLocked("mono_mode"))
            return;
        if (auto* p = proc_.apvts().getParameter("mono_mode")) {
            p->beginChangeGesture();
            p->setValueNotifyingHost(p->getValue() < 0.5f ? 1.0f : 0.0f);
            p->endChangeGesture();
            proc_.pushUndoSnapshot("mono_mode");
        }
    };
    soloBtn_.onContextMenu = [this](const juce::MouseEvent&) {
        if (onParamContextMenu)
            onParamContextMenu("mono_mode", soloBtn_);
    };

    stylePad(writeBtn_, "Write Tone", "Save current edited Tone into User Bank", crimsonOn);
    writeBtn_.onClick = [this]() {
        if (onWritePatchRequested)
            onWritePatchRequested();
    };

    // Analog Unison hardware strip (implements TooltipClient::getTooltip per sub-item)
    unisonStrip_.fontProvider = [](float h, bool mono) {
        return mono ? K3Fonts::instance().mono(h) : K3Fonts::instance().condensedBold(h);
    };
    unisonStrip_.onUndoCheckpoint = [this](const char* tag) { proc_.pushUndoSnapshot(tag); };
    unisonStrip_.onParamContextMenu = [this](const juce::String& pid, juce::Component& anchor, const juce::MouseEvent&) {
        if (onParamContextMenu)
            onParamContextMenu(pid, anchor);
    };
    unisonStrip_.onParamGroupMenu = [this](const std::vector<juce::String>& pids) {
        if (onParamGroupContextMenu)
            onParamGroupContextMenu(pids, unisonStrip_);
    };
    addAndMakeVisible(unisonStrip_);

    // BANK A..E (5 banks x 10 tones = 50 tones)
    for (int bi = 0; bi < 5; ++bi) {
        auto& btn = bankBtns_[static_cast<size_t>(bi)];
        btn.setButtonText(kBankLabels[bi]);
        stylePad(btn, kBankLabels[bi],
                 juce::String("Select Tone Group ") + kBankLabels[bi]
                 + " (Tones " + juce::String(bi * 10 + 1) + ".." + juce::String(bi * 10 + 10) + ")",
                 tealOn);
        btn.onClick = [this, bi]() {
            proc_.selectHardwareBankTone(bi, activeTone0to9_);
            proc_.pushUndoSnapshot("bank_pad");
        };
    }

    // TONE 1..10
    for (int ti = 0; ti < 10; ++ti) {
        auto& btn = toneBtns_[static_cast<size_t>(ti)];
        const juce::String numTxt = juce::String(ti + 1);
        btn.setButtonText("TONE " + numTxt);
        stylePad(btn, "Tone " + numTxt,
                 "Recall Tone " + numTxt + " in active Bank A..E",
                 amberOn);
        btn.onClick = [this, ti]() {
            proc_.selectHardwareBankTone(activeBank0to4_, ti);
            proc_.pushUndoSnapshot("tone_pad");
        };
    }

    // PARAM SELECT quick-jump section tiles
    for (int gi = 0; gi < 7; ++gi) {
        auto& btn = groupBtns_[static_cast<size_t>(gi)];
        btn.setButtonText(kGroupLabels[gi]);
        stylePad(btn, juce::String("Param Group ") + kGroupLabels[gi], kGroupTips[gi], tealOn);
        btn.onClick = [this, gi]() { selectParamGroup(gi); };
    }

    stylePad(paramPrevBtn_, "Previous Parameter", "Select previous K3 synthesis parameter (01..39)", tealOn);
    paramPrevBtn_.onClick = [this]() { stepParamCursor(-1); };

    stylePad(paramNextBtn_, "Next Parameter", "Select next K3 synthesis parameter (01..39)", tealOn);
    paramNextBtn_.onClick = [this]() { stepParamCursor(1); };

    stylePad(valDecBtn_, "Decrement Value", "Decrement active K3 parameter value (-1)", amberOn);
    valDecBtn_.onClick = [this]() { proc_.stepActiveParamValue(-1); };

    stylePad(valIncBtn_, "Increment Value", "Increment active K3 parameter value (+1)", amberOn);
    valIncBtn_.onClick = [this]() { proc_.stepActiveParamValue(1); };

    alphaDial_.onStep = [this](int steps) { proc_.stepUiAlphaDial(steps); };
    alphaDial_.onDoubleClickReset = [this]() {
        if (const auto* spec = k3_params::findSpecByK3Num(proc_.activeParamCursor())) {
            if (!proc_.midiCc().isLocked(spec->id))
                proc_.midiCc().resetParamToDefault(spec->id);
        }
    };
    alphaDial_.onContextMenu = [this](const juce::MouseEvent&) {
        if (const auto* spec = k3_params::findSpecByK3Num(proc_.activeParamCursor())) {
            if (onParamContextMenu)
                onParamContextMenu(spec->id, alphaDial_);
        }
    };
    addAndMakeVisible(alphaDial_);
}

K3HardwarePanel::~K3HardwarePanel() {
    setLookAndFeel(nullptr);
}

void K3HardwarePanel::setScrollWheelEnabled(bool enabled) {
    ledDisplay_.setScrollWheelEnabled(enabled);
    panelVolSlider_.setScrollWheelEnabled(enabled);
    panelChorusSlider_.setScrollWheelEnabled(enabled);
    unisonStrip_.setScrollWheelEnabled(enabled);
    alphaDial_.setScrollWheelEnabled(enabled);
}

void K3HardwarePanel::selectParamGroup(int groupIdx) {
    static constexpr int kGroupLists[7][16] = {
        {1, 2, 3, 101, 0},
        {7, 8, 9, 0},
        {4, 6, 5, 102, 0},
        {10, 11, 12, 13, 14, 15, 17, 18, 0},
        {19, 20, 21, 23, 24, 0},
        {25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 0},
        {39, 0}
    };
    const int g = std::clamp(groupIdx, 0, 6);
    const int cur = proc_.activeParamCursor();
    const int* list = kGroupLists[g];

    int nextParam = list[0];
    for (int i = 0; list[i] != 0; ++i) {
        if (list[i] == cur) {
            nextParam = (list[i + 1] != 0) ? list[i + 1] : list[0];
            break;
        }
    }
    proc_.selectActiveParamCursor(nextParam);
}

void K3HardwarePanel::stepParamCursor(int dir) {
    const auto& specs = k3_params::allSpecs();
    if (specs.empty())
        return;
    const int cur = proc_.activeParamCursor();
    int idx = 0;
    for (size_t i = 0u; i < specs.size(); ++i) {
        if (specs[i].k3ParamNum == cur) {
            idx = static_cast<int>(i);
            break;
        }
    }
    const int n = static_cast<int>(specs.size());
    const int nextIdx = ((idx + dir) % n + n) % n;
    proc_.selectActiveParamCursor(specs[static_cast<size_t>(nextIdx)].k3ParamNum);
}

void K3HardwarePanel::updateFromSnapshot(const k3_plugin::UiSnapshot& snap) {
    ledDisplay_.updateFromSnapshot(snap);
    unisonStrip_.syncFromProcessor(proc_.midiCc());
    if (!panelVolSlider_.isMouseButtonDown()
        && std::abs(panelVolSlider_.getValue() - static_cast<double>(snap.panelVolume01)) > 0.002) {
        panelVolSlider_.setValue(static_cast<double>(snap.panelVolume01), juce::dontSendNotification);
    }
    if (!panelChorusSlider_.isMouseButtonDown()
        && std::abs(panelChorusSlider_.getValue() - static_cast<double>(snap.patch.chorus)) > 0.25) {
        panelChorusSlider_.setValue(static_cast<double>(snap.patch.chorus), juce::dontSendNotification);
    }

    const int nextBank = std::clamp(snap.activeSlot0to49 / 10, 0, 4);
    const int nextTone = std::clamp(snap.activeSlot0to49 % 10, 0, 9);
    const int nextGroup = groupForParamNum(snap.activeParamNum);

    if (cartActive_ != snap.cartridgeMode) {
        cartActive_ = snap.cartridgeMode;
    }
    internalBtn_.setToggleState(!snap.cartridgeMode, juce::dontSendNotification);
    cartBtn_.setToggleState(snap.cartridgeMode, juce::dontSendNotification);
    portaBtn_.setToggleState(snap.patch.portaOn, juce::dontSendNotification);
    soloBtn_.setToggleState(snap.patch.monoMode, juce::dontSendNotification);

    for (int bi = 0; bi < 5; ++bi)
        bankBtns_[static_cast<size_t>(bi)].setToggleState(bi == nextBank, juce::dontSendNotification);
    for (int ti = 0; ti < 10; ++ti)
        toneBtns_[static_cast<size_t>(ti)].setToggleState(ti == nextTone, juce::dontSendNotification);
    for (int gi = 0; gi < 7; ++gi)
        groupBtns_[static_cast<size_t>(gi)].setToggleState(gi == nextGroup, juce::dontSendNotification);

    if (const auto* spec = k3_params::findSpecByK3Num(snap.activeParamNum)) {
        const float span = std::max(1.0f, float(spec->maxVal - spec->minVal));
        const float norm = float(snap.activeParamValue - spec->minVal) / span;
        alphaDial_.setAngleRadians(-2.35f + norm * 4.70f);
    }

    bool voicesChanged = false;
    for (size_t i = 0u; i < 6u; ++i) {
        if (std::abs(voiceLevels_[i] - snap.voiceLevels[i]) > 0.02f) {
            voiceLevels_[i] = snap.voiceLevels[i];
            voicesChanged = true;
        }
    }

    const int nextVolPct = juce::roundToInt(std::clamp(snap.panelVolume01, 0.0f, 1.0f) * 100.0f);
    const int nextChorus = std::clamp<int>(snap.patch.chorus, 0, 7);
    const bool faderReadoutChanged = (panelVolPct_ != nextVolPct) || (chorusMode_ != nextChorus);
    panelVolPct_ = nextVolPct;
    chorusMode_ = nextChorus;

    activeBank0to4_ = nextBank;
    activeTone0to9_ = nextTone;
    activeParamNum_ = snap.activeParamNum;
    portaActive_ = snap.patch.portaOn;
    soloActive_ = snap.patch.monoMode;

    if (voicesChanged)
        repaint(270, 8, 120, 42);
    if (faderReadoutChanged)
        repaint(18, 50, 372, 18);
}

void K3HardwarePanel::resized() {
    // Left Section (x = 18..386)
    panelVolSlider_.setBounds(22, 68, 168, 20);
    panelChorusSlider_.setBounds(206, 68, 178, 20);

    internalBtn_.setBounds(22,  104, 68, 28);
    cartBtn_.setBounds(96,      104, 68, 28);
    portaBtn_.setBounds(170,    104, 68, 28);
    soloBtn_.setBounds(244,     104, 68, 28);
    writeBtn_.setBounds(318,    104, 68, 28);

    unisonStrip_.setBounds(18, 146, 368, 80);

    // Center Bezel & 5x10 Tone Matrix (x = 398..804)
    ledDisplay_.setBounds(398, 12, 406, 88);

    for (int bi = 0; bi < 5; ++bi)
        bankBtns_[static_cast<size_t>(bi)].setBounds(402 + bi * 80, 114, 74, 28);
    for (int ti = 0; ti < 5; ++ti)
        toneBtns_[static_cast<size_t>(ti)].setBounds(402 + ti * 80, 152, 74, 28);
    for (int ti = 0; ti < 5; ++ti)
        toneBtns_[static_cast<size_t>(ti + 5)].setBounds(402 + ti * 80, 190, 74, 28);

    // Right Section: PARAM SELECT group tiles + PARAM / VALUE pads + Alpha Dial (x = 820..1162)
    for (int gi = 0; gi < 4; ++gi)
        groupBtns_[static_cast<size_t>(gi)].setBounds(820 + gi * 86, 22, 80, 26);
    groupBtns_[4].setBounds(820,  54, 108, 26);
    groupBtns_[5].setBounds(934,  54, 108, 26);
    groupBtns_[6].setBounds(1048, 54, 110, 26);

    paramPrevBtn_.setBounds(820, 106, 88, 34);
    paramNextBtn_.setBounds(916, 106, 88, 34);
    valDecBtn_.setBounds(820,    158, 88, 40);
    valIncBtn_.setBounds(916,    158, 88, 40);

    alphaDial_.setBounds(1018, 90, 142, 134);
}

void K3HardwarePanel::paint(juce::Graphics& g) {
    const auto b = getLocalBounds().toFloat();
    const auto& fonts = K3Fonts::instance();

    // Brushed charcoal-slate anodized aluminum body
    juce::ColourGradient bodyGrad(juce::Colour(0xff232830), 0.0f, 0.0f,
                                  juce::Colour(0xff171a20), 0.0f, b.getHeight(), false);
    bodyGrad.addColour(0.45, juce::Colour(0xff1d2128));
    g.setGradientFill(bodyGrad);
    g.fillRect(b);

    // Subtle horizontal brushed-metal micro-grain
    for (int y = 2; y < getHeight(); y += 3) {
        g.setColour(((y & 1) == 0) ? juce::Colours::white.withAlpha(0.014f)
                                   : juce::Colours::black.withAlpha(0.05f));
        g.fillRect(10, y, getWidth() - 20, 1);
    }

    // Left & right machined graphite end-cheeks
    g.setColour(juce::Colour(0xff101216));
    g.fillRect(0.0f, 0.0f, 9.0f, b.getHeight());
    g.fillRect(b.getWidth() - 9.0f, 0.0f, 9.0f, b.getHeight());
    g.setColour(juce::Colour(0xff343b46));
    g.drawLine(9.5f, 0.0f, 9.5f, b.getHeight(), 1.0f);
    g.drawLine(b.getWidth() - 9.5f, 0.0f, b.getWidth() - 9.5f, b.getHeight(), 1.0f);

    // Signature 1986 K3 dual teal-cyan & warm amber pin-striping
    g.setColour(juce::Colour(0xff24c6c9));
    g.fillRect(10.0f, 2.0f, b.getWidth() - 20.0f, 1.6f);
    g.setColour(juce::Colour(0xfff09b36));
    g.fillRect(10.0f, 5.0f, b.getWidth() - 20.0f, 1.1f);

    // Vertical section dividers
    g.setColour(juce::Colour(0xff2e3540));
    g.drawLine(392.0f, 12.0f, 392.0f, b.getHeight() - 10.0f, 1.0f);
    g.drawLine(812.0f, 12.0f, 812.0f, b.getHeight() - 10.0f, 1.0f);

    // OPENAM K3 geometric hardware badge (zero manufacturer brand name)
    g.setFont(fonts.geometricBold(23.0f));
    g.setColour(juce::Colour(0xfff2f6fa));
    g.drawText("OPENAM", juce::Rectangle<float>(20.0f, 11.0f, 112.0f, 24.0f),
               juce::Justification::centredLeft, false);

    // Bold teal-cyan "K3" emblem block
    const juce::Rectangle<float> k3Badge(130.0f, 12.0f, 42.0f, 22.0f);
    g.setColour(juce::Colour(0xff24c6c9));
    g.fillRoundedRectangle(k3Badge, 2.5f);
    g.setFont(fonts.boldItalic(18.5f));
    g.setColour(juce::Colour(0xff0f1419));
    g.drawText("K3", k3Badge, juce::Justification::centred, false);

    g.setFont(fonts.condensedBold(9.2f));
    g.setColour(juce::Colour(0xff9aa7b5));
    g.drawText("DIGITAL WAVE MEMORY / ANALOG SSM FILTER SYNTHESIZER",
               juce::Rectangle<float>(20.0f, 36.0f, 252.0f, 12.0f),
               juce::Justification::centredLeft, false);

    // 6 Individual SSM2044 Voice Activity LEDs (V1..V6)
    g.setFont(fonts.condensedBold(8.2f));
    g.setColour(juce::Colour(0xff8c98a6));
    g.drawText("SSM2044 VOICES", juce::Rectangle<float>(278.0f, 11.0f, 106.0f, 10.0f),
               juce::Justification::centred, false);
    for (int v = 0; v < 6; ++v) {
        const float lx = 282.0f + float(v) * 17.5f;
        const float ly = 26.0f;
        const float lvl = std::clamp(voiceLevels_[static_cast<size_t>(v)], 0.0f, 1.0f);
        const juce::Rectangle<float> dot(lx, ly, 10.0f, 6.0f);
        g.setColour(juce::Colour(0xff101318));
        g.fillRoundedRectangle(dot.expanded(0.8f), 1.5f);
        if (lvl > 0.03f) {
            const auto lit = juce::Colour(0xff24e8d5).interpolatedWith(juce::Colour(0xffffa033), lvl * 0.45f);
            g.setColour(lit.withAlpha(0.28f * lvl));
            g.fillRoundedRectangle(dot.expanded(2.2f), 2.5f);
            g.setColour(lit.withAlpha(0.35f + 0.65f * lvl));
            g.fillRoundedRectangle(dot, 1.2f);
        } else {
            g.setColour(juce::Colour(0xff1b282b));
            g.fillRoundedRectangle(dot, 1.2f);
        }
        g.setColour(juce::Colour(0xff778391));
        g.drawText(juce::String(v + 1), juce::Rectangle<float>(lx - 1.0f, ly + 7.0f, 12.0f, 9.0f),
                   juce::Justification::centred, false);
    }

    // Fader silkscreen captions + live right-aligned cyan value readouts
    g.setFont(fonts.condensedBold(9.2f));
    g.setColour(juce::Colour(0xffc3ccd6));
    g.drawText("PANEL VOLUME", juce::Rectangle<float>(22.0f, 54.0f, 110.0f, 12.0f),
               juce::Justification::centredLeft, false);
    g.drawText("STEREO CHORUS", juce::Rectangle<float>(206.0f, 54.0f, 96.0f, 12.0f),
               juce::Justification::centredLeft, false);

    g.setFont(fonts.mono(8.8f));
    g.setColour(juce::Colour(0xff7ef4ea));
    g.drawText(juce::String(panelVolPct_) + "%",
               juce::Rectangle<float>(132.0f, 54.0f, 56.0f, 12.0f),
               juce::Justification::centredRight, false);
    g.drawText(juce::String(k3::chorusDisplayName(chorusMode_)).toUpperCase(),
               juce::Rectangle<float>(298.0f, 54.0f, 84.0f, 12.0f),
               juce::Justification::centredRight, true);

    // Right section headers
    g.setColour(juce::Colour(0xff24c6c9));
    g.fillRect(820.0f, 16.0f, 338.0f, 1.0f);
    g.setColour(juce::Colour(0xffc3ccd6));
    g.drawText("PARAMETER GROUP QUICK-JUMP", juce::Rectangle<float>(820.0f, 6.0f, 220.0f, 10.0f),
               juce::Justification::centredLeft, false);

    g.setColour(juce::Colour(0xfff09b36));
    g.fillRect(820.0f, 98.0f, 184.0f, 1.0f);
    g.setColour(juce::Colour(0xffc3ccd6));
    g.drawText("CURSOR & STEP", juce::Rectangle<float>(820.0f, 87.0f, 184.0f, 10.0f),
               juce::Justification::centredLeft, false);
    g.drawText("ALPHA DIAL", juce::Rectangle<float>(1018.0f, 83.0f, 142.0f, 11.0f),
               juce::Justification::centred, false);

    // Bottom bezel shadow rule
    g.setColour(juce::Colour(0xff0b0d10));
    g.fillRect(0.0f, b.getHeight() - 2.0f, b.getWidth(), 2.0f);
}

} // namespace k3_ui
