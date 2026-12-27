// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "suite/AnalogUnisonStrip.h"
#include "sysex/K3Patch.h"

#include <juce_audio_processors/juce_audio_processors.h>
#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

namespace k3_params {

inline constexpr const char* kMasterVolId    = "master_vol";
inline constexpr const char* kAuthenticDacId = "authentic_dac";

struct Spec {
    const char* id;
    const char* name;
    const char* shortLabel;
    const char* section;
    const char* tooltip;
    int k3ParamNum; // 1..39 hardware param number, 101=PortaOn, 102=MonoMode
    int minVal;
    int maxVal;
    int defaultVal;
};

inline const std::vector<Spec>& allSpecs() {
    static const std::vector<Spec> kSpecs = {
        // OSC 1
        {"osc1_wave",        "OSC 1 Wave",         "WAVE 1",   "OSC 1",
         "OSC 1 Digital Waveform (0=Off, 1=Sine, 2=Sawtooth, 3=Square .. 31=Digital, 32=User Additive, 33=White Noise)", 1, 0, 33, 2},
        {"osc1_range",       "OSC 1 Range",        "RANGE",    "OSC 1",
         "OSC 1 Octave Footage Range (16', 8', 4')", 2, 0, 2, 0},
        {"porta_speed",      "Portamento Speed",   "PORTA",    "OSC 1",
         "Portamento pitch glide speed (0..99)", 3, 0, 99, 0},
        {"porta_on",         "Portamento On",      "PORT ON",  "OSC 1",
         "Enable Portamento pitch glide between notes", 101, 0, 1, 0},

        // OSC 2 & MIX / PITCH
        {"osc2_wave",        "OSC 2 Wave",         "WAVE 2",   "OSC 2",
         "OSC 2 Digital Waveform (0=Off, 1=Sine, 2=Sawtooth, 3=Square .. 31=Digital, 32=User Additive, 33=White Noise)", 7, 0, 33, 2},
        {"osc2_coarse",      "OSC 2 Coarse Tune",  "COARSE",   "OSC 2",
         "OSC 2 Coarse Pitch Offset (-24..+24 semitones)", 8, -24, 24, 0},
        {"osc2_fine",        "OSC 2 Fine Tune",    "FINE",     "OSC 2",
         "OSC 2 Fine Detune (-10..+10)", 9, -10, 10, 2},
        {"balance",          "Oscillator Balance", "BALANCE",  "MIX",
         "OSC 1 / OSC 2 Mix Balance (-15=OSC 1 .. +15=OSC 2)", 4, -15, 15, 0},
        {"auto_bend",        "Auto Bend Depth",    "AUTOBEND", "MIX",
         "Pitch Auto-Bend Attack Envelope Depth (-31..+31; time set by Delay)", 6, -31, 31, 0},
        {"pitch_bend_range", "Pitch Bend Range",   "BEND RNG", "MIX",
         "Pitch Bend Wheel Semitone Range (0..12 semitones)", 5, 0, 12, 2},
        {"mono_mode",        "Solo Mono Mode",     "SOLO",     "MIX",
         "Toggle Solo Monophonic Voice Assignment vs 24-Voice Polyphonic Mode", 102, 0, 1, 0},

        // SSM2044 VCF & HPF
        {"vcf_cutoff",       "VCF Cutoff",         "CUTOFF",   "VCF",
         "SSM2044 4-Pole 24 dB/oct Low-Pass Filter Cutoff Frequency (0..99)", 10, 0, 99, 62},
        {"vcf_reso",         "VCF Resonance",      "RESO",     "VCF",
         "SSM2044 Filter Resonance / Self-Oscillation Feedback (0..31)", 11, 0, 31, 4},
        {"low_cut_hpf",      "Low Cut HPF",        "HPF",      "VCF",
         "Post-VCF 1-Pole High-Pass Low-Cut Filter Cutoff (0..31)", 12, 0, 31, 0},
        {"vcf_env",          "VCF Env Depth",      "ENV AMT",  "VCF",
         "VCF ADSR Envelope Modulation Depth (0..31)", 13, 0, 31, 18},
        {"vcf_attack",       "VCF Attack",         "ATTACK",   "VCF",
         "VCF Filter Envelope Attack Time (0..31)", 14, 0, 31, 2},
        {"vcf_decay",        "VCF Decay",          "DECAY",    "VCF",
         "VCF Filter Envelope Decay Time (0..31)", 15, 0, 31, 16},
        {"vcf_sustain",      "VCF Sustain",        "SUSTAIN",  "VCF",
         "VCF Filter Envelope Sustain Level (0..31)", 17, 0, 31, 12},
        {"vcf_release",      "VCF Release",        "RELEASE",  "VCF",
         "VCF Filter Envelope Release Time (0..31)", 18, 0, 31, 12},

        // BA6110 VCA
        {"vca_level",        "VCA Patch Level",    "LEVEL",    "VCA",
         "BA6110 Voice VCA Output Trim Level (0..31)", 19, 0, 31, 28},
        {"vca_attack",       "VCA Attack",         "ATTACK",   "VCA",
         "VCA Amplitude Envelope Attack Time (0..31)", 20, 0, 31, 1},
        {"vca_decay",        "VCA Decay",          "DECAY",    "VCA",
         "VCA Amplitude Envelope Decay Time (0..31)", 21, 0, 31, 18},
        {"vca_sustain",      "VCA Sustain",        "SUSTAIN",  "VCA",
         "VCA Amplitude Envelope Sustain Level (0..31)", 23, 0, 31, 24},
        {"vca_release",      "VCA Release",        "RELEASE",  "VCA",
         "VCA Amplitude Envelope Release Time (0..31)", 24, 0, 31, 11},

        // LFO & DELAY
        {"lfo_shape",        "LFO Waveform",       "SHAPE",    "LFO",
         "LFO Waveform Shape (Tri, Saw Up, Saw Dn, Sqr+, Sqr+/-, S&H, Random Vib)", 25, 0, 6, 0},
        {"lfo_speed",        "LFO Speed",          "SPEED",    "LFO",
         "LFO Oscillation Rate (0..99)", 26, 0, 99, 42},
        {"delay_time",       "LFO & Bend Delay",   "DELAY",    "LFO",
         "LFO Fade-In Delay & Auto-Bend Glide Time (0..31)", 27, 0, 31, 8},
        {"lfo_to_osc",       "LFO to Pitch",       "VIBRATO",  "LFO",
         "LFO Pitch Vibrato Depth to OSC 1 & OSC 2 (0..31)", 28, 0, 31, 0},
        {"lfo_to_vcf",       "LFO to VCF",         "GROWL",    "LFO",
         "LFO Filter Cutoff Growl Depth to SSM2044 VCF (0..31)", 29, 0, 31, 0},
        {"lfo_to_vca",       "LFO to VCA",         "TREMOLO",  "LFO",
         "LFO Amplitude Tremolo Depth to BA6110 VCA (0..31)", 30, 0, 31, 0},

        // TOUCH & KEY TRACKING (6P-16 verified R7 = 31..38)
        {"key_to_vcf",       "Key Follow to VCF",  "KEY>VCF",  "TOUCH",
         "Keyboard Pitch Tracking to SSM2044 VCF Cutoff (0..15)", 31, 0, 15, 8},
        {"key_to_vca",       "Key Scaling to VCA", "KEY>VCA",  "TOUCH",
         "Keyboard Pitch Scaling to BA6110 VCA Level (0..15)", 32, 0, 15, 0},
        {"press_to_bal",     "Pressure to Balance","AT>BAL",   "TOUCH",
         "Channel/Poly Aftertouch Pressure to OSC 1/2 Balance (0..15)", 33, 0, 15, 0},
        {"press_to_vcf",     "Pressure to VCF",    "AT>VCF",   "TOUCH",
         "Channel/Poly Aftertouch Pressure to SSM2044 VCF Cutoff (0..15)", 34, 0, 15, 4},
        {"press_to_vca",     "Pressure to VCA",    "AT>VCA",   "TOUCH",
         "Channel/Poly Aftertouch Pressure to VCA Level (0..15)", 35, 0, 15, 0},
        {"press_to_lfo",     "Pressure to Vibrato","AT>VIB",   "TOUCH",
         "Aftertouch / Mod Wheel Depth to LFO Pitch Vibrato (0..15)", 36, 0, 15, 4},
        {"vel_to_vcf",       "Velocity to VCF",    "VEL>VCF",  "TOUCH",
         "Key Velocity Sensitivity to SSM2044 VCF Cutoff (-15..+15)", 37, -15, 15, 6},
        {"vel_to_vca",       "Velocity to VCA",    "VEL>VCA",  "TOUCH",
         "Key Velocity Sensitivity to BA6110 VCA Amplitude (-15..+15)", 38, -15, 15, 8},

        // STEREO MN3009 BBD CHORUS / ENSEMBLE
        {"chorus",           "Stereo BBD Chorus",  "CHORUS",   "CHORUS",
         "MN3009 Stereo BBD Chorus / Ensemble Mode (Off, Chorus 1..7)", 39, 0, 7, 1},
    };
    return kSpecs;
}

inline juce::String formatSpecValue(const Spec& s, int v) {
    switch (s.k3ParamNum) {
        case 1:
        case 7: {
            const int wi = std::clamp(v, 0, 33);
            if (wi == 0)
                return "00 Off";
            return juce::String(wi).paddedLeft('0', 2) + " " + k3::waveDisplayName(wi);
        }
        case 2: {
            static constexpr const char* kRanges[3] = {"16'", "8'", "4'"};
            return kRanges[std::clamp(v, 0, 2)];
        }
        case 5:
            return juce::String(v) + " st";
        case 8:
            return ((v > 0) ? "+" : "") + juce::String(v) + " st";
        case 25:
            return k3::lfoShapeDisplayName(v);
        case 39:
            return k3::chorusDisplayName(v);
        case 101:
        case 102:
            return (v != 0) ? "ON" : "OFF";
        default:
            if (s.minVal < 0 && v > 0)
                return "+" + juce::String(v);
            return juce::String(v);
    }
}

inline int parseSpecValue(const Spec& s, const juce::String& text) noexcept {
    const auto t = text.trim();
    if (t.isEmpty())
        return s.defaultVal;
    const auto lower = t.toLowerCase();

    if (s.k3ParamNum == 1 || s.k3ParamNum == 7) {
        if (lower == "off" || lower == "00 off")
            return 0;
        for (int wi = 0; wi <= 33; ++wi) {
            const auto full = formatSpecValue(s, wi).toLowerCase();
            if (lower == full || (wi > 0 && lower == juce::String(k3::waveDisplayName(wi)).toLowerCase()))
                return wi;
        }
        if (t.containsOnly("0123456789-+"))
            return std::clamp(t.getIntValue(), 0, 33);
        for (int wi = 1; wi <= 33; ++wi) {
            if (lower.contains(juce::String(k3::waveDisplayName(wi)).toLowerCase()))
                return wi;
        }
        return std::clamp(t.getIntValue(), 0, 33);
    }
    if (s.k3ParamNum == 2) {
        if (lower == "16'" || lower == "16") return 0;
        if (lower == "8'"  || lower == "8")  return 1;
        if (lower == "4'"  || lower == "4")  return 2;
        return std::clamp(t.getIntValue(), 0, 2);
    }
    if (s.k3ParamNum == 25) {
        for (int i = 0; i <= 6; ++i) {
            const auto disp = juce::String(k3::lfoShapeDisplayName(i)).toLowerCase();
            if (lower == disp || lower == disp.substring(2).trim())
                return i;
        }
        if (t.containsOnly("0123456789-+"))
            return std::clamp(t.getIntValue(), 0, 6);
        for (int i = 6; i >= 0; --i) {
            const auto disp = juce::String(k3::lfoShapeDisplayName(i)).toLowerCase();
            if (lower.contains(disp.substring(2).trim()))
                return i;
        }
        const int n = t.getIntValue();
        return std::clamp((n >= 1 && n <= 7 && lower.containsChar(' ')) ? (n - 1) : n, 0, 6);
    }
    if (s.k3ParamNum == 39) {
        if (lower == "off")
            return 0;
        for (int i = 0; i <= 7; ++i) {
            const auto disp = juce::String(k3::chorusDisplayName(i)).toLowerCase();
            if (lower == disp || (i > 0 && lower == disp.substring(2).trim()))
                return i;
        }
        if (t.containsOnly("0123456789-+"))
            return std::clamp(t.getIntValue(), 0, 7);
        for (int i = 7; i >= 1; --i) {
            const auto disp = juce::String(k3::chorusDisplayName(i)).toLowerCase();
            if (lower.contains(disp.substring(2).trim()))
                return i;
        }
        return std::clamp(t.getIntValue(), 0, 7);
    }
    if (s.k3ParamNum == 101 || s.k3ParamNum == 102)
        return (lower == "on" || lower == "true" || lower == "yes" || t.getIntValue() != 0) ? 1 : 0;

    return std::clamp(t.trimCharactersAtStart("+").getIntValue(), s.minVal, s.maxVal);
}

inline bool parseBoolText(const juce::String& text) noexcept {
    const auto lower = text.trim().toLowerCase();
    return lower == "on" || lower == "true" || lower == "yes" || lower == "1" || text.getFloatValue() >= 0.5f;
}

inline juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout() {
    juce::AudioProcessorValueTreeState::ParameterLayout layout;

    for (const auto& s : allSpecs()) {
        if (s.minVal == 0 && s.maxVal == 1) {
            layout.add(std::make_unique<juce::AudioParameterBool>(
                juce::ParameterID{s.id, 1},
                s.name,
                s.defaultVal != 0,
                juce::AudioParameterBoolAttributes()
                    .withStringFromValueFunction([](bool v, int) { return v ? juce::String("ON") : juce::String("OFF"); })
                    .withValueFromStringFunction([](const juce::String& txt) { return parseBoolText(txt); })));
            continue;
        }
        const Spec specCopy = s;
        layout.add(std::make_unique<juce::AudioParameterInt>(
            juce::ParameterID{s.id, 1},
            s.name,
            s.minVal,
            s.maxVal,
            s.defaultVal,
            juce::AudioParameterIntAttributes()
                .withStringFromValueFunction([specCopy](int val, int) { return formatSpecValue(specCopy, val); })
                .withValueFromStringFunction([specCopy](const juce::String& txt) { return parseSpecValue(specCopy, txt); })));
    }

    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{kMasterVolId, 1},
        "Panel Volume",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.005f),
        0.85f,
        juce::AudioParameterFloatAttributes()
            .withStringFromValueFunction([](float v, int) {
                const float pct = v * 100.0f;
                return (std::abs(pct - std::round(pct)) < 0.05f
                            ? juce::String(juce::roundToInt(pct))
                            : juce::String(pct, 1))
                     + "%";
            })
            .withValueFromStringFunction([](const juce::String& txt) {
                return std::clamp(txt.trim().trimCharactersAtEnd("% ").getFloatValue() * 0.01f, 0.0f, 1.0f);
            })));

    layout.add(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID{kAuthenticDacId, 1},
        "Authentic 8-Bit Companded DAC",
        true,
        juce::AudioParameterBoolAttributes()
            .withStringFromValueFunction([](bool v, int) { return v ? juce::String("ON") : juce::String("OFF"); })
            .withValueFromStringFunction([](const juce::String& txt) { return parseBoolText(txt); })));

    layout.add(suite::createAnalogUnisonParamGroup());
    return layout;
}

inline const Spec* findSpecById(const juce::String& id) noexcept {
    for (const auto& s : allSpecs()) {
        if (id == s.id)
            return &s;
    }
    return nullptr;
}

inline const Spec* findSpecByK3Num(int k3ParamNum) noexcept {
    for (const auto& s : allSpecs()) {
        if (s.k3ParamNum == k3ParamNum)
            return &s;
    }
    return nullptr;
}

} // namespace k3_params
