// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "plugin/PluginProcessor.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>

namespace k3_ui {

// Twin Glowing 7-Segment LED Bezel matching the 1986 K3 / K3m center display window:
//   - Left 4-digit warm red-orange 7-segment display: TONE (e.g. "I-01" or "C-12") + patch title
//   - Right 6-digit bright cyan-amber 7-segment display: PARAMETER # & VALUE (e.g. "10  62") + live unit text
class K3LedDisplay final : public juce::Component,
                           public juce::SettableTooltipClient {
public:
    K3LedDisplay();

    std::function<void()> onToneClicked;
    std::function<void(int delta)> onParamWheel;

    void updateFromSnapshot(const k3_plugin::UiSnapshot& snap);
    void setScrollWheelEnabled(bool en) noexcept { scrollEnabled_ = en; }
    void paint(juce::Graphics& g) override;
    void mouseDown(const juce::MouseEvent& e) override;
    void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override;

private:
    static uint8_t charTo7SegMask(char c) noexcept;
    static void draw7SegDigit(juce::Graphics& g,
                              juce::Rectangle<float> box,
                              uint8_t segMask,
                              juce::Colour litCol,
                              juce::Colour dimCol);

    std::array<char, 5> leftChars_{'I', '-', '0', '1', '\0'};
    std::array<char, 7> rightChars_{'1', '0', ' ', ' ', '6', '2', '\0'};
    juce::String patchName_{"01 Prism Brass"};
    juce::String bankName_{"Alan M Bank A"};
    juce::String paramReadout_{"10 VCF CUTOFF : 62"};
    bool romLoaded_ = false;
    bool midiActive_ = false;
    bool scrollEnabled_ = true;
};

} // namespace k3_ui
