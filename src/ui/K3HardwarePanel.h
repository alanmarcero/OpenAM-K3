// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "plugin/PluginProcessor.h"
#include "suite/AnalogUnisonStrip.h"
#include "ui/K3Fonts.h"
#include "ui/K3LedDisplay.h"

#include <juce_gui_basics/juce_gui_basics.h>
#include <array>
#include <functional>
#include <memory>

namespace k3_ui {

// Machined Brushed-Metal 1986 K3 Alpha Dial with recessed finger dimple.
class K3AlphaDial final : public juce::Component,
                          public juce::SettableTooltipClient {
public:
    K3AlphaDial();

    std::function<void(int deltaSteps)> onStep;
    std::function<void()> onDoubleClickReset;
    std::function<void(const juce::MouseEvent&)> onContextMenu;

    void setAngleRadians(float angleRad) noexcept;
    void setScrollWheelEnabled(bool en) noexcept { scrollEnabled_ = en; }
    void paint(juce::Graphics& g) override;
    void mouseDown(const juce::MouseEvent& e) override;
    void mouseDrag(const juce::MouseEvent& e) override;
    void mouseUp(const juce::MouseEvent& e) override;
    void mouseDoubleClick(const juce::MouseEvent& e) override;
    void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override;

private:
    float angleRad_ = 0.0f;
    float dragAccumPx_ = 0.0f;
    float lastDragY_ = 0.0f;
    bool menuGesture_ = false;
    bool dragging_ = false;
    bool scrollEnabled_ = true;
};

// Upper 1986 K3 Hardware Fascia (1180 x 236):
//   - Brushed dark charcoal-slate anodized aluminum faceplate with teal-cyan & warm amber pin-striping
//   - OPENAM K3 geometric emblem + 6 glowing voice activity LEDs
//   - Panel Volume & Stereo BBD Chorus hardware slide potentiometers
//   - INTERNAL / CART / PORTA / SOLO / WRITE tactile membrane pads + AnalogUnisonStrip
//   - Center Twin 7-Segment LED Bezel + BANK A..E & TONE 1..10 tactile membrane matrix
//   - Right PARAM SELECT group quick-jump tiles (OSC 1 | OSC 2 | MIX | VCF | VCA | LFO | CHORUS),
//     < PARAM / PARAM >, - DEC / + INC, and Machined Brushed-Metal Alpha Dial
class K3HardwarePanel final : public juce::Component {
public:
    static constexpr int kPanelW = 1180;
    static constexpr int kPanelH = 236;

    explicit K3HardwarePanel(k3_plugin::OpenAMK3Processor& processor);
    ~K3HardwarePanel() override;

    std::function<void()> onOpenPatchBrowser;
    std::function<void()> onWritePatchRequested;
    std::function<void(const juce::String& paramId, juce::Component& anchor)> onParamContextMenu;
    std::function<void(const std::vector<juce::String>& paramIds, juce::Component& anchor)> onParamGroupContextMenu;

    void updateFromSnapshot(const k3_plugin::UiSnapshot& snap);
    void setScrollWheelEnabled(bool enabled);
    suite::AnalogUnisonStrip& unisonStrip() noexcept { return unisonStrip_; }

    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    class HardwareLaf final : public juce::LookAndFeel_V4 {
    public:
        void drawButtonBackground(juce::Graphics& g, juce::Button& b, const juce::Colour& bg,
                                  bool hover, bool down) override;
        juce::Font getTextButtonFont(juce::TextButton& b, int buttonHeight) override;
        void drawLinearSlider(juce::Graphics& g, int x, int y, int w, int h,
                              float sliderPos, float minSliderPos, float maxSliderPos,
                              juce::Slider::SliderStyle style, juce::Slider& slider) override;
    };

    struct GuardedSlider final : juce::Slider {
        std::function<void(const juce::MouseEvent&)> onContextMenu;
        std::function<bool()> isLocked;
        std::function<void()> onResetDefault;
        void mouseDown(const juce::MouseEvent& e) override {
            menuGesture_ = e.mods.isPopupMenu() || e.mods.isAltDown();
            if (menuGesture_) {
                if (onContextMenu)
                    onContextMenu(e);
                return;
            }
            if (isLocked && isLocked())
                return;
            if ((e.mods.isCommandDown() || e.mods.isCtrlDown()) && onResetDefault) {
                onResetDefault();
                return;
            }
            juce::Slider::mouseDown(e);
        }
        void mouseDrag(const juce::MouseEvent& e) override {
            if (!menuGesture_ && !(isLocked && isLocked()))
                juce::Slider::mouseDrag(e);
        }
        void mouseUp(const juce::MouseEvent& e) override {
            if (!menuGesture_)
                juce::Slider::mouseUp(e);
        }
        void mouseDoubleClick(const juce::MouseEvent& e) override {
            if (e.mods.isPopupMenu() || e.mods.isAltDown() || (isLocked && isLocked()))
                return;
            if (onResetDefault) {
                onResetDefault();
                return;
            }
            juce::Slider::mouseDoubleClick(e);
        }
        bool menuGesture_ = false;
    };

    void selectParamGroup(int groupIdx);
    void stepParamCursor(int dir);

    k3_plugin::OpenAMK3Processor& proc_;
    HardwareLaf hwLaf_;

    K3LedDisplay ledDisplay_;
    GuardedSlider panelVolSlider_;
    GuardedSlider panelChorusSlider_;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> volAttach_;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> chorusAttach_;

    GuardedButton internalBtn_{"INTERNAL"};
    GuardedButton cartBtn_{"CARTRIDGE"};
    GuardedButton portaBtn_{"PORTA"};
    GuardedButton soloBtn_{"SOLO"};
    GuardedButton writeBtn_{"WRITE"};

    suite::AnalogUnisonStrip unisonStrip_;

    std::array<GuardedButton, 5> bankBtns_;
    std::array<GuardedButton, 10> toneBtns_;
    std::array<GuardedButton, 7> groupBtns_;

    GuardedButton paramPrevBtn_{"< PARAM"};
    GuardedButton paramNextBtn_{"PARAM >"};
    GuardedButton valDecBtn_{"- DEC"};
    GuardedButton valIncBtn_{"+ INC"};
    K3AlphaDial alphaDial_;

    std::array<float, 6> voiceLevels_{};
    int activeBank0to4_ = 0;
    int activeTone0to9_ = 0;
    int activeParamNum_ = 10;
    int panelVolPct_ = 85;
    int chorusMode_ = 1;
    bool cartActive_ = false;
    bool portaActive_ = false;
    bool soloActive_ = false;
};

} // namespace k3_ui
