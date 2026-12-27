// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "plugin/PluginProcessor.h"
#include "suite/ExtendedSettingsDialog.h"
#include "suite/PatchBrowserComponent.h"
#include "suite/SuiteToolbar.h"
#include "ui/K3Fonts.h"
#include "ui/K3HardwarePanel.h"
#include "ui/K3Keybed.h"
#include "ui/K3StudioDeck.h"

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <functional>
#include <memory>

namespace k3_plugin {

class OpenAMK3Editor final : public juce::AudioProcessorEditor,
                             public juce::FileDragAndDropTarget,
                             private juce::Timer {
public:
    static constexpr int kLogicalW      = 1180;
    static constexpr int kToolbarH      = suite::SuiteToolbar::kBarHeight; // 30
    static constexpr int kUtilityBarH   = 26;                              // y = 30..56
    static constexpr int kHardwareH     = k3_ui::K3HardwarePanel::kPanelH; // 236 (y = 56..292)
    static constexpr int kStudioDeckH   = k3_ui::K3StudioDeck::kDeckH;     // 332 (y = 292..624)
    static constexpr int kAdditiveDeckH = k3_ui::K3AdditiveDeck::kDeckH;   // 180 (y = 624..804 when expanded)
    static constexpr int kKeybedH       = k3_ui::K3Keybed::kBedH;          // 136
    static constexpr int kFooterH       = 20;
    static constexpr int kStandardH     = kToolbarH + kUtilityBarH + kHardwareH + kStudioDeckH + kKeybedH + kFooterH; // 780
    static constexpr int kExpandedH     = kStandardH + kAdditiveDeckH;                                                 // 960

    explicit OpenAMK3Editor(OpenAMK3Processor& processor);
    ~OpenAMK3Editor() override;

    void setAdditiveExpanded(bool expanded);
    bool isAdditiveExpanded() const noexcept { return additiveExpanded_; }
    void setKeybedVisible(bool visible);
    bool isKeybedVisible() const noexcept { return keybedVisible_; }
    void setZoomScale(float scale);
    int currentLogicalHeight() const noexcept;
    void refreshFromProcessorNow();

    void openPatchBrowser();
    void closePatchBrowser();
    void openSettingsDialog(int initialTabIndex = -1);
    void closeSettingsDialog();
    void setSettingsTabIndex(int idx);
    void releaseAllQwertyNotes();

    // Test & screenshot accessors
    juce::Component& stageComponent() noexcept { return stage_; }
    suite::SuiteToolbar& toolbar() noexcept { return toolbar_; }
    k3_ui::K3HardwarePanel& hardwarePanel() noexcept { return hardwarePanel_; }
    k3_ui::K3StudioDeck& studioDeck() noexcept { return studioDeck_; }
    k3_ui::K3AdditiveDeck& additiveDeck() noexcept { return additiveDeck_; }
    k3_ui::K3Keybed& keybed() noexcept { return keybed_; }
    suite::PatchBrowserComponent* patchBrowser() noexcept { return patchBrowser_.get(); }
    bool isPatchBrowserOpen() const noexcept { return patchBrowser_ != nullptr && patchBrowser_->isVisible(); }

    void syncQwertyKeys(const std::function<bool(int)>& isKeyDownFn,
                        juce::ModifierKeys mods,
                        bool forceEnable = false);

    void paint(juce::Graphics& g) override;
    void paintOverChildren(juce::Graphics& g) override;
    void resized() override;
    void focusLost(FocusChangeType cause) override;
    bool keyPressed(const juce::KeyPress& key) override;
    bool keyStateChanged(bool isKeyDown) override;

    bool isInterestedInFileDrag(const juce::StringArray& files) override;
    void fileDragEnter(const juce::StringArray& files, int x, int y) override;
    void fileDragExit(const juce::StringArray& files) override;
    void filesDropped(const juce::StringArray& files, int x, int y) override;

private:
    class Stage final : public juce::Component {
    public:
        explicit Stage(OpenAMK3Editor& owner) : owner_(owner) { setOpaque(true); }
        void paint(juce::Graphics& g) override { owner_.paintStageBackground(g); }
    private:
        OpenAMK3Editor& owner_;
    };

    class StatusBadge final : public juce::Component,
                              public juce::SettableTooltipClient {
    public:
        StatusBadge();
        void setStatus(bool romLoaded, const juce::String& text);
        void paint(juce::Graphics& g) override;
    private:
        bool romLoaded_ = false;
        juce::String text_{"STANDALONE DSP"};
    };

    class UtilityLaf final : public juce::LookAndFeel_V4 {
    public:
        void drawButtonText(juce::Graphics& g, juce::TextButton& b, bool hover, bool down) override;
    };

    void timerCallback() override;
    void layoutStage();
    void updateWindowBounds(float desiredScale);
    void paintStageBackground(juce::Graphics& g) const;
    void showStatusToast(const juce::String& msg);
    juce::String buildHoveredParamSummary() const;

    void browseLoadRom();
    void browseImportSysex(bool toCartridge = false);
    void browseSaveSysex();
    void browseExportBankById(const juce::String& bankId);
    void browseExportZipPack();
    void browseBackupSram();
    void browseRestoreSram();

    OpenAMK3Processor& proc_;
    UtilityLaf utilityLaf_;
    Stage stage_;
    suite::SuiteToolbar toolbar_;

    StatusBadge engineBadge_;
    k3_ui::GuardedButton loadRomBtn_{"LOAD ROM..."};
    k3_ui::GuardedButton importSyxBtn_{"IMPORT .SYX"};
    k3_ui::GuardedButton saveSyxBtn_{"SAVE .SYX"};
    k3_ui::GuardedButton dacBtn_{"8-BIT DAC: ON"};
    k3_ui::GuardedButton additiveToggleBtn_{"ADDITIVE DECK"};
    k3_ui::GuardedButton initBtn_{"INIT PATCH"};

    k3_ui::K3HardwarePanel hardwarePanel_;
    k3_ui::K3StudioDeck studioDeck_;
    k3_ui::K3AdditiveDeck additiveDeck_;
    k3_ui::K3Keybed keybed_;

    std::unique_ptr<suite::PatchBrowserComponent> patchBrowser_;
    std::unique_ptr<suite::ExtendedSettingsDialog> settingsDialog_;
    std::unique_ptr<juce::FileChooser> fileChooser_;
    std::unique_ptr<juce::TooltipWindow> tooltipWindow_;
    juce::ComponentBoundsConstrainer constrainer_;

    juce::String waveSummaryText_{"OSC1: 30 Sawtooth [16']   |   OSC2: 30 Sawtooth [+2]   |   VCF: SSM2044 24dB/oct"};
    juce::String toastText_;
    int toastTicks_ = 0;
    float userScale_ = 1.0f;
    bool inResizeGuard_ = false;
    bool browserAuditionActive_ = false;
    bool additiveExpanded_ = false;
    bool keybedVisible_ = true;
    bool dragOver_ = false;
    std::array<bool, 25> qwertyHeld_{};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(OpenAMK3Editor)
};

} // namespace k3_plugin
