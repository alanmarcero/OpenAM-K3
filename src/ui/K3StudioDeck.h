// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "plugin/K3Params.h"
#include "plugin/PluginProcessor.h"
#include "ui/K3Fonts.h"

#include <juce_gui_basics/juce_gui_basics.h>
#include <array>
#include <functional>
#include <memory>
#include <vector>

namespace k3_ui {

// Precision Studio Rotary Knob / Switch Cell bound directly to one APVTS K3 parameter.
class K3StudioKnob final : public juce::Component,
                           public juce::SettableTooltipClient {
public:
    K3StudioKnob(k3_plugin::OpenAMK3Processor& proc,
                 const k3_params::Spec& spec,
                 juce::Colour accentCol);
    ~K3StudioKnob() override;

    std::function<void(const juce::String& paramId, juce::Component& anchor)> onContextMenu;
    std::function<void(int k3ParamNum)> onSelected;

    const k3_params::Spec& spec() const noexcept { return spec_; }
    void syncFromState(int activeCursorParamNum, bool showCcBadge);

    void paint(juce::Graphics& g) override;
    void mouseDown(const juce::MouseEvent& e) override;
    void mouseDrag(const juce::MouseEvent& e) override;
    void mouseUp(const juce::MouseEvent& e) override;
    void mouseDoubleClick(const juce::MouseEvent& e) override;
    void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override;

private:
    k3_plugin::OpenAMK3Processor& proc_;
    k3_params::Spec spec_;
    juce::RangedAudioParameter* param_ = nullptr;
    juce::Colour accent_;

    int cachedVal_ = 0;
    int ccNum_ = -1;
    bool locked_ = false;
    bool isCursorActive_ = false;
    bool dragging_ = false;
    bool gestureOpen_ = false;
    bool menuGesture_ = false;
    float dragLastY_ = 0.0f;
    float dragNormAccum_ = 0.0f;
};

// Live Phosphor Stereo Output & Dual-Oscillator Wavetable Oscilloscope (262 x 102).
class K3ScopeDisplay final : public juce::Component,
                             public juce::SettableTooltipClient {
public:
    K3ScopeDisplay();
    void updateFromSnapshot(const k3_plugin::UiSnapshot& snap);
    void paint(juce::Graphics& g) override;

private:
    std::array<float, 256> scope_{};
    std::array<float, 128> osc1Wave_{};
    std::array<float, 128> osc2Wave_{};
    uint8_t osc1Idx_ = 30;
    uint8_t osc2Idx_ = 30;
};

// Middle Knob-Per-Function Studio Programmer Deck (1180 x 332):
//   Exposes all 39 K3 synthesis parameters in 3 non-overlapping rows (11 + 14 + 14) + Live Oscilloscope.
class K3StudioDeck final : public juce::Component {
public:
    static constexpr int kDeckW = 1180;
    static constexpr int kDeckH = 332;

    explicit K3StudioDeck(k3_plugin::OpenAMK3Processor& processor);

    std::function<void(const juce::String& paramId, juce::Component& anchor)> onParamContextMenu;

    void updateFromSnapshot(const k3_plugin::UiSnapshot& snap, bool showCcBadges);
    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    struct SectionBox {
        juce::String title;
        juce::Colour accent;
        juce::Rectangle<float> bounds;
    };

    k3_plugin::OpenAMK3Processor& proc_;
    std::vector<std::unique_ptr<K3StudioKnob>> knobs_;
    K3ScopeDisplay scopeDisplay_;
    std::vector<SectionBox> sections_;
};

// Interactive 128-Harmonic User Additive Wave (#32) Drawbar Editor Deck (1180 x 180).
class K3AdditiveDeck final : public juce::Component {
public:
    static constexpr int kDeckW = 1180;
    static constexpr int kDeckH = 180;

    explicit K3AdditiveDeck(k3_plugin::OpenAMK3Processor& processor);
    ~K3AdditiveDeck() override;

    void updateFromSnapshot(const k3_plugin::UiSnapshot& snap);
    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    class DrawbarCanvas final : public juce::Component,
                                public juce::TooltipClient {
    public:
        explicit DrawbarCanvas(k3_plugin::OpenAMK3Processor& proc);

        void setHighBank(bool highBank) noexcept;
        bool isHighBank() const noexcept { return highBank_; }
        void setHarmonics(const k3::AdditiveHarmonics& h) noexcept;

        juce::String getTooltip() override;
        void paint(juce::Graphics& g) override;
        void mouseMove(const juce::MouseEvent& e) override;
        void mouseExit(const juce::MouseEvent& e) override;
        void mouseDown(const juce::MouseEvent& e) override;
        void mouseDrag(const juce::MouseEvent& e) override;
        void mouseUp(const juce::MouseEvent& e) override;

    private:
        void applyPoint(juce::Point<float> pt, bool zeroOut);
        int barIndexAtX(float x) const noexcept;
        uint8_t levelAtY(float y) const noexcept;

        k3_plugin::OpenAMK3Processor& proc_;
        k3::AdditiveHarmonics harmonics_{};
        bool highBank_ = false;
        int hoveredBar_ = -1;
        bool dragging_ = false;
        bool rightZeroDrag_ = false;
    };

    class WavePreviewBox final : public juce::Component,
                                 public juce::SettableTooltipClient {
    public:
        WavePreviewBox();
        void update(const std::array<float, 128>& wave, const k3::AdditiveHarmonics& harms);
        void paint(juce::Graphics& g) override;

    private:
        std::array<float, 128> wave_{};
        int activePartials_ = 0;
    };

    void assignWave32ToOsc(const char* oscParamId);

    k3_plugin::OpenAMK3Processor& proc_;
    juce::LookAndFeel_V4 deckLaf_;

    GuardedButton bankLowBtn_{"LOW H1..64"};
    GuardedButton bankHighBtn_{"HIGH H65..128"};
    GuardedButton sawBtn_{"SAW"};
    GuardedButton sqrBtn_{"SQUARE"};
    GuardedButton bellBtn_{"BELL"};
    GuardedButton vocalBtn_{"VOCAL"};
    GuardedButton organBtn_{"ORGAN"};
    GuardedButton metalBtn_{"METAL"};
    GuardedButton clearBtn_{"CLEAR"};
    GuardedButton useOsc1Btn_{"-> OSC 1"};
    GuardedButton useOsc2Btn_{"-> OSC 2"};

    DrawbarCanvas drawbars_;
    WavePreviewBox previewBox_;
};

} // namespace k3_ui
