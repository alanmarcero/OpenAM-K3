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
    cb.onPrevPatch = [&proc]() { proc.stepPatch(-1); };
    cb.onNextPatch = [&proc]() { proc.stepPatch(1); };
    cb.onUndo = [&proc]() { proc.undoEdit(); };
    cb.onRedo = [&proc]() { proc.redoEdit(); };
    cb.onSelectAb = [&proc](int slot) { proc.selectAbSlot(slot); };
    cb.onCopyAb = [&proc]() { proc.copyAbSlot(); };
    cb.onPanic = [&proc]() { proc.triggerPanic(); };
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
    cb.onTogglePostFx = [&proc]() {
        auto s = proc.extendedSettings();
        s.rt.postFx.enabled = !s.rt.postFx.enabled;
        proc.applyExtendedSettings(s);
    };
    cb.onZoomSelected = [&ed](float scale) { ed.setZoomScale(scale); };
    cb.onToggleKeyboard = [&ed]() { ed.setKeybedVisible(!ed.isKeybedVisible()); };
    cb.onOpenSettings = [&ed]() { ed.openSettingsDialog(); };
    cb.onRenderWav = [&proc]() { return proc.renderPreviewWavFile(); };
    return cb;
}

} // namespace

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
                 "Expand or collapse the 128-Harmonic User Additive Wave #32 Drawbar Editor (1180x760 <-> 1180x940)",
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

    setResizable(true, true);
    updateWindowBounds(userScale_);
    refreshFromProcessorNow();
    startTimerHz(30);
}

OpenAMK3Editor::~OpenAMK3Editor() {
    stopTimer();
    releaseAllQwertyNotes();
    keybed_.releaseMouseNotes();
    loadRomBtn_.setLookAndFeel(nullptr);
    importSyxBtn_.setLookAndFeel(nullptr);
    saveSyxBtn_.setLookAndFeel(nullptr);
    dacBtn_.setLookAndFeel(nullptr);
    additiveToggleBtn_.setLookAndFeel(nullptr);
    initBtn_.setLookAndFeel(nullptr);
}

int OpenAMK3Editor::currentLogicalHeight() const noexcept {
    int h = kToolbarH + kUtilityBarH + kHardwareH + kStudioDeckH; // 624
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
    const int logH = currentLogicalHeight();
    constrainer_.setFixedAspectRatio(double(kLogicalW) / double(logH));
    constrainer_.setSizeLimits(juce::roundToInt(kLogicalW * 0.5f),
                               juce::roundToInt(logH * 0.5f),
                               juce::roundToInt(kLogicalW * 2.0f),
                               juce::roundToInt(logH * 2.0f));
    setConstrainer(&constrainer_);
    setSize(juce::roundToInt(float(kLogicalW) * desiredScale),
            juce::roundToInt(float(logH) * desiredScale));
}

void OpenAMK3Editor::resized() {
    const int logH = currentLogicalHeight();
    stage_.setBounds(0, 0, kLogicalW, logH);
    const float sx = float(getWidth()) / float(kLogicalW);
    const float sy = float(getHeight()) / float(logH);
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

    const juce::Rectangle<int> overlayArea(24, kToolbarH + 8, kLogicalW - 48, logH - kToolbarH - 16);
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
    additiveToggleBtn_.setButtonText(additiveExpanded_ ? "ADDITIVE DECK ^" : "ADDITIVE DECK v");

    static constexpr const char* kFoot[3] = {"16'", "8'", "4'"};
    const juce::String nextSummary =
        "DWM1:" + juce::String(snap.patch.osc1Wave).paddedLeft('0', 2) + " "
        + k3::waveDisplayName(snap.patch.osc1Wave)
        + "[" + kFoot[std::clamp<int>(snap.patch.osc1Range, 0, 2)] + "]  |  "
        + "DWM2:" + juce::String(snap.patch.osc2Wave).paddedLeft('0', 2) + " "
        + k3::waveDisplayName(snap.patch.osc2Wave)
        + "  |  SSM2044:" + juce::String(snap.patch.vcfCutoff)
        + "  " + k3::chorusDisplayName(snap.patch.chorus);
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
        cb.onSavePatch = [this](const juce::String& name, const juce::String& cat) {
            proc_.saveCurrentPatchToUserBank(name, cat, false);
            showStatusToast("Saved Tone: " + name);
        };
        cb.onSavePatchAs = [this](const juce::String& name, const juce::String& cat) {
            proc_.saveCurrentPatchToUserBank(name, cat, true);
            showStatusToast("Saved Tone As: " + name);
        };
        cb.onRevertPatch = [this]() { proc_.revertCurrentPatch(); };
        cb.onInitPatch = [this]() { proc_.loadInitPatch(); };
        cb.onMutatePatch = [this](float amt) { proc_.loadMutatedPatch(amt); };
        cb.onImportFiles = [this]() { browseImportSysex(false); };
        cb.onExportSyx = [this]() { browseSaveSysex(); };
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
        stage_.addAndMakeVisible(*patchBrowser_);
        layoutStage();
    }
    patchBrowser_->setVisible(true);
    patchBrowser_->toFront(true);
}

void OpenAMK3Editor::closePatchBrowser() {
    if (patchBrowser_)
        patchBrowser_->setVisible(false);
}

void OpenAMK3Editor::openSettingsDialog(int /*initialTabIndex*/) {
    closePatchBrowser();
    settingsDialog_.reset();

    suite::ExtendedSettingsDialog::Callbacks cb;
    cb.onSettingsChanged = [this](const suite::ExtendedSettings& s) {
        proc_.applyExtendedSettings(s);
        const auto tbTheme = suite::ToolbarTheme::forTheme(s.theme, juce::Colour(0xff24c6c9));
        toolbar_.setTheme(tbTheme);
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
    cb.onClose = [this]() { closeSettingsDialog(); };

    const auto hwInfo = proc_.buildHardwareRomInfo(
        [this]() { browseLoadRom(); },
        [this]() { browseBackupSram(); },
        [this]() { browseRestoreSram(); });

    settingsDialog_ = std::make_unique<suite::ExtendedSettingsDialog>(
        proc_.extendedSettings(),
        &proc_.midiCc(),
        &proc_.mtsClient(),
        hwInfo,
        std::move(cb),
        "OpenAM-K3");
    settingsDialog_->setTheme(suite::ToolbarTheme::forTheme(proc_.extendedSettings().theme, juce::Colour(0xff24c6c9)));
    stage_.addAndMakeVisible(*settingsDialog_);
    layoutStage();
    settingsDialog_->toFront(true);
}

void OpenAMK3Editor::closeSettingsDialog() {
    if (settingsDialog_)
        settingsDialog_->setVisible(false);
}

void OpenAMK3Editor::browseLoadRom() {
    fileChooser_ = std::make_unique<juce::FileChooser>(
        "Select K3 / K3m Hardware ROM Archive (.zip) or ROM File (.bin / .rom)",
        juce::File::getSpecialLocation(juce::File::userDocumentsDirectory),
        "*.zip;*.bin;*.rom;*.BIN;*.ROM");
    fileChooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles
                              | juce::FileBrowserComponent::canSelectDirectories,
        [this](const juce::FileChooser& fc) {
            const auto f = fc.getResult();
            if (f == juce::File())
                return;
            juce::String msg;
            if (proc_.loadRomFileOrDir(f, msg)) {
                showStatusToast(msg);
                if (settingsDialog_ && settingsDialog_->isVisible())
                    openSettingsDialog();
            } else {
                showStatusToast(msg);
            }
            refreshFromProcessorNow();
        });
}

void OpenAMK3Editor::browseImportSysex(bool toCartridge) {
    fileChooser_ = std::make_unique<juce::FileChooser>(
        toCartridge ? "Load K3 50-Tone Cartridge SysEx (.syx)" : "Import K3 / K3m SysEx (.syx)",
        juce::File::getSpecialLocation(juce::File::userDocumentsDirectory),
        "*.syx;*.SYX");
    fileChooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [this, toCartridge](const juce::FileChooser& fc) {
            const auto f = fc.getResult();
            if (f == juce::File())
                return;
            juce::String msg;
            proc_.importSysexFile(f, msg, toCartridge);
            showStatusToast(msg);
            refreshFromProcessorNow();
        });
}

void OpenAMK3Editor::browseSaveSysex() {
    juce::PopupMenu m;
    m.addItem(1, "Export Current Single Tone + Additive Wave (.syx)");
    m.addItem(2, "Export 50-Tone Bulk Bank + Additive Wave (.syx)");
    m.addItem(3, "Export Full 128-Harmonic Additive Wave (.syx)");
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&saveSyxBtn_),
        [this](int sel) {
            if (sel <= 0)
                return;
            const juce::String defName = (sel == 2) ? "OpenAM_K3_Bank.syx"
                                       : ((sel == 3) ? "OpenAM_K3_Wave32.syx"
                                                     : (juce::File::createLegalFileName(proc_.currentDisplayPatchName()) + ".syx"));
            fileChooser_ = std::make_unique<juce::FileChooser>(
                "Export K3 SysEx (.syx)",
                juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile(defName),
                "*.syx");
            fileChooser_->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
                [this, sel](const juce::FileChooser& fc) {
                    auto f = fc.getResult();
                    if (f == juce::File())
                        return;
                    if (!f.hasFileExtension(".syx"))
                        f = f.withFileExtension(".syx");
                    const bool ok = (sel == 2) ? proc_.exportCurrentBankSysex(f)
                                  : ((sel == 3) ? proc_.exportAdditiveWaveSysex(f)
                                                : proc_.exportCurrentPatchSysex(f));
                    showStatusToast(ok ? ("Exported " + f.getFileName()) : "Failed to export SysEx");
                });
        });
}

void OpenAMK3Editor::browseBackupSram() {
    fileChooser_ = std::make_unique<juce::FileChooser>(
        "Backup K3 8031 4KB NVRAM (.sram)",
        juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile("OpenAM_K3_NVRAM.sram"),
        "*.sram;*.bin");
    fileChooser_->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
        [this](const juce::FileChooser& fc) {
            const auto f = fc.getResult();
            if (f != juce::File())
                showStatusToast(proc_.backupSram(f) ? "Backed up 4KB SRAM" : "Load Hardware ROM before SRAM backup");
        });
}

void OpenAMK3Editor::browseRestoreSram() {
    fileChooser_ = std::make_unique<juce::FileChooser>(
        "Restore K3 8031 4KB NVRAM (.sram)",
        juce::File::getSpecialLocation(juce::File::userDocumentsDirectory),
        "*.sram;*.bin");
    fileChooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [this](const juce::FileChooser& fc) {
            const auto f = fc.getResult();
            if (f != juce::File()) {
                const bool ok = proc_.restoreSram(f);
                showStatusToast(ok ? "Restored 4KB SRAM" : "Invalid SRAM file or ROM not loaded");
                refreshFromProcessorNow();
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
                break;
            }
        } else if (proc_.loadRomFileOrDir(f, msg)) {
            showStatusToast(msg);
            break;
        }
    }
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
    const bool enabled = forceEnable
                      || proc_.extendedSettings().qwertyCaptureEnabled
                      || (proc_.wrapperType == juce::AudioProcessor::wrapperType_Standalone);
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
    if (key.getKeyCode() == juce::KeyPress::escapeKey) {
        if (patchBrowser_ && patchBrowser_->isVisible()) {
            closePatchBrowser();
            return true;
        }
        if (settingsDialog_ && settingsDialog_->isVisible()) {
            closeSettingsDialog();
            return true;
        }
        proc_.triggerPanic();
        showStatusToast("MIDI Panic - All Sound Off");
        return true;
    }

    if (key.getModifiers().isCommandDown()) {
        if (key.getKeyCode() == 'Z' || key.getKeyCode() == 'z') {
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
