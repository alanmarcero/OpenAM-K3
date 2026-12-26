// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace k3 {

inline constexpr int kTonesPerBank = 50;
inline constexpr size_t kRawToneSize = 35u;
inline constexpr size_t kRawStoredWaveSize = 65u;  // 32 (harmonic 1..128, level 0..31) pairs + 1 checksum byte
inline constexpr size_t kNumAdditiveHarmonics = 128u;

using RawTone = std::array<uint8_t, kRawToneSize>;
using RawStoredWave = std::array<uint8_t, kRawStoredWaveSize>;
using AdditiveHarmonics = std::array<uint8_t, kNumAdditiveHarmonics>; // each entry 0..31 for H1..H128

// Exact unpacked model of all 39 K3 synthesis controls (verified bit-for-bit against 6P-16 ROM).
struct K3Patch {
    // OSC 1
    uint8_t osc1Wave = 2;        // Param 1:  0=Off, 1=Sine, 2=Sawtooth, 3=Square .. 31=ROM, 32=User Additive, 33=White Noise
    uint8_t osc1Range = 0;       // Param 2:  0=16', 1=8', 2=4'
    uint8_t portaSpeed = 0;      // Param 3:  0..99
    bool portaOn = false;        // Switch:   tone byte 1 bit 7

    // OSC 2 & MIX / PITCH
    int8_t balance = 0;          // Param 4:  -15..+15
    uint8_t pitchBendRange = 2;  // Param 5:  0..12 semitones
    bool monoMode = false;       // Switch:   tone byte 7 bit 7 (Solo / Poly)
    int8_t autoBendDepth = 0;    // Param 6:  -31..+31
    uint8_t osc2Wave = 2;        // Param 7:  0=Off, 1=Sine, 2=Sawtooth, 3=Square .. 31=ROM, 32=User Additive, 33=White Noise
    int8_t osc2Coarse = 0;       // Param 8:  -24..+24 semitones
    int8_t osc2Fine = 2;         // Param 9:  -10..+10

    // SSM2044 VCF & HPF
    uint8_t vcfCutoff = 62;      // Param 10: 0..99
    uint8_t vcfResonance = 4;    // Param 11: 0..31
    uint8_t lowCutHpf = 0;       // Param 12: 0..31
    uint8_t vcfEnvAmount = 18;   // Param 13: 0..31
    uint8_t vcfAttack = 2;       // Param 14: 0..31
    uint8_t vcfDecay = 16;       // Param 15: 0..31
    uint8_t vcfSustain = 12;     // Param 17: 0..31
    uint8_t vcfRelease = 12;     // Param 18: 0..31

    // BA6110 VCA
    uint8_t vcaLevel = 28;       // Param 19: 0..31
    uint8_t vcaAttack = 1;       // Param 20: 0..31
    uint8_t vcaDecay = 18;       // Param 21: 0..31
    uint8_t vcaSustain = 24;     // Param 23: 0..31
    uint8_t vcaRelease = 11;     // Param 24: 0..31

    // LFO (Param 27 Delay Time also sets Auto-Bend duration)
    uint8_t lfoShape = 0;        // Param 25: 0..6 (Tri, SawUp, SawDn, Sqr+, Sqr+- , S&H, RandomVib)
    uint8_t lfoSpeed = 42;       // Param 26: 0..99
    uint8_t delayTime = 8;       // Param 27: 0..31
    uint8_t lfoToOsc = 0;        // Param 28: 0..31
    uint8_t lfoToVcf = 0;        // Param 29: 0..31
    uint8_t lfoToVca = 0;        // Param 30: 0..31

    // Touch Sensitivity (Keyboard Tracking, Aftertouch Pressure & Velocity — verified at L059C & L23A0..L2473)
    uint8_t keyToVcf = 8;        // Param 31: 0..15 (t[27] low nibble)
    uint8_t keyToVca = 0;        // Param 32: 0..15 (t[27] high nibble)
    uint8_t pressToBalance = 0;  // Param 33: 0..15 (t[28] low nibble)
    uint8_t pressToVcf = 4;      // Param 34: 0..15 (t[28] high nibble)
    uint8_t pressToVca = 0;      // Param 35: 0..15 (t[29] low nibble)
    uint8_t pressToLfoOsc = 4;   // Param 36: 0..15 (t[29] high nibble)
    int8_t velToVcf = 6;         // Param 37: -15..+15 sign-magnitude (t[30])
    int8_t velToVca = 8;         // Param 38: -15..+15 sign-magnitude (t[31])

    // Stereo MN3009 BBD Chorus / Ensemble
    uint8_t chorus = 1;          // Param 39: 0=Off, 1..7=Chorus 1..7

    uint8_t paramCursor = 10;    // Tone byte 33 (last edited hardware parameter number 1..39)
    char name[24] = "Init Hybrid";
};

enum class AdditivePreset : int {
    Saw = 0,
    Square,
    Bell,
    VocalFormant,
    Organ,
    Metallic,
    Clear
};

K3Patch makeInitPatch() noexcept;
AdditiveHarmonics makeDefaultAdditiveHarmonics() noexcept;
AdditiveHarmonics makeAdditivePreset(AdditivePreset preset) noexcept;

// Reconstruct normalized single-cycle waveform (-1..+1) from 128 harmonic amplitudes (0..31).
void synthesizeAdditivePreview(const AdditiveHarmonics& harmonics, float* outSamples, int numSamples) noexcept;

// Reconstruct exact 1986 6P-16 6-mipmap dyadic Wave RAM (1024B unsigned base + 1024B signed delta) from 128 harmonics.
void buildDyadicUserWaveRam(const AdditiveHarmonics& harmonics,
                            std::array<uint8_t, 1024>& outBaseB000,
                            std::array<uint8_t, 1024>& outDeltaA800) noexcept;

RawTone packTone(const K3Patch& patch) noexcept;
K3Patch unpackTone(const RawTone& raw, const char* optionalName = nullptr) noexcept;
uint8_t computeToneChecksum(const RawTone& raw) noexcept;
bool verifyToneChecksum(const RawTone& raw) noexcept;

// Convert between full 128-harmonic array and K3's 65-byte stored harmonic table (top 32 non-zero harmonics + checksum).
RawStoredWave packStoredAdditiveWave(const AdditiveHarmonics& harmonics) noexcept;
AdditiveHarmonics unpackStoredAdditiveWave(const RawStoredWave& raw) noexcept;

// Get or set a parameter using its native K3 parameter number (1..39, plus 101=PortaOn, 102=MonoMode).
int getNativeParamValue(const K3Patch& p, int k3ParamNum) noexcept;
void setNativeParamValue(K3Patch& p, int k3ParamNum, int value) noexcept;
uint8_t encodeNativeParamSysExByte(int k3ParamNum, int value) noexcept;

// Descriptive wave & chorus names (100% clean-room, zero brand names).
const char* waveDisplayName(int waveIndex) noexcept;
const char* chorusDisplayName(int chorusMode) noexcept;
const char* lfoShapeDisplayName(int lfoShape) noexcept;

// Curated human-readable patch titles for Alan M Bank A (50), Alan M Bank B (50), and Internal ROM Factory (50).
const char* alanMBankAPatchName(int slot0to49) noexcept;
const char* alanMBankBPatchName(int slot0to49) noexcept;
const char* romFactoryPatchName(int slot0to49) noexcept;
std::string inferDescriptivePatchName(const K3Patch& p, int slot0to49);

// SysEx (.syx) serialization & parsing matching exact 6P-16 UART protocol (0xF0 0x40 ch func 0x00 0x01 slot ... 0xF7).
struct ParsedSysex {
    bool hasSingleTone = false;
    int singleToneSlot = 0; // 0..99
    RawTone singleTone{};

    bool hasBank = false;
    bool isCartridgeBank = false;
    std::array<RawTone, kTonesPerBank> bankTones{};

    bool hasAdditiveWave = false;
    bool isCartridgeWave = false;
    AdditiveHarmonics additiveHarmonics{};
};

bool parseK3Sysex(const uint8_t* data, size_t len, ParsedSysex& out);

std::vector<uint8_t> buildSingleToneSysex(const RawTone& tone, int slot0to99 = 0, int midiCh0to15 = 0);
std::vector<uint8_t> buildAdditiveWaveSysex(const AdditiveHarmonics& harmonics, bool full128Temp = false, int midiCh0to15 = 0);
std::vector<uint8_t> buildBankSysex(const std::array<RawTone, kTonesPerBank>& tones,
                                    const AdditiveHarmonics* optionalWave = nullptr,
                                    bool cartridge = false,
                                    int midiCh0to15 = 0);
std::array<uint8_t, 10> buildParamChangeSysex(int k3ParamNum1to39, uint8_t encodedByte, int midiCh0to15 = 0) noexcept;

} // namespace k3
