// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "plugin/PluginProcessor.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <array>

namespace k3_ui {

// Bottom Performance Deck (1180 x 136):
//   - 3D Ribbed Pitch Bend Wheel (spring-return to center 8192) & Mod Wheel (0..127)
//   - 61-Key (C1..C6, MIDI notes 36..96) Velocity & Channel/Poly Aftertouch Keyboard
class K3Keybed final : public juce::Component {
public:
    static constexpr int kBedW = 1180;
    static constexpr int kBedH = 136;

    explicit K3Keybed(k3_plugin::OpenAMK3Processor& processor);

    void updateFromSnapshot(const k3_plugin::UiSnapshot& snap);
    void releaseMouseNotes();
    juce::Component& keysComponent() noexcept { return keysCanvas_; }

    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    class WheelControl final : public juce::Component,
                               public juce::SettableTooltipClient {
    public:
        WheelControl(const juce::String& label, bool springCenter, juce::Colour accent);

        std::function<void(float norm01)> onValueChanged;

        void setNormalizedValue(float norm01) noexcept;
        void releaseDrag();
        void paint(juce::Graphics& g) override;
        void mouseDown(const juce::MouseEvent& e) override;
        void mouseDrag(const juce::MouseEvent& e) override;
        void mouseUp(const juce::MouseEvent& e) override;
        void mouseDoubleClick(const juce::MouseEvent& e) override;

    private:
        void applyMouseY(float y);

        juce::String label_;
        bool springCenter_ = false;
        juce::Colour accent_;
        float norm_ = 0.5f;
        bool dragging_ = false;
    };

    class KeysCanvas final : public juce::Component,
                             public juce::SettableTooltipClient {
    public:
        static constexpr int kFirstNote = 36; // C1
        static constexpr int kLastNote  = 96; // C6 (61 keys, 36 white keys)

        explicit KeysCanvas(k3_plugin::OpenAMK3Processor& proc);

        void setHeldMasks(uint64_t lo, uint64_t hi) noexcept;
        void releaseActiveMouseNote();

        void paint(juce::Graphics& g) override;
        void mouseDown(const juce::MouseEvent& e) override;
        void mouseDrag(const juce::MouseEvent& e) override;
        void mouseUp(const juce::MouseEvent& e) override;

    private:
        static bool isBlackKey(int midiNote) noexcept;
        int noteAtPoint(juce::Point<float> pt, int& outVelocity) const noexcept;
        bool isNoteLit(int midiNote) const noexcept;

        k3_plugin::OpenAMK3Processor& proc_;
        uint64_t heldLo_ = 0u;
        uint64_t heldHi_ = 0u;
        int mouseNote_ = -1;
        bool leftDragging_ = false;
    };

    k3_plugin::OpenAMK3Processor& proc_;
    WheelControl pitchWheel_;
    WheelControl modWheel_;
    KeysCanvas keysCanvas_;
};

} // namespace k3_ui
