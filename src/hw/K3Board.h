// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "dsp/K3BbdChorus.h"
#include "dsp/Ssm2044Filter.h"
#include "hw/Cpu8051.h"
#include "hw/K3Rom.h"
#include "hw/K3WaveOsc.h"
#include "sysex/K3Patch.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace k3 {

// Front-panel tactile switches matching 6P-16 switch matrix 0xB800..0xB807 (codes 0..61).
enum class K3Switch : uint8_t {
    Write      = 0,
    Portamento = 1,
    Transpose  = 2,
    SoloPoly   = 3,
    Param      = 4,
    Internal   = 5,
    Function   = 6,
    Cartridge  = 7,
    Pad1       = 8,  // Pads 1..50 => codes 8..57
    Link       = 58,
    Dec        = 60,
    Inc        = 61
};

// Complete 1986 K3 / K3m Hardware Motherboard Emulator:
//   - Intel 8031 (Cpu8051) @ 12.000 MHz executing unmodified 6P-16 OS ROM
//   - 4 KB battery-backed SRAM (0x8000..0x8FFF) + 2 KB Cartridge RAM (0x9000..0x97FF)
//   - 23-channel 12-bit DAC S&H analog demux (0x9800..0x985C)
//   - Multiplexed Twin 7-Segment LEDs & panel lamp latches (0x9880..0x988F)
//   - 6-voice Dual Digital Wave ASIC (0xA011..0xA080) reading 6P-09/6P-10/6P-11/6P-12 + User Wave RAM (0xA800/0xB000)
//   - 6x SSM2044 4-pole active-capacitor VCF -> 1-pole OTA Low-Cut HPF -> BA6110 VCA -> 7-mode MN3009 Stereo BBD Chorus
class K3Board {
public:
    static constexpr int kNumVoices = 6;
    static constexpr double kCpuClockHz = 1000000.0; // 12 MHz / 12 clocks per machine cycle = 1.0 MHz Mcycle rate

    K3Board();

    bool loadRomSet(const K3RomSet& rom);
    bool hasRom() const noexcept { return romLoaded_; }
    const K3RomSet& romSet() const noexcept { return rom_; }

    void setSampleRate(double sampleRate);
    void reset(bool coldFactoryInit = true);

    void setAuthenticDac(bool enabled) noexcept { authenticDac_ = enabled; }
    bool authenticDac() const noexcept { return authenticDac_; }
    void setMasterTuneRatio(double ratio) noexcept { masterTuneRatio_ = std::clamp(ratio, 0.5, 2.0); }
    void setVintageDrift(float drift01) noexcept;

    // Real-time MIDI input (queued to 8031 UART @ 31,250 baud, with immediate CC 120/123 safety).
    void sendMidiBytes(const uint8_t* bytes, size_t len);
    void sendMidiShort(uint8_t status, uint8_t data1, uint8_t data2);
    void panic();

    // Coalesced host-parameter-to-8031 synchronization (never overflows UART FIFO).
    void applyPatchImmediate(const K3Patch& patch, int slotIndex0to49 = -1);
    void queueHostParamChange(int k3ParamNum, int value) noexcept;
    void setAdditiveHarmonics(const AdditiveHarmonics& harmonics, bool rebuildRamImmediate = true);
    void seedInternalBank(const std::array<RawTone, kTonesPerBank>& tones,
                          const AdditiveHarmonics* optionalWave = nullptr,
                          int activeSlot0to49 = 0);
    void loadCartridgeBank(const std::array<RawTone, kTonesPerBank>& tones,
                           const AdditiveHarmonics* optionalWave = nullptr);

    // Front-panel switch & quadrature Alpha Dial stimuli.
    void setPanelSwitch(uint8_t switchCode0to63, bool pressed) noexcept;
    void stepAlphaDial(int deltaSteps) noexcept;
    void setMemoryProtect(bool protectOn) noexcept { memoryProtect_ = protectOn; }

    // Render stereo audio block and advance 12 MHz 8031 CPU + analog voices in lockstep.
    void renderAudio(float* outL, float* outR, int numSamples);

    // Drain any MIDI bytes transmitted by the 8031 UART TXD pin.
    size_t popMidiTx(uint8_t* dst, size_t maxLen) noexcept;

    // Live hardware telemetry & NVRAM access.
    K3Patch readEditBufferPatch(const char* optionalName = nullptr) const noexcept;
    RawTone readInternalTone(int slot0to49) const noexcept;
    AdditiveHarmonics readInternalAdditiveHarmonics() const noexcept;
    int currentFirmwareToneNumber() const noexcept;  // 1..50
    int currentFirmwareParamNumber() const noexcept; // 1..51
    bool isCartridgeSelected() const noexcept;
    std::array<uint8_t, 8> ledShadowBytes() const noexcept; // 0x8951..0x8958
    std::array<float, kNumVoices> voiceLevels() const noexcept { return voiceLevels_; }
    int activeVoiceCount() const noexcept;
    bool isSoloMonoMode() const noexcept { return (sram_[0x0907u] & 0x80u) != 0u; }
    bool hasPendingControlWork() const noexcept {
        return romLoaded_ && (cpu_.rxFifoCount() > 0 || dirtyParamMask_ != 0ULL || dirtyPortaSwitch_ || dirtyMonoSwitch_);
    }

    static constexpr size_t kNvramBackupSize = 4096u;
    std::array<uint8_t, kNvramBackupSize> backupSram() const noexcept { return sram_; }
    bool restoreSram(const uint8_t* data, size_t len);

private:
    uint8_t onReadXram(uint16_t addr) noexcept;
    void onWriteXram(uint16_t addr, uint8_t val) noexcept;
    uint8_t onReadPort(int port, uint8_t latch) noexcept;
    void onWritePort(int port, uint8_t latch) noexcept;

    void drainCoalescedParamQueue() noexcept;
    uint16_t readDac12(int ch) const noexcept;
    uint32_t nextNoiseSample() noexcept;

    K3RomSet rom_{};
    bool romLoaded_ = false;
    Cpu8051 cpu_;

    std::array<uint8_t, 4096> sram_{};          // 0x8000..0x8FFF
    std::array<uint8_t, 2048> cartRam_{};       // 0x9000..0x97FF
    bool cartPresent_ = false;
    bool memoryProtect_ = false;

    std::array<uint8_t, 96> dacLatches_{};      // 0x9800..0x985F
    std::array<uint8_t, 16> ledLatches_{};      // 0x9880..0x988F
    std::array<uint32_t, kNumVoices> osc1Inc24_{};
    std::array<uint32_t, kNumVoices> osc2Inc24_{};
    std::array<uint8_t, 64> waveRegsA0_{};      // 0xA010..0xA04F
    uint8_t osc1WaveSel_ = 30u;                 // 0xA040
    uint8_t osc2WaveSel_ = 30u;                 // 0xA080
    std::array<uint8_t, 1024> userDeltaA800_{}; // 0xA800..0xABFF (signed delta s8)
    std::array<uint8_t, 1024> userBaseB000_{};  // 0xB000..0xB3FF (unsigned base u8)
    std::array<uint8_t, 8> switchMatrix_{};     // 0xB800..0xB807

    // Quadrature encoder state on P1.3 / P1.4
    int dialPendingHalfSteps_ = 0;
    int dialHoldCycles_ = 0;
    bool dialPinA_ = true;

    // Coalesced host parameter queue
    uint64_t dirtyParamMask_ = 0ULL;
    std::array<int16_t, 44> pendingParamValues_{};
    bool dirtyPortaSwitch_ = false;
    bool pendingPortaOn_ = false;
    bool dirtyMonoSwitch_ = false;
    bool pendingMonoOn_ = false;

    // UART TX ring buffer
    std::array<uint8_t, 8192> txRing_{};
    size_t txHead_ = 0u;
    size_t txTail_ = 0u;

    // Per-voice & global analog synthesis hardware
    struct VoiceAnalog {
        K3WaveOsc osc1;
        K3WaveOsc osc2;
        Ssm2044Filter vcf;
        double smoothCutoffHz = 1000.0;
        double smoothVca = 0.0;
        double pitchTrim = 1.0;
        double cutoffTrim = 1.0;
    };
    std::array<VoiceAnalog, kNumVoices> voices_{};
    OtaHighPassFilter busHpf_;
    OtaHighPassFilter dcBlocker_;
    K3BbdChorus bbdChorus_;

    double sampleRate_ = 48000.0;
    double cyclesPerSample_ = 1000000.0 / 48000.0;
    double cycleAccum_ = 0.0;
    double cvSmoothAlpha_ = 0.015;
    double smoothOsc2Mix_ = 0.5;
    double smoothNoiseGain_ = 0.0;
    double smoothResoK_ = 0.0;
    double smoothHpfHz_ = 5.0;
    double smoothMasterVca_ = 0.85;
    double masterTuneRatio_ = 1.0;
    float vintageDrift_ = 0.25f;
    bool authenticDac_ = true;
    uint32_t noiseRng_ = 0x73A9E15Du;
    std::array<float, kNumVoices> voiceLevels_{};
};

} // namespace k3
