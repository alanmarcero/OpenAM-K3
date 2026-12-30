// SPDX-License-Identifier: MPL-2.0
#include "plugin/PluginEditor.h"
#include "plugin/K3Params.h"

#include <algorithm>
#include <cmath>

namespace k3_plugin {

namespace {

// 25-key 2-octave QWERTY layout C3 (60) .. C5 (84), comma excluded so DAW shortcuts stay clean.
constexpr int kQwertyKeys[25] = {
    'Z', 'S', 'X', 'D', 'C', 'V', 'G', 'B', 'H', 'N', 'J', 'M',
    'Q', '2', 'W', '3', 'E', 'R', '5', 'T', '6', 'Y', '7', 'U', 'I'
};

suite::SuiteToolbar::Callbacks makeToolbarCallbacks(OpenAMK3Editor& ed, OpenAMK3Processor& proc) {
    suite::SuiteToolbar::Callbacks cb;
    cb.onOpenBrowser = [&ed]() { ed.openPatchBrowser(); };
    cb.onPrevPatch = [&ed, &proc]() { proc.stepPatch(-1); ed.refreshFromProcessorNow(); };
    cb.onNextPatch = [&ed, &proc]() { proc.stepPatch(1); ed.refreshFromProcessorNow(); };
    cb.onUndo = [&ed, &proc]() { proc.undoEdit(); ed.refreshFromProcessorNow(); };
    cb.onRedo = [&ed, &proc]() { proc.redoEdit(); ed.refreshFromProcessorNow(); };
    cb.onSelectAb = [&ed, &proc](int slot) { proc.selectAbSlot(slot); ed.refreshFromProcessorNow(); };
    cb.onCopyAb = [&ed, &proc]() { proc.copyAbSlot(); ed.refreshFromProcessorNow(); };
    cb.onPanic = [&ed, &proc]() {
        proc.triggerPanic();
        ed.releaseAllQwertyNotes();
        ed.keybed().releaseMouseNotes();
    };
    cb.onMasterVolumeChanged = [&proc](float db) {
        auto s = proc.extendedSettings();
        s.rt.masterVolumeDb = db;
        proc.applyExtendedSettings(s);
    };
    cb.onLimiterModeChanged = [&proc](int mode) {
        auto s = proc.extendedSettings();
        s.rt.limiterMode = mode;
        proc.applyExtendedSettings(s);
    };
    cb.onMasterLockToggled = [&proc](bool locked) {
        auto s = proc.extendedSettings();
        s.rt.lockMasterSection = locked;
        proc.applyExtendedSettings(s);
    };
    cb.onTogglePostFx = [&ed, &proc]() {
        auto s = proc.extendedSettings();
        s.rt.postFx.enabled = !s.rt.postFx.enabled;
        proc.applyExtendedSettings(s);
        ed.refreshFromProcessorNow();
    };
    cb.onZoomSelected = [&ed](float scale) { ed.setZoomScale(scale); };
    cb.onToggleKeyboard = [&ed]() { ed.setKeybedVisible(!ed.isKeybedVisible()); };
    cb.onOpenSettings = [&ed]() { ed.openSettingsDialog(); };
    cb.onRenderWav = [&proc]() { return proc.renderPreviewWavFile(); };
    return cb;
}

} // namespace

// ============================================================================
// OpenAMK3Editor::UtilityLaf
// ============================================================================
void OpenAMK3Editor::UtilityLaf::drawButtonText(juce::Graphics& g,
                                                juce::TextButton& b,
                                                bool /*hover*/,
                                                bool /*down*/)
{
    const auto& fonts = k3_ui::K3Fonts::instance();
    g.setFont(fonts.condensedBold(10.5f));
    const auto col = b.findColour(b.getToggleState() ? juce::TextButton::textColourOnId
                                                     : juce::TextButton::textColourOffId);
    g.setColour(col);

    if (b.getTitle() == "Toggle Additive Drawbar Deck") {
        const auto r = b.getLocalBounds().toFloat();
        g.drawText(b.getButtonText(), r.withTrimmedRight(18.0f).withTrimmedLeft(6.0f),
                   juce::Justification::centred, true);
        const float cx = r.getRight() - 11.5f;
        const float cy = r.getCentreY();
        juce::Path chev;
        if (b.getToggleState()) {
            chev.startNewSubPath(cx - 3.6f, cy + 1.8f);
            chev.lineTo(cx, cy - 2.0f);
            chev.lineTo(cx + 3.6f, cy + 1.8f);
        } else {
            chev.startNewSubPath(cx - 3.6f, cy - 1.8f);
            chev.lineTo(cx, cy + 2.0f);
            chev.lineTo(cx + 3.6f, cy - 1.8f);
        }
        g.strokePath(chev, juce::PathStrokeType(1.45f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        return;
    }

    g.drawText(b.getButtonText(), b.getLocalBounds().reduced(4, 0), juce::Justification::centred, true);
}

// ============================================================================
// OpenAMK3Editor::StatusBadge
// ============================================================================
OpenAMK3Editor::StatusBadge::StatusBadge() {
    setTitle("Synthesis Engine Mode Badge");
    setTooltip("Active Synthesis Engine: Shows HW 8031 5-ROM when authentic K3 firmware & wave ROMs are loaded, or STANDALONE DSP in zero-ROM clean-room mode.");
    setWantsKeyboardFocus(false);
}

void OpenAMK3Editor::StatusBadge::setStatus(bool romLoaded, const juce::String& text) {
    const juce::String next = text.isEmpty() ? (romLoaded ? "HW 8031 5-ROM" : "STANDALONE DSP") : text;
    if (romLoaded_ != romLoaded || text_ != next) {
        romLoaded_ = romLoaded;
        text_ = next;
        repaint();
    }
}

void OpenAMK3Editor::StatusBadge::paint(juce::Graphics& g) {
    const auto b = getLocalBounds().toFloat();
    const auto& fonts = k3_ui::K3Fonts::instance();
    const juce::Colour col = romLoaded_ ? juce::Colour(0xff26e3ce) : juce::Colour(0xfff2a238);

    g.setColour(col.withAlpha(0.14f));
    g.fillRoundedRectangle(b, 3.0f);
    g.setColour(col.withAlpha(0.60f));
    g.drawRoundedRectangle(b.reduced(0.5f), 3.0f, 1.0f);

    const juce::Rectangle<float> dot(b.getX() + 7.0f, b.getCentreY() - 3.0f, 6.0f, 6.0f);
    g.setColour(col);
    g.fillEllipse(dot);

    g.setFont(fonts.mono(9.2f));
    g.setColour(col.brighter(0.30f));
    g.drawText(text_, b.withTrimmedLeft(17.0f).reduced(2.0f, 0.0f), juce::Justification::centredLeft, true);
}

// ============================================================================
// OpenAMK3Editor
// ============================================================================
OpenAMK3Editor::OpenAMK3Editor(OpenAMK3Processor& processor)
    : juce::AudioProcessorEditor(&processor),
      proc_(processor),
      stage_(*this),
      toolbar_(makeToolbarCallbacks(*this, processor), /*showMidiDrag=*/false, /*showPostFx=*/true, /*showKeyboardToggle=*/true),
      hardwarePanel_(processor),
      studioDeck_(processor),
      additiveDeck_(processor),
      keybed_(processor),
      userScale_(std::clamp(processor.extendedSettings().uiScale, 0.5f, 2.0f)),
      additiveExpanded_(processor.isAdditiveExpanded()),
      keybedVisible_(processor.isKeybedVisible())
{
    setWantsKeyboardFocus(true);
    addAndMakeVisible(stage_);

    const auto tbTheme = suite::ToolbarTheme::forTheme(proc_.extendedSettings().theme, juce::Colour(0xff24c6c9));
    toolbar_.setTheme(tbTheme);
    // SUITE-035: Populate toolbar program display immediately on editor construction before any timer fires!
    toolbar_.setPatchDisplay(proc_.currentDisplayPatchName(), proc_.isPatchDirty());
    toolbar_.setKeyboardVisibleState(keybedVisible_);
    toolbar_.setMasterState(proc_.extendedSettings().rt.masterVolumeDb,
                            proc_.extendedSettings().rt.limiterMode,
                            proc_.extendedSettings().rt.lockMasterSection);
    toolbar_.setPostFxActive(proc_.extendedSettings().rt.postFx.enabled);
    stage_.addAndMakeVisible(toolbar_);

    stage_.addAndMakeVisible(engineBadge_);

    auto styleUtilBtn = [this](k3_ui::GuardedButton& b, const char* title, const char* tip, juce::Colour onCol) {
        b.setLookAndFeel(&utilityLaf_);
        b.setTitle(title);
        b.setTooltip(tip);
        b.setWantsKeyboardFocus(false);
        b.setColour(juce::TextButton::buttonColourId, juce::Colour(0xff212630));
        b.setColour(juce::TextButton::buttonOnColourId, onCol);
        b.setColour(juce::TextButton::textColourOffId, juce::Colour(0xffdce3ec));
        b.setColour(juce::TextButton::textColourOnId, juce::Colour(0xff0b1016));
        stage_.addAndMakeVisible(b);
    };

    const juce::Colour teal(0xff24c6c9);
    const juce::Colour amber(0xfff09b36);

    styleUtilBtn(loadRomBtn_, "Load Hardware ROM",
                 "Load K3 / K3m 5-ROM .zip archive or folder (6P-16, 6P-11, 6P-12, 6P-09, 6P-10) for cycle-accurate 8031 ROM execution",
                 teal);
    loadRomBtn_.onClick = [this]() { browseLoadRom(); };

    styleUtilBtn(importSyxBtn_, "Import SysEx",
                 "Import K3 / K3m Single Tone, User Additive Wave, or 50-Tone Bulk Bank (.syx)",
                 teal);
    importSyxBtn_.onClick = [this]() { browseImportSysex(false); };

    styleUtilBtn(saveSyxBtn_, "Save SysEx",
                 "Export Single Tone, 50-Tone Bulk Bank, or User Additive Wave (.syx)",
                 teal);
    saveSyxBtn_.onClick = [this]() { browseSaveSysex(); };

    styleUtilBtn(dacBtn_, "Authentic 8-Bit DAC",
                 "Toggle authentic 1986 8-bit companded digital wave DAC warmth & headroom saturation (right-click for CC / Lock / Value)",
                 teal);
    dacBtn_.onClick = [this]() {
        if (proc_.midiCc().isLocked(k3_params::kAuthenticDacId))
            return;
        if (auto* p = proc_.apvts().getParameter(k3_params::kAuthenticDacId)) {
            p->beginChangeGesture();
            p->setValueNotifyingHost(p->getValue() < 0.5f ? 1.0f : 0.0f);
            p->endChangeGesture();
        }
    };
    dacBtn_.onContextMenu = [this](const juce::MouseEvent&) {
        proc_.midiCc().showMenu(k3_params::kAuthenticDacId, dacBtn_);
    };

    styleUtilBtn(additiveToggleBtn_, "Toggle Additive Drawbar Deck",
                 "Expand or collapse the 128-Harmonic User Additive Wave #32 Drawbar Editor (1180x780 <-> 1180x960)",
                 amber);
    additiveToggleBtn_.onClick = [this]() { setAdditiveExpanded(!additiveExpanded_); };

    styleUtilBtn(initBtn_, "Initialize Patch",
                 "Reset current Tone edit buffer to clean Sawtooth + SSM2044 Init Hybrid patch",
                 amber);
    initBtn_.onClick = [this]() {
        proc_.loadInitPatch();
        showStatusToast("Loaded Init Hybrid Tone");
    };

    hardwarePanel_.onOpenPatchBrowser = [this]() { openPatchBrowser(); };
    hardwarePanel_.onWritePatchRequested = [this]() {
        proc_.saveCurrentPatchToUserBank(proc_.currentDisplayPatchName(), {}, false);
        showStatusToast("Saved Tone to User Bank: " + proc_.currentDisplayPatchName());
    };
    hardwarePanel_.onParamContextMenu = [this](const juce::String& pid, juce::Component& anchor) {
        proc_.midiCc().showMenu(pid, anchor);
    };
    hardwarePanel_.onParamGroupContextMenu = [this](const std::vector<juce::String>& pids, juce::Component& anchor) {
        proc_.midiCc().showMenu(pids, anchor);
    };
    stage_.addAndMakeVisible(hardwarePanel_);

    studioDeck_.onParamContextMenu = [this](const juce::String& pid, juce::Component& anchor) {
        proc_.midiCc().showMenu(pid, anchor);
    };
    stage_.addAndMakeVisible(studioDeck_);

    stage_.addChildComponent(additiveDeck_);
    additiveDeck_.setVisible(additiveExpanded_);

    stage_.addChildComponent(keybed_);
    keybed_.setVisible(keybedVisible_);

    if (proc_.extendedSettings().tooltipsEnabled)
        tooltipWindow_ = std::make_unique<juce::TooltipWindow>(this, 550);
    hardwarePanel_.setScrollWheelEnabled(proc_.extendedSettings().scrollWheelEnabled);

    setResizable(true, true);
    updateWindowBounds(userScale_);
    refreshFromProcessorNow();
    startTimerHz(30);
}

OpenAMK3Editor::~OpenAMK3Editor() {
    stopTimer();
    releaseAllQwertyNotes();
    if (browserAuditionActive_) {
        browserAuditionActive_ = false;
        proc_.sendUiNoteOff(60);
    }
    keybed_.releaseMouseNotes();
    juce::PopupMenu::dismissAllActiveMenus();
    fileChooser_.reset();
    settingsDialog_.reset();
    patchBrowser_.reset();
    tooltipWindow_.reset();
    setConstrainer(nullptr);
    loadRomBtn_.setLookAndFeel(nullptr);
    importSyxBtn_.setLookAndFeel(nullptr);
    saveSyxBtn_.setLookAndFeel(nullptr);
    dacBtn_.setLookAndFeel(nullptr);
    additiveToggleBtn_.setLookAndFeel(nullptr);
    initBtn_.setLookAndFeel(nullptr);
}

int OpenAMK3Editor::currentLogicalHeight() const noexcept {
    int h = kToolbarH + kUtilityBarH + kHardwareH + kStudioDeckH + kFooterH; // 644
    if (additiveExpanded_)
        h += kAdditiveDeckH; // +180
    if (keybedVisible_)
        h += kKeybedH;       // +136
    return h;
}

void OpenAMK3Editor::setAdditiveExpanded(bool expanded) {
    if (additiveExpanded_ == expanded)
        return;
    additiveExpanded_ = expanded;
    proc_.setAdditiveExpanded(expanded);
    additiveDeck_.setVisible(expanded);
    updateWindowBounds(userScale_);
    layoutStage();
}

void OpenAMK3Editor::setKeybedVisible(bool visible) {
    if (keybedVisible_ == visible)
        return;
    if (!visible)
        keybed_.releaseMouseNotes();
    keybedVisible_ = visible;
    proc_.setKeybedVisible(visible);
    keybed_.setVisible(visible);
    toolbar_.setKeyboardVisibleState(visible);
    updateWindowBounds(userScale_);
    layoutStage();
}

void OpenAMK3Editor::setZoomScale(float scale) {
    if (scale < 0.0f) {
        const auto area = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay()
            ? juce::Desktop::getInstance().getDisplays().getPrimaryDisplay()->userArea
            : juce::Rectangle<int>(0, 0, 1600, 1000);
        const float sx = float(area.getWidth() - 40) / float(kLogicalW);
        const float sy = float(area.getHeight() - 60) / float(currentLogicalHeight());
        scale = std::clamp(std::min(sx, sy), 0.5f, 2.0f);
    }
    userScale_ = std::clamp(scale, 0.5f, 2.0f);
    proc_.extendedSettings().uiScale = userScale_;
    toolbar_.setZoomPercent(juce::roundToInt(userScale_ * 100.0f));
    updateWindowBounds(userScale_);
}

void OpenAMK3Editor::updateWindowBounds(float desiredScale) {
    inResizeGuard_ = true;
    const int logH = currentLogicalHeight();
    constrainer_.setFixedAspectRatio(double(kLogicalW) / double(logH));
    constrainer_.setSizeLimits(juce::roundToInt(kLogicalW * 0.5f),
                               juce::roundToInt(logH * 0.5f),
                               juce::roundToInt(kLogicalW * 2.0f),
                               juce::roundToInt(logH * 2.0f));
    setConstrainer(&constrainer_);
    toolbar_.setZoomPercent(juce::roundToInt(desiredScale * 100.0f));
    setSize(juce::roundToInt(float(kLogicalW) * desiredScale),
            juce::roundToInt(float(logH) * desiredScale));
    inResizeGuard_ = false;
}

void OpenAMK3Editor::resized() {
    const int logH = currentLogicalHeight();
    stage_.setBounds(0, 0, kLogicalW, logH);
    const float sx = (getWidth() > 0) ? (float(getWidth()) / float(kLogicalW)) : 1.0f;
    const float sy = (getHeight() > 0) ? (float(getHeight()) / float(logH)) : 1.0f;
    if (!inResizeGuard_ && getWidth() > 0) {
        userScale_ = std::clamp(std::min(sx, sy), 0.5f, 2.0f);
        proc_.extendedSettings().uiScale = userScale_;
        toolbar_.setZoomPercent(juce::roundToInt(userScale_ * 100.0f));
    }
    stage_.setTransform(juce::AffineTransform::scale(sx, sy));
    layoutStage();
}

void OpenAMK3Editor::layoutStage() {
    const int logH = currentLogicalHeight();
    int y = 0;

    toolbar_.setBounds(0, y, kLogicalW, kToolbarH);
    y += kToolbarH;

    // Utility Bar (y = 30..56)
    engineBadge_.setBounds(10,       y + 3, 152, 20);
    loadRomBtn_.setBounds(168,       y + 3, 92,  20);
    importSyxBtn_.setBounds(266,     y + 3, 98,  20);
    saveSyxBtn_.setBounds(370,       y + 3, 88,  20);

    dacBtn_.setBounds(830,           y + 3, 102, 20);
    additiveToggleBtn_.setBounds(938, y + 3, 136, 20);
    initBtn_.setBounds(1080,         y + 3, 90,  20);
    y += kUtilityBarH;

    hardwarePanel_.setBounds(0, y, kLogicalW, kHardwareH);
    y += kHardwareH;

    studioDeck_.setBounds(0, y, kLogicalW, kStudioDeckH);
    y += kStudioDeckH;

    if (additiveExpanded_) {
        additiveDeck_.setBounds(0, y, kLogicalW, kAdditiveDeckH);
        y += kAdditiveDeckH;
    }

    if (keybedVisible_) {
        keybed_.setBounds(0, y, kLogicalW, kKeybedH);
        y += kKeybedH;
    }

    const juce::Rectangle<int> overlayArea(24, kToolbarH + 8, kLogicalW - 48, logH - kToolbarH - kFooterH - 16);
    if (patchBrowser_)
        patchBrowser_->setBounds(overlayArea);
    if (settingsDialog_)
        settingsDialog_->setBounds(overlayArea.reduced(80, 24));
}

void OpenAMK3Editor::paint(juce::Graphics& g) {
    g.fillAll(juce::Colour(0xff0e1116));
}

void OpenAMK3Editor::paintStageBackground(juce::Graphics& g) const {
    g.fillAll(juce::Colour(0xff12151b));

    // Utility strip surface (y = 30..56)
    const juce::Rectangle<float> utilRect(0.0f, float(kToolbarH), float(kLogicalW), float(kUtilityBarH));
    g.setColour(juce::Colour(0xff161920));
    g.fillRect(utilRect);
    g.setColour(juce::Colour(0xff272d37));
    g.fillRect(0.0f, float(kToolbarH + kUtilityBarH - 1), float(kLogicalW), 1.0f);

    // Center live signal-chain wave summary
    g.setFont(k3_ui::K3Fonts::instance().mono(9.4f));
    g.setColour(juce::Colour(0xff9eb0c2));
    g.drawText(waveSummaryText_, juce::Rectangle<float>(468.0f, float(kToolbarH + 3), 354.0f, 20.0f),
               juce::Justification::centred, true);

    // Bottom version footer bar, right-padded clear of JUCE's 18x18 resize grip.
    const auto tbTheme = suite::ToolbarTheme::forTheme(proc_.extendedSettings().theme, juce::Colour(0xff24c6c9));
    const auto footer = stage_.getLocalBounds().removeFromBottom(kFooterH);
    g.setColour(tbTheme.bg);
    g.fillRect(footer);
    g.setColour(tbTheme.border);
    g.fillRect(footer.getX(), footer.getY(), footer.getWidth(), 1);
    g.setFont(k3_ui::K3Fonts::instance().mono(10.0f));
    g.setColour(tbTheme.muted);
    g.drawText("v" JucePlugin_VersionString,
               footer.reduced(8, 1).withTrimmedRight(18),
               juce::Justification::centredRight,
               true);
}

void OpenAMK3Editor::paintOverChildren(juce::Graphics& g) {
    if (dragOver_) {
        g.setColour(juce::Colour(0x4424c6c9));
        g.fillRect(getLocalBounds());
        g.setColour(juce::Colour(0xff24c6c9));
        g.drawRect(getLocalBounds(), 3);
    }

    if (toastTicks_ > 0 && toastText_.isNotEmpty()) {
        const auto& fonts = k3_ui::K3Fonts::instance();
        g.setFont(fonts.geometricSemiBold(13.0f));
        const int tw = std::clamp(static_cast<int>(juce::GlyphArrangement::getStringWidth(g.getCurrentFont(), toastText_)) + 32,
                                  180, getWidth() - 40);
        const juce::Rectangle<float> pill(float(getWidth() - tw) * 0.5f, 62.0f, float(tw), 28.0f);
        g.setColour(juce::Colour(0xe610161e));
        g.fillRoundedRectangle(pill, 6.0f);
        g.setColour(juce::Colour(0xff24c6c9));
        g.drawRoundedRectangle(pill, 6.0f, 1.2f);
        g.setColour(juce::Colours::white);
        g.drawText(toastText_, pill, juce::Justification::centred, true);
    }
}

juce::String OpenAMK3Editor::buildHoveredParamSummary() const {
    if (proc_.midiCc().isLearning())
        return "MIDI LEARN: " + proc_.midiCc().learningDisplayName().toUpperCase() + "  (MOVE MIDI CC - ESC TO CANCEL)";
    if (!proc_.extendedSettings().hoverBarEnabled)
        return {};
    const auto* c = juce::Desktop::getInstance().getMainMouseSource().getComponentUnderMouse();
    while (c != nullptr && c != this) {
        juce::String pid;
        juce::String label;
        if (const auto* knob = dynamic_cast<const k3_ui::K3StudioKnob*>(c)) {
            pid = knob->spec().id;
            const int pNum = knob->spec().k3ParamNum;
            label = ((pNum <= 39) ? (juce::String(pNum).paddedLeft('0', 2) + " ") : juce::String())
                  + knob->spec().name;
        } else if (c == &dacBtn_) {
            pid = k3_params::kAuthenticDacId;
            label = "Authentic 8-Bit DAC";
        } else if (dynamic_cast<const suite::AnalogUnisonStrip*>(c) != nullptr) {
            return {};
        } else if (c->getTitle() == "Panel Volume") {
            pid = k3_params::kMasterVolId;
            label = "Panel Volume";
        } else if (c->getTitle() == "Stereo BBD Chorus") {
            pid = "chorus";
            label = "39 Stereo BBD Chorus";
        } else if (c->getTitle() == "Portamento On") {
            pid = "porta_on";
            label = "Portamento On";
        } else if (c->getTitle() == "Solo Mono Mode") {
            pid = "mono_mode";
            label = "Solo Mono Mode";
        } else if (c->getTitle() == "K3 Alpha Dial") {
            if (const auto* spec = k3_params::findSpecByK3Num(proc_.activeParamCursor())) {
                pid = spec->id;
                label = ((spec->k3ParamNum <= 39) ? (juce::String(spec->k3ParamNum).paddedLeft('0', 2) + " ") : juce::String())
                      + spec->name;
            }
        }
        if (pid.isNotEmpty()) {
            if (proc_.apvts().getParameter(pid) != nullptr) {
                juce::String out = label.toUpperCase() + " : " + proc_.midiCc().formattedValueFor(pid);
                if (proc_.midiCc().isLearning(pid))
                    out += "   [LEARNING]";
                const int cc = proc_.midiCc().assignment(pid);
                if (!proc_.midiCc().isLearning(pid) && cc >= 0)
                    out += "   [CC " + juce::String(cc) + "]";
                if (proc_.midiCc().isLocked(pid))
                    out += "   [LOCKED]";
                return out;
            }
        }
        c = c->getParentComponent();
    }
    return {};
}

void OpenAMK3Editor::refreshFromProcessorNow() {
    proc_.syncMessageThreadState();
    const auto snap = proc_.readUiSnapshot();

    toolbar_.setPatchDisplay(juce::String::fromUTF8(snap.patchName), proc_.isPatchDirty());
    toolbar_.setUndoState(proc_.canUndo(), proc_.canRedo());
    toolbar_.setAbState(proc_.activeAbSlot());
    toolbar_.setMasterState(proc_.extendedSettings().rt.masterVolumeDb,
                            proc_.extendedSettings().rt.limiterMode,
                            proc_.extendedSettings().rt.lockMasterSection);
    toolbar_.setPostFxActive(proc_.extendedSettings().rt.postFx.enabled);
    toolbar_.setKeyboardVisibleState(keybedVisible_);
    toolbar_.updateTelemetry(snap.peakL, snap.peakR, snap.limiterGrDb, snap.limiterClipped,
                             snap.activeVoices, 1.0f);

    engineBadge_.setStatus(snap.romLoaded, juce::String::fromUTF8(snap.romStatusText));

    dacBtn_.setToggleState(snap.authenticDac, juce::dontSendNotification);
    dacBtn_.setButtonText(snap.authenticDac ? "8-BIT DAC: ON" : "8-BIT DAC: OFF");

    additiveToggleBtn_.setToggleState(additiveExpanded_, juce::dontSendNotification);
    additiveToggleBtn_.setButtonText("ADDITIVE DECK");

    static constexpr const char* kFoot[3] = {"16'", "8'", "4'"};
    const juce::String hovered = buildHoveredParamSummary();
    const juce::String nextSummary = hovered.isNotEmpty()
        ? hovered
        : ("DWM1:" + juce::String(snap.patch.osc1Wave).paddedLeft('0', 2) + " "
           + k3::waveDisplayName(snap.patch.osc1Wave)
           + "[" + kFoot[std::clamp<int>(snap.patch.osc1Range, 0, 2)] + "]  |  "
           + "DWM2:" + juce::String(snap.patch.osc2Wave).paddedLeft('0', 2) + " "
           + k3::waveDisplayName(snap.patch.osc2Wave)
           + "  |  SSM2044:" + juce::String(snap.patch.vcfCutoff)
           + "  " + k3::chorusDisplayName(snap.patch.chorus));
    if (waveSummaryText_ != nextSummary) {
        waveSummaryText_ = nextSummary;
        stage_.repaint(464, kToolbarH, 362, kUtilityBarH);
    }

    hardwarePanel_.updateFromSnapshot(snap);
    studioDeck_.updateFromSnapshot(snap, proc_.extendedSettings().ccBadgesEnabled);
    if (additiveExpanded_)
        additiveDeck_.updateFromSnapshot(snap);
    if (keybedVisible_)
        keybed_.updateFromSnapshot(snap);

    if (patchBrowser_ && patchBrowser_->isVisible()) {
        patchBrowser_->setCurrentPatchUri(proc_.currentBankId() + "::" + juce::String(proc_.currentPatchIndex()),
                                          proc_.isPatchDirty());
    }
}

void OpenAMK3Editor::timerCallback() {
    refreshFromProcessorNow();

    if (hasKeyboardFocus(true)) {
        syncQwertyKeys([](int keyCode) { return juce::KeyPress::isKeyCurrentlyDown(keyCode); },
                       juce::ModifierKeys::getCurrentModifiersRealtime(),
                       false);
    } else {
        releaseAllQwertyNotes();
    }

    if (toastTicks_ > 0) {
        --toastTicks_;
        if (toastTicks_ == 0)
            repaint();
    }
}

void OpenAMK3Editor::showStatusToast(const juce::String& msg) {
    toastText_ = msg;
    toastTicks_ = 75;
    repaint();
}

void OpenAMK3Editor::openPatchBrowser() {
    closeSettingsDialog();
    if (!patchBrowser_) {
        suite::PatchBrowserComponent::Callbacks cb;
        cb.onLoadPatch = [this](const suite::PatchRecord& rec) {
            proc_.selectBankPatch(rec.bankId, rec.slotIndex);
            proc_.pushUndoSnapshot("browser_load");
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
        cb.onSavePatch = [this](const juce::String& name, const juce::String& cat) {
            const auto prefBank = patchBrowser_ ? patchBrowser_->selectedUserBankId() : juce::String{};
            proc_.saveCurrentPatchToUserBank(name, cat, false, prefBank);
            if (patchBrowser_) patchBrowser_->reload();
            refreshFromProcessorNow();
            showStatusToast("Saved Tone: " + proc_.currentDisplayPatchName());
        };
        cb.onSavePatchAs = [this](const juce::String& name, const juce::String& cat) {
            const auto prefBank = patchBrowser_ ? patchBrowser_->selectedUserBankId() : juce::String{};
            proc_.saveCurrentPatchToUserBank(name, cat, true, prefBank);
            if (patchBrowser_) patchBrowser_->reload();
            refreshFromProcessorNow();
            showStatusToast("Saved Tone As: " + proc_.currentDisplayPatchName());
        };
        cb.onRevertPatch = [this]() { proc_.revertCurrentPatch(); refreshFromProcessorNow(); };
        cb.onInitPatch = [this]() { proc_.loadInitPatch(); refreshFromProcessorNow(); };
        cb.onMutatePatch = [this](float amt) { proc_.loadMutatedPatch(amt); refreshFromProcessorNow(); };
        cb.onCopyPatch = [this]() {
            proc_.copyPatchToClipboard();
            showStatusToast("Copied Tone to Clipboard");
        };
        cb.onPastePatch = [this]() {
            proc_.pastePatchFromClipboard();
            refreshFromProcessorNow();
            showStatusToast("Pasted Tone from Clipboard");
        };
        cb.onImportFiles = [this]() { browseImportSysex(false); };
        cb.onExportSyx = [this]() { browseSaveSysex(); };
        cb.onExportZip = [this]() { browseExportZipPack(); };
        cb.onExportBank = [this](const juce::String& bankId) { browseExportBankById(bankId); };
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
        cb.onLoadCartridge = [this](const juce::String&) { browseImportSysex(true); };
        cb.onRescan = [this]() { proc_.rescanUserBanks(); };
        cb.onAddExternalFolder = [this](const juce::File& dir) {
            proc_.patchManager().addExternalSource(dir, true);
            proc_.rescanUserBanks();
        };
        cb.onAddExternalFile = [this](const juce::File& f) {
            proc_.patchManager().addExternalSource(f, true);
            proc_.rescanUserBanks();
        };
        cb.onRemoveExternalSource = [this](const juce::String& id) {
            proc_.patchManager().removeExternalSource(id);
            proc_.rescanUserBanks();
        };
        cb.onClose = [this]() { closePatchBrowser(); };

        patchBrowser_ = std::make_unique<suite::PatchBrowserComponent>(proc_.patchManager(), std::move(cb));
        patchBrowser_->setTheme(suite::ToolbarTheme::forTheme(proc_.extendedSettings().theme, juce::Colour(0xff24c6c9)));
        patchBrowser_->setExportButtonLabels("Exp .syx",
                                             "Export K3 Single Tone, 50-Tone Bank, or 128-Harmonic Additive Wave (.syx)",
                                             "Exp .zip",
                                             "Export portable .zip soundbank pack of User Banks & metadata");
        patchBrowser_->setImportBankCtaText("Import K3 .SYX / .ZIP...",
                                            "Import one or more K3 / K3m .syx files or .zip soundbank archives");
        stage_.addAndMakeVisible(*patchBrowser_);
        layoutStage();
    } else {
        proc_.rescanUserBanks();
    }
    patchBrowser_->setCurrentPatchUri(proc_.currentBankId() + "::" + juce::String(proc_.currentPatchIndex()),
                                      proc_.isPatchDirty());
    patchBrowser_->reload();
    patchBrowser_->setVisible(true);
    patchBrowser_->toFront(true);
}

void OpenAMK3Editor::closePatchBrowser() {
    if (browserAuditionActive_) {
        browserAuditionActive_ = false;
        proc_.sendUiNoteOff(60);
    }
    if (patchBrowser_)
        patchBrowser_->setVisible(false);
}

void OpenAMK3Editor::openSettingsDialog(int /*initialTabIndex*/) {
    closePatchBrowser();
    settingsDialog_.reset();

    suite::ExtendedSettingsDialog::Callbacks cb;
    cb.onSettingsChanged = [this](const suite::ExtendedSettings& s) {
        proc_.applyExtendedSettings(s);
        hardwarePanel_.setScrollWheelEnabled(s.scrollWheelEnabled);
        const auto tbTheme = suite::ToolbarTheme::forTheme(s.theme, juce::Colour(0xff24c6c9));
        toolbar_.setTheme(tbTheme);
        if (patchBrowser_)
            patchBrowser_->setTheme(tbTheme);
        if (settingsDialog_)
            settingsDialog_->setTheme(tbTheme);
        stage_.repaint();
        if (s.tooltipsEnabled && !tooltipWindow_)
            tooltipWindow_ = std::make_unique<juce::TooltipWindow>(this, 550);
        else if (!s.tooltipsEnabled && tooltipWindow_)
            tooltipWindow_.reset();
        setKeybedVisible(s.keyboardVisible);
        refreshFromProcessorNow();
    };
    cb.onSaveDefaults = [this]() {
        proc_.saveDefaultSettings();
        showStatusToast("Saved Default Preferences");
    };
    cb.onSaveCcProfile = [this](const juce::File& f) { proc_.midiCc().saveProfile(f); };
    cb.onLoadCcProfile = [this](const juce::File& f) { proc_.midiCc().loadProfile(f); };
    cb.onLoadScala = [this](const juce::File& f) {
        juce::String err;
        showStatusToast(proc_.loadScalaFile(f, err) ? ("Loaded Scala: " + f.getFileName()) : err);
    };
    cb.onLoadKbm = [this](const juce::File& f) {
        juce::String err;
        showStatusToast(proc_.loadKbmFile(f, err) ? ("Loaded KBM: " + f.getFileName()) : err);
    };
    cb.onLoadTun = [this](const juce::File& f) {
        juce::String err;
        showStatusToast(proc_.loadTunFile(f, err) ? ("Loaded TUN: " + f.getFileName()) : err);
    };
    cb.onResetTuning = [this]() {
        proc_.resetTuningTo12Tet();
        showStatusToast("Reset Tuning to 12-TET");
    };
    cb.onClose = [this]() { closeSettingsDialog(); };

    const auto hwInfo = proc_.buildHardwareRomInfo(
        [this]() { browseLoadRom(); },
        [this]() { browseBackupSram(); },
        [this]() { browseRestoreSram(); });

    suite::ExtendedSettingsCapabilities caps;
    caps.showQuality = false;
    caps.showSafetyBuffer = false;
    caps.showTurboMidi = false;
    caps.showMulticore = false;
    caps.showOpenGl = false;
    caps.showMpe = false;
    caps.showMacros = false;
    caps.showVoicePriority = false;
    caps.showAuthenticDac = true;
    caps.showLimiterCeiling = true;

    settingsDialog_ = std::make_unique<suite::ExtendedSettingsDialog>(
        proc_.extendedSettings(),
        &proc_.midiCc(),
        &proc_.mtsClient(),
        hwInfo,
        std::move(cb),
        "OpenAM-K3",
        caps);
    settingsDialog_->setTheme(suite::ToolbarTheme::forTheme(proc_.extendedSettings().theme, juce::Colour(0xff24c6c9)));
    stage_.addAndMakeVisible(*settingsDialog_);
    layoutStage();
    settingsDialog_->toFront(true);
}

void OpenAMK3Editor::closeSettingsDialog() {
    if (settingsDialog_)
        settingsDialog_->setVisible(false);
}

void OpenAMK3Editor::setSettingsTabIndex(int idx) {
    if (settingsDialog_)
        settingsDialog_->setActiveTabIndex(idx);
}

void OpenAMK3Editor::browseLoadRom() {
    fileChooser_ = std::make_unique<juce::FileChooser>(
        "Select K3 / K3m Hardware ROM Archive (.zip) or ROM File (.bin / .rom)",
        juce::File::getSpecialLocation(juce::File::userDocumentsDirectory),
        "*.zip;*.bin;*.rom;*.BIN;*.ROM");
    fileChooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles
                              | juce::FileBrowserComponent::canSelectDirectories,
        [safe = juce::Component::SafePointer<OpenAMK3Editor>(this)](const juce::FileChooser& fc) {
            if (safe == nullptr)
                return;
            const auto f = fc.getResult();
            if (f == juce::File())
                return;
            juce::String msg;
            if (safe->proc_.loadRomFileOrDir(f, msg)) {
                safe->showStatusToast(msg);
                if (safe->settingsDialog_ && safe->settingsDialog_->isVisible())
                    safe->openSettingsDialog();
            } else {
                safe->showStatusToast(msg);
            }
            safe->refreshFromProcessorNow();
        });
}

void OpenAMK3Editor::browseImportSysex(bool toCartridge) {
    fileChooser_ = std::make_unique<juce::FileChooser>(
        toCartridge ? "Load K3 50-Tone Cartridge SysEx (.syx)" : "Import K3 / K3m SysEx (.syx, .zip)",
        juce::File::getSpecialLocation(juce::File::userDocumentsDirectory),
        toCartridge ? "*.syx;*.SYX" : "*.syx;*.SYX;*.zip;*.ZIP");
    const int flags = juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles
                    | (toCartridge ? 0 : juce::FileBrowserComponent::canSelectMultipleItems);
    fileChooser_->launchAsync(flags,
        [safe = juce::Component::SafePointer<OpenAMK3Editor>(this), toCartridge](const juce::FileChooser& fc) {
            if (safe == nullptr)
                return;
            const auto results = fc.getResults();
            if (results.isEmpty())
                return;
            juce::String lastMsg;
            for (const auto& f : results) {
                if (f.existsAsFile())
                    safe->proc_.importSysexFile(f, lastMsg, toCartridge);
            }
            if (safe->patchBrowser_ && safe->patchBrowser_->isVisible())
                safe->patchBrowser_->reload();
            safe->showStatusToast(lastMsg);
            safe->refreshFromProcessorNow();
        });
}

void OpenAMK3Editor::browseExportBankById(const juce::String& bankId) {
    const auto baseTitle = bankId.isNotEmpty()
        ? proc_.patchManager().bankNameForId(bankId)
        : proc_.patchManager().bankNameForId(proc_.currentBankId());
    const auto defName = juce::File::createLegalFileName(baseTitle.isEmpty() ? "OpenAM_K3_Bank" : baseTitle) + ".syx";
    fileChooser_ = std::make_unique<juce::FileChooser>(
        "Export K3 50-Tone Bank SysEx (.syx)",
        juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile(defName),
        "*.syx");
    fileChooser_->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
        [safe = juce::Component::SafePointer<OpenAMK3Editor>(this), bankId](const juce::FileChooser& fc) {
            if (safe == nullptr)
                return;
            auto f = fc.getResult();
            if (f == juce::File())
                return;
            f = f.withFileExtension(".syx");
            const bool ok = safe->proc_.exportBankByIdSysex(bankId, f);
            safe->showStatusToast(ok ? ("Exported " + f.getFileName()) : "Failed to export SysEx");
        });
}

void OpenAMK3Editor::browseExportZipPack() {
    fileChooser_ = std::make_unique<juce::FileChooser>(
        "Export OpenAM-K3 Soundbank Pack (.zip)",
        juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile("OpenAM-K3_UserBanks.zip"),
        "*.zip");
    fileChooser_->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
        [safe = juce::Component::SafePointer<OpenAMK3Editor>(this)](const juce::FileChooser& fc) {
            if (safe == nullptr)
                return;
            auto f = fc.getResult();
            if (f == juce::File())
                return;
            f = f.withFileExtension(".zip");
            const bool ok = safe->proc_.exportUserBanksZip(f);
            safe->showStatusToast(ok ? ("Exported " + f.getFileName()) : "Failed to export .zip pack");
        });
}

void OpenAMK3Editor::browseSaveSysex() {
    juce::PopupMenu m;
    m.addItem(1, "Export Current Single Tone + Additive Wave (.syx)");
    m.addItem(2, "Export 50-Tone Bulk Bank + Additive Wave (.syx)");
    m.addItem(3, "Export Full 128-Harmonic Additive Wave (.syx)");
    juce::Component* anchor = (patchBrowser_ && patchBrowser_->isVisible())
        ? static_cast<juce::Component*>(patchBrowser_.get())
        : static_cast<juce::Component*>(&saveSyxBtn_);
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(anchor),
        [safe = juce::Component::SafePointer<OpenAMK3Editor>(this)](int sel) {
            if (safe == nullptr || sel <= 0)
                return;
            const juce::String defName = (sel == 2) ? "OpenAM_K3_Bank.syx"
                                       : ((sel == 3) ? "OpenAM_K3_Wave32.syx"
                                                     : (juce::File::createLegalFileName(safe->proc_.currentDisplayPatchName()) + ".syx"));
            safe->fileChooser_ = std::make_unique<juce::FileChooser>(
                "Export K3 SysEx (.syx)",
                juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile(defName),
                "*.syx");
            safe->fileChooser_->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
                [safe, sel](const juce::FileChooser& fc) {
                    if (safe == nullptr)
                        return;
                    auto f = fc.getResult();
                    if (f == juce::File())
                        return;
                    if (!f.hasFileExtension(".syx"))
                        f = f.withFileExtension(".syx");
                    const bool ok = (sel == 2) ? safe->proc_.exportCurrentBankSysex(f)
                                  : ((sel == 3) ? safe->proc_.exportAdditiveWaveSysex(f)
                                                : safe->proc_.exportCurrentPatchSysex(f));
                    safe->showStatusToast(ok ? ("Exported " + f.getFileName()) : "Failed to export SysEx");
                });
        });
}

void OpenAMK3Editor::browseBackupSram() {
    fileChooser_ = std::make_unique<juce::FileChooser>(
        "Backup K3 8031 4KB NVRAM (.sram)",
        juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile("OpenAM_K3_NVRAM.sram"),
        "*.sram;*.bin");
    fileChooser_->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
        [safe = juce::Component::SafePointer<OpenAMK3Editor>(this)](const juce::FileChooser& fc) {
            if (safe == nullptr)
                return;
            const auto f = fc.getResult();
            if (f != juce::File())
                safe->showStatusToast(safe->proc_.backupSram(f) ? "Backed up 4KB SRAM" : "Load Hardware ROM before SRAM backup");
        });
}

void OpenAMK3Editor::browseRestoreSram() {
    fileChooser_ = std::make_unique<juce::FileChooser>(
        "Restore K3 8031 4KB NVRAM (.sram)",
        juce::File::getSpecialLocation(juce::File::userDocumentsDirectory),
        "*.sram;*.bin");
    fileChooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [safe = juce::Component::SafePointer<OpenAMK3Editor>(this)](const juce::FileChooser& fc) {
            if (safe == nullptr)
                return;
            const auto f = fc.getResult();
            if (f != juce::File()) {
                const bool ok = safe->proc_.restoreSram(f);
                safe->showStatusToast(ok ? "Restored 4KB SRAM" : "Invalid SRAM file or ROM not loaded");
                safe->refreshFromProcessorNow();
            }
        });
}

bool OpenAMK3Editor::isInterestedInFileDrag(const juce::StringArray& files) {
    for (const auto& path : files) {
        const juce::File f(path);
        if (f.isDirectory()
            || f.hasFileExtension(".syx;.zip;.bin;.rom;.sram")) {
            return true;
        }
    }
    return false;
}

void OpenAMK3Editor::fileDragEnter(const juce::StringArray&, int, int) {
    dragOver_ = true;
    repaint();
}

void OpenAMK3Editor::fileDragExit(const juce::StringArray&) {
    dragOver_ = false;
    repaint();
}

void OpenAMK3Editor::filesDropped(const juce::StringArray& files, int, int) {
    dragOver_ = false;
    for (const auto& path : files) {
        const juce::File f(path);
        juce::String msg;
        if (f.hasFileExtension(".syx")) {
            if (proc_.importSysexFile(f, msg, false)) {
                showStatusToast(msg);
            }
        } else if (proc_.loadRomFileOrDir(f, msg)) {
            showStatusToast(msg);
            break;
        } else if (f.hasFileExtension(".zip") && proc_.importSysexFile(f, msg, false)) {
            showStatusToast(msg);
        }
    }
    if (patchBrowser_ && patchBrowser_->isVisible())
        patchBrowser_->reload();
    refreshFromProcessorNow();
    repaint();
}

void OpenAMK3Editor::focusLost(FocusChangeType) {
    releaseAllQwertyNotes();
}

void OpenAMK3Editor::releaseAllQwertyNotes() {
    for (size_t i = 0u; i < qwertyHeld_.size(); ++i) {
        if (qwertyHeld_[i]) {
            qwertyHeld_[i] = false;
            proc_.sendUiNoteOff(60 + static_cast<int>(i));
        }
    }
}

void OpenAMK3Editor::syncQwertyKeys(const std::function<bool(int)>& isKeyDownFn,
                                    juce::ModifierKeys mods,
                                    bool forceEnable)
{
    const bool modalOrTextActive = !forceEnable
        && ((patchBrowser_ && patchBrowser_->isVisible())
            || (settingsDialog_ && settingsDialog_->isVisible())
            || juce::ModalComponentManager::getInstance()->getNumModalComponents() > 0
            || dynamic_cast<juce::TextEditor*>(juce::Component::getCurrentlyFocusedComponent()) != nullptr);
    const bool enabled = !modalOrTextActive
                      && (forceEnable
                          || proc_.extendedSettings().qwertyCaptureEnabled
                          || (proc_.wrapperType == juce::AudioProcessor::wrapperType_Standalone));
    if (!enabled || mods.isCommandDown() || mods.isCtrlDown() || mods.isAltDown()) {
        releaseAllQwertyNotes();
        return;
    }

    for (size_t i = 0u; i < 25u; ++i) {
        const bool down = isKeyDownFn(kQwertyKeys[i]);
        if (down && !qwertyHeld_[i]) {
            qwertyHeld_[i] = true;
            proc_.sendUiNoteOn(60 + static_cast<int>(i), 100);
        } else if (!down && qwertyHeld_[i]) {
            qwertyHeld_[i] = false;
            proc_.sendUiNoteOff(60 + static_cast<int>(i));
        }
    }
}

bool OpenAMK3Editor::keyPressed(const juce::KeyPress& key) {
    const bool textFocused = dynamic_cast<juce::TextEditor*>(juce::Component::getCurrentlyFocusedComponent()) != nullptr;
    const bool modalOpen = juce::ModalComponentManager::getInstance()->getNumModalComponents() > 0;
    const bool browserOpen = patchBrowser_ && patchBrowser_->isVisible();
    const bool settingsOpen = settingsDialog_ && settingsDialog_->isVisible();

    if (key.getKeyCode() == juce::KeyPress::escapeKey) {
        if (proc_.midiCc().isLearning()) {
            proc_.midiCc().cancelLearn();
            return true;
        }
        if (browserOpen) {
            closePatchBrowser();
            return true;
        }
        if (settingsOpen) {
            closeSettingsDialog();
            return true;
        }
        if (!textFocused && !modalOpen) {
            proc_.triggerPanic();
            releaseAllQwertyNotes();
            showStatusToast("MIDI Panic - All Sound Off");
            return true;
        }
        return false;
    }

    if ((key.getModifiers().isCommandDown() || key.getModifiers().isCtrlDown())
        && !textFocused && !modalOpen && !browserOpen && !settingsOpen) {
        if (key.getKeyCode() == 'Z' || key.getKeyCode() == 'z'
            || key.getTextCharacter() == 'Z' || key.getTextCharacter() == 'z') {
            if (key.getModifiers().isShiftDown())
                proc_.redoEdit();
            else
                proc_.undoEdit();
            refreshFromProcessorNow();
            return true;
        }
    }
    return false;
}

bool OpenAMK3Editor::keyStateChanged(bool) {
    if (hasKeyboardFocus(true)) {
        syncQwertyKeys([](int kc) { return juce::KeyPress::isKeyCurrentlyDown(kc); },
                       juce::ModifierKeys::getCurrentModifiersRealtime(),
                       false);
    }
    return false;
}

} // namespace k3_plugin
