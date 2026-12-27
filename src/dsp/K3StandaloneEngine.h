// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "dsp/K3BbdChorus.h"
#include "dsp/Ssm2044Filter.h"
#include "sysex/K3Patch.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace k3 {

// Zero-ROM Clean-Room Behavioral & Circuit-Modeled K3 / K3m Synthesis Engine:
//   - Synthesizes clean-room mathematical harmonic equivalents of all 31 cyclic K3 digital waveforms
//     (zero ROM bytes embedded!) into 6 octave-bandlimited mipmaps (512..16 samples/cycle)
//   - Live 128-Harmonic DFT User Additive Wave (#32) with full 6-level octave bandlimiting
//   - Analog White Noise Generator (#33) routed via authentic Osc-Balance Noise VCA
//   - Up to 24-voice polyphony (default 24 voices, configurable in Settings)
//   - 24x SSM2044 4-pole Newton-Raphson active-capacitor VCF -> 1-pole OTA Low-Cut HPF -> BA6110 VCA
//   - 7-Mode Stereo MN3009 BBD Chorus & Dual-LFO Ensemble
class K3StandaloneEngine {
public:
    static constexpr int kMaxVoices = 24;
    static constexpr int kNumWaves = 32;  // 0 = silence, 1..31 = clean-room harmonic waves
    static constexpr int kNumMips = 6;    // maxHarm: 128, 64, 32, 16, 8, 4
    static constexpr int kTableSize = 512;
    static constexpr int kTableMask = kTableSize - 1;

    K3StandaloneEngine();

    void prepare(double sampleRate);
    void reset();

    void setPatch(const K3Patch& patch) noexcept;
    const K3Patch& patch() const noexcept { return patch_; }
    void setAdditiveHarmonics(const AdditiveHarmonics& harmonics) noexcept;
    const AdditiveHarmonics& additiveHarmonics() const noexcept { return additiveHarmonics_; }

    void setMaxPolyphony(int voices) noexcept { maxPoly_ = std::clamp(voices, 1, kMaxVoices); }
    void setAuthenticDac(bool enabled) noexcept { authenticDac_ = enabled; }
    void setVintageDrift(float drift01) noexcept;
    void setVoiceSpread(float spread01) noexcept { voiceSpread_ = std::clamp(spread01, 0.0f, 1.0f); }
    void setNoteFrequencyTable(const std::array<double, 128>* customHz) noexcept { customNoteHz_ = customHz; }
    void setMasterTuneRatio(double ratio) noexcept { masterTuneRatio_ = std::clamp(ratio, 0.5, 2.0); }
    void setPitchBendRangeOverride(int semitones) noexcept { pitchBendOverride_ = std::clamp(semitones, 0, 48); }

    void noteOn(int midiNote, int velocity7) noexcept;
    void noteOff(int midiNote) noexcept;
    void setPitchBend14(int value14) noexcept;
    void setModWheel7(int value7) noexcept;
    void setChannelPressure7(int value7) noexcept;
    void setPolyPressure7(int midiNote, int value7) noexcept;
    void setSustainPedal(bool down) noexcept;
    void setVolumeCc7(int value7) noexcept;
    void allNotesOff() noexcept; // CC 123: enters release phase
    void allSoundOff() noexcept; // CC 120: immediate hard silence

    void render(float* outL, float* outR, int numSamples) noexcept;

    // Fill 128-sample single-cycle preview for UI scope/wave display (waveIdx 0..33).
    void getWavePreview128(int waveIdx, std::array<float, 128>& out) const noexcept;

    std::array<float, 6> hardwareVoiceLevels() const noexcept;
    int activeVoiceCount() const noexcept;

private:
    enum class EnvStage : uint8_t { Idle = 0, Attack, Decay, Sustain, Release };

    struct AdsrState {
        EnvStage stage = EnvStage::Idle;
        double level = 0.0;

        void reset() noexcept {
            stage = EnvStage::Idle;
            level = 0.0;
        }

        void trigger(bool retriggerFromZero) noexcept {
            if (retriggerFromZero)
                level = 0.0;
            stage = EnvStage::Attack;
        }

        void release() noexcept {
            if (stage != EnvStage::Idle)
                stage = EnvStage::Release;
        }

        double step(double atkInc, double decCoeff, double susLevel, double relCoeff) noexcept;
    };

    struct Voice {
        bool active = false;
        bool keyHeld = false;
        bool sustained = false;
        int midiNote = 60;
        int velocity = 100;
        int polyPressure = 0;
        uint64_t age = 0u;

        double curPitchSemi = 60.0;
        double targetPitchSemi = 60.0;
        double phase1 = 0.0;
        double phase2 = 0.0;
        double autoBendEnv = 0.0;

        AdsrState vcaEnv;
        AdsrState vcfEnv;
        Ssm2044Filter vcf;
        double pitchTrim = 1.0;
        double cutoffTrim = 1.0;
    };

    void buildCleanRoomWaveTables() noexcept;
    void rebuildAdditiveWaveMips() noexcept;
    double sampleWave(int waveIdx, double phase01, double freqHz) const noexcept;
    double noteToHz(double semi) const noexcept;
    uint32_t nextNoise() noexcept;
    int allocateVoice(int midiNote) noexcept;

    double sampleRate_ = 48000.0;
    double invSampleRate_ = 1.0 / 48000.0;

    K3Patch patch_ = makeInitPatch();
    AdditiveHarmonics additiveHarmonics_ = makeDefaultAdditiveHarmonics();

    // [wave 0..31][mip 0..5][512] + additive [mip 0..5][512]
    std::array<std::array<std::array<float, kTableSize>, kNumMips>, kNumWaves> romEqTables_{};
    std::array<std::array<float, kTableSize>, kNumMips> additiveMips_{};

    std::array<Voice, kMaxVoices> voices_{};
    uint64_t noteCounter_ = 0u;
    int maxPoly_ = kMaxVoices;
    double lastMonoNoteSemi_ = 60.0;
    bool hasLastNote_ = false;

    // Global LFO & controllers
    double lfoPhase_ = 0.0;
    double lfoDelayEnv_ = 0.0;
    double lfoShValue_ = 0.0;
    double pitchBendNorm_ = 0.0; // -1..+1
    double modWheel01_ = 0.0;
    double chanPressure01_ = 0.0;
    double cc7Volume01_ = 1.0;
    bool sustainDown_ = false;

    bool authenticDac_ = true;
    float vintageDrift_ = 0.25f;
    float voiceSpread_ = 0.0f;
    double masterTuneRatio_ = 1.0;
    int pitchBendOverride_ = 0;
    const std::array<double, 128>* customNoteHz_ = nullptr;

    OtaHighPassFilter busHpf_;
    OtaHighPassFilter dcBlockerL_;
    OtaHighPassFilter dcBlockerR_;
    K3BbdChorus bbdChorus_;
    uint32_t noiseState_ = 0x51C39E47u;
};

} // namespace k3
