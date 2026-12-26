// SPDX-License-Identifier: MPL-2.0
#include "sysex/K3Patch.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace k3 {

namespace {

constexpr double kTwoPi = 6.28318530717958647692;

uint8_t packSignMag(int val, int maxMag) noexcept {
    const int clamped = std::clamp(val, -maxMag, maxMag);
    if (clamped < 0)
        return static_cast<uint8_t>(0x80u | static_cast<uint8_t>(-clamped));
    return static_cast<uint8_t>(clamped);
}

int8_t unpackSignMag(uint8_t raw, int maxMag) noexcept {
    const int mag = std::min<int>(raw & 0x7Fu, maxMag);
    return static_cast<int8_t>((raw & 0x80u) ? -mag : mag);
}

void copyName(char (&dst)[24], const char* src) noexcept {
    std::memset(dst, 0, sizeof(dst));
    if (src == nullptr)
        return;
    std::strncpy(dst, src, sizeof(dst) - 1u);
}

void appendNibbles(std::vector<uint8_t>& out, const uint8_t* bytes, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        out.push_back(static_cast<uint8_t>((bytes[i] >> 4) & 0x0Fu));
        out.push_back(static_cast<uint8_t>(bytes[i] & 0x0Fu));
    }
}

bool decodeNibbles(const uint8_t* nibs, size_t numBytes, uint8_t* out) noexcept {
    for (size_t i = 0; i < numBytes; ++i) {
        const uint8_t hi = nibs[i * 2u];
        const uint8_t lo = nibs[i * 2u + 1u];
        if ((hi & 0xF0u) != 0u || (lo & 0xF0u) != 0u)
            return false;
        out[i] = static_cast<uint8_t>((hi << 4) | lo);
    }
    return true;
}

constexpr const char* kAlanMBankANames[50] = {
    "LD 01A 3-01 Uni", "LD Adjutant",     "LD All the Stars", "LD Always",       "LD Always Ready",
    "LD Andromeda",    "LD DFM Bliss",    "LD Dr Robotnik",   "LD FM Goodness 1","LD JP08 11 Syn",
    "LD Kandi 2",      "LD Lead 1",       "LD Sheeple",       "BA 01A 1-01 Sub", "BA AlmostDubstep",
    "BA AlwaysPhat",   "BA Analog Saw",   "BA Andy Moor",     "BA Another Night","BA Bass 2",
    "BA Benny",        "BA Cpt Krunch",   "BA En 2 Oh",       "BA JP08 02 2Sw",  "BA Nightly",
    "BA Not Sine",     "PD 01A 4-02 PWM", "PD Ambergliss",    "PD Brightly Dark","PD Digital World",
    "PD Electra",      "PD EvilEvi",      "PD Hidden Evil",   "PD JP08 21 PWM",  "PD LazerPhazer",
    "PD Pad 1",        "PLK 01A 4-01 Saw","PLK Also Detuned", "PLK Aly Fila",    "PLK AnalogSaw",
    "PLK ClassicDetun","PLK DetunedPluck","PLK Fila",         "PLK JP08 01 Xmd", "PLK Mutes1",
    "PLK Pluck 1",     "PLK Snake Bite",  "SY Sci-Fi Intro1", "SY ShootingStars","FX Acid Mod"
};

constexpr const char* kAlanMBankBNames[50] = {
    "LD 01A 3-03 Uni", "LD Acidic",       "LD Aliens",        "LD An Outsider",  "LD AnalogTrance1",
    "LD AnxiousHrt",   "LD Artificial",   "LD BelTome",       "LD FM Goodness 4","LD JP08 12 Syn",
    "LD Lead 2",       "LD Lead 3",       "LD Link",          "LD Minor Glider", "LD Pyramids",
    "BA 01A 1-02 Sub", "BA Air4Lfe",      "BA Anjunadeep 1",  "BA Anjunadeep 2", "BA Bass 4",
    "BA Bass Sink",    "BA Be A Freq",    "BA BigStuf",       "BA Brutal Sqr 2", "BA Dubstep Bass",
    "BA Feedback FX",  "BA JP08 03 2Sw",  "BA Sawed",         "PD 01A 6-02 PWM", "PD Analog Warmth",
    "PD GladOS",       "PD JP08 32 Syn",  "PD Magic 3",       "PD Mod Sonnet",   "PD No Supersaw",
    "PD O-S-C-A-R",    "PD Pad 2",        "PD Saturn",        "PLK Consecratn",  "PLK Defender",
    "PLK Detuned",     "PLK Finite Sound","PLK Guitarish",    "PLK Mummy",       "PLK Mutes2",
    "PLK Pluck 2",     "PLK Skies",       "SY Eleni",         "SY Sci-Fi Intro2","FX Hold 4 Awesum"
};

constexpr const char* kRomFactoryNames[50] = {
    "ROM 01 String Ens",  "ROM 02 Symphonic",   "ROM 03 Warm Pad",    "ROM 04 Brass Sect",  "ROM 05 Horn Swell",
    "ROM 06 Poly Saw",    "ROM 07 Soft Brass",  "ROM 08 Ensemble 86", "ROM 09 Solo Synth",  "ROM 10 Pluck Brass",
    "ROM 11 User Wave 1", "ROM 12 Electric Pn", "ROM 13 Bright Clav", "ROM 14 Pipe Organ",  "ROM 15 Jazz Organ",
    "ROM 16 Harpsichord", "ROM 17 Accordion",   "ROM 18 Pure Sine",   "ROM 19 Vibe Bell",   "ROM 20 Celesta",
    "ROM 21 User Wave 2", "ROM 22 Marimba",     "ROM 23 User Wave 3", "ROM 24 Koto Pluck",  "ROM 25 Acoustic Gt",
    "ROM 26 Picked Bass", "ROM 27 Synth Bass1", "ROM 28 Slap Bass",   "ROM 29 Fretless Bs", "ROM 30 Fat Saw Bs",
    "ROM 31 Choral Pad",  "ROM 32 Voice Ensemble","ROM 33 Analog Str","ROM 34 Slow Strings","ROM 35 User Wave 4",
    "ROM 36 Hollow Sq",   "ROM 37 Flute Solo",  "ROM 38 Oboe Reed",   "ROM 39 Clarinet",    "ROM 40 Whistle",
    "ROM 41 User Dual",   "ROM 42 Bell Chime",  "ROM 43 Metallic",    "ROM 44 Reso Sweep",  "ROM 45 Wind Breath",
    "ROM 46 Synth Lead",  "ROM 47 Porta Solo",  "ROM 48 Sync Stab",   "ROM 49 Noise Perc",  "ROM 50 Hybrid End"
};

constexpr const char* kWaveNames[34] = {
    "Off",
    "Pure Sine",       "Sawtooth",        "Square",          "Double Reed",
    "Full Spectrum",   "Mid Formant",     "Plucked Wire",    "Metallic Organ",
    "High Bell 14th",  "Wood Mallet",     "Second Harm",     "Vox Formant",
    "Octave Fund",     "Ensemble Saw",    "Pinched Harm",    "Seventh Bell",
    "Upper Chime",     "Glass Organ",     "Soft Saw Brass",  "Tine EP",
    "Octave Reed",     "Acoustic Piano",  "Hollow Formant",  "Rich String",
    "Bright Clav",     "Mellow Brass",    "Nasal Formant",   "Warm Horn",
    "Thin Overtone",   "Metallic Reed",   "Brass Harm 1",    "User Additive",
    "White Noise"
};

constexpr const char* kChorusNames[8] = {
    "Off",
    "1 Slow Chorus",
    "2 Med Chorus",
    "3 Ensemble",
    "4 Fast Rotary",
    "5 Doubler A",
    "6 Doubler B",
    "7 Wide Split"
};

constexpr const char* kLfoShapeNames[7] = {
    "1 Triangle",
    "2 Saw Up",
    "3 Saw Down",
    "4 Square +",
    "5 Square +/-",
    "6 Sample & Hold",
    "7 Stepped Vib"
};

} // namespace

K3Patch makeInitPatch() noexcept {
    K3Patch p;
    copyName(p.name, "Init Hybrid");
    return p;
}

AdditiveHarmonics makeDefaultAdditiveHarmonics() noexcept {
    AdditiveHarmonics h{};
    const std::pair<int, uint8_t> pairs[] = {
        {1, 31}, {2, 22}, {3, 26}, {4, 15}, {5, 20}, {6, 10}, {7, 16}, {8, 8},
        {9, 14}, {11, 11}, {12, 7}, {14, 9}, {16, 6}, {19, 8}, {24, 6}, {29, 5}, {36, 4}, {48, 3}
    };
    for (const auto& kv : pairs)
        h[static_cast<size_t>(kv.first - 1)] = kv.second;
    return h;
}

AdditiveHarmonics makeAdditivePreset(AdditivePreset preset) noexcept {
    AdditiveHarmonics h{};
    switch (preset) {
        case AdditivePreset::Saw:
            for (int n = 1; n <= 64; ++n)
                h[static_cast<size_t>(n - 1)] = static_cast<uint8_t>(std::clamp<int>(std::lround(31.0 / std::pow(double(n), 0.72)), 1, 31));
            break;
        case AdditivePreset::Square:
            for (int n = 1; n <= 63; n += 2)
                h[static_cast<size_t>(n - 1)] = static_cast<uint8_t>(std::clamp<int>(std::lround(31.0 / std::pow(double(n), 0.70)), 1, 31));
            break;
        case AdditivePreset::Bell: {
            const std::pair<int, uint8_t> b[] = {
                {1, 31}, {3, 18}, {6, 22}, {7, 26}, {11, 19}, {14, 24}, {19, 16}, {23, 14}, {29, 12}, {37, 9}, {47, 7}
            };
            for (const auto& kv : b) h[static_cast<size_t>(kv.first - 1)] = kv.second;
            break;
        }
        case AdditivePreset::VocalFormant: {
            for (int n = 1; n <= 48; ++n) {
                const double f1 = std::exp(-0.5 * std::pow((n - 4.0) / 1.6, 2.0));
                const double f2 = 0.85 * std::exp(-0.5 * std::pow((n - 11.0) / 2.2, 2.0));
                const double f3 = 0.55 * std::exp(-0.5 * std::pow((n - 21.0) / 2.8, 2.0));
                const double amp = (n == 1 ? 0.75 : 0.0) + f1 + f2 + f3;
                h[static_cast<size_t>(n - 1)] = static_cast<uint8_t>(std::clamp<int>(std::lround(amp * 28.0), 0, 31));
            }
            break;
        }
        case AdditivePreset::Organ: {
            const std::pair<int, uint8_t> org[] = {
                {1, 31}, {2, 29}, {3, 25}, {4, 26}, {6, 20}, {8, 22}, {10, 14}, {12, 17}, {16, 19}
            };
            for (const auto& kv : org) h[static_cast<size_t>(kv.first - 1)] = kv.second;
            break;
        }
        case AdditivePreset::Metallic: {
            const std::pair<int, uint8_t> met[] = {
                {1, 20}, {2, 12}, {5, 28}, {8, 24}, {13, 30}, {17, 22}, {22, 19}, {27, 25},
                {33, 18}, {41, 16}, {52, 13}, {63, 11}, {78, 9}, {96, 7}
            };
            for (const auto& kv : met) h[static_cast<size_t>(kv.first - 1)] = kv.second;
            break;
        }
        case AdditivePreset::Clear:
            h[0] = 31;
            break;
    }
    return h;
}

void synthesizeAdditivePreview(const AdditiveHarmonics& harmonics, float* outSamples, int numSamples) noexcept {
    if (outSamples == nullptr || numSamples <= 0)
        return;
    std::fill(outSamples, outSamples + numSamples, 0.0f);

    int activeCount = 0;
    for (size_t h = 0; h < kNumAdditiveHarmonics; ++h) {
        if (harmonics[h] > 0u)
            ++activeCount;
    }
    if (activeCount == 0)
        return;

    float peak = 1e-6f;
    for (int i = 0; i < numSamples; ++i) {
        const double ph = kTwoPi * double(i) / double(numSamples);
        double acc = 0.0;
        for (size_t h = 0; h < kNumAdditiveHarmonics; ++h) {
            const uint8_t lv = harmonics[h];
            if (lv == 0u)
                continue;
            const int harmNum = static_cast<int>(h + 1u);
            if (harmNum > numSamples / 2)
                break;
            acc += (double(lv) / 31.0) * std::sin(ph * double(harmNum));
        }
        outSamples[i] = static_cast<float>(acc);
        peak = std::max(peak, std::abs(outSamples[i]));
    }
    const float gain = 0.90f / peak;
    for (int i = 0; i < numSamples; ++i)
        outSamples[i] *= gain;
}

void buildDyadicUserWaveRam(const AdditiveHarmonics& harmonics,
                            std::array<uint8_t, 1024>& outBaseB000,
                            std::array<uint8_t, 1024>& outDeltaA800) noexcept
{
    outBaseB000.fill(0x80u);
    outDeltaA800.fill(0x00u);

    // Matches 6P-16 L276C..L2BBE 6-mipmap dyadic layout:
    //   mip 0: len=512, off=0,  stride=2,  maxHarm=128
    //   mip 1: len=256, off=1,  stride=4,  maxHarm=64
    //   mip 2: len=128, off=3,  stride=8,  maxHarm=32
    //   mip 3: len=64,  off=7,  stride=16, maxHarm=16
    //   mip 4: len=32,  off=15, stride=32, maxHarm=8
    //   mip 5: len=32,  off=31, stride=32, maxHarm=4
    struct MipSpec { int count; int offset; int stride; int maxHarm; };
    static constexpr MipSpec kMips[6] = {
        {512,  0,  2, 128},
        {256,  1,  4,  64},
        {128,  3,  8,  32},
        { 64,  7, 16,  16},
        { 32, 15, 32,   8},
        { 32, 31, 32,   4}
    };

    double refPeak = 0.0;
    std::array<double, 512> buf{};

    for (int m = 0; m < 6; ++m) {
        const auto& ms = kMips[m];
        double localPeak = 0.0;
        for (int i = 0; i < ms.count; ++i) {
            const double ph = kTwoPi * double(i) / double(ms.count);
            double sum = 0.0;
            for (int h = 1; h <= ms.maxHarm; ++h) {
                const uint8_t lv = harmonics[static_cast<size_t>(h - 1)];
                if (lv != 0u)
                    sum += double(lv) * std::sin(ph * double(h));
            }
            buf[static_cast<size_t>(i)] = sum;
            localPeak = std::max(localPeak, std::abs(sum));
        }
        if (m == 0)
            refPeak = std::max(localPeak, 1.0);
        const double normPeak = std::max(refPeak, localPeak);
        const double scale = (normPeak > 1e-9) ? (114.0 / normPeak) : 0.0;

        std::array<int, 512> q{};
        for (int i = 0; i < ms.count; ++i) {
            q[static_cast<size_t>(i)] = std::clamp<int>(128 + static_cast<int>(std::lround(buf[static_cast<size_t>(i)] * scale)), 9, 247);
        }
        for (int i = 0; i < ms.count; ++i) {
            const size_t addr = static_cast<size_t>(ms.offset + i * ms.stride);
            const int cur = q[static_cast<size_t>(i)];
            const int nxt = q[static_cast<size_t>((i + 1) % ms.count)];
            const int delta = std::clamp(nxt - cur, -127, 127);
            outBaseB000[addr] = static_cast<uint8_t>(cur & 0xFF);
            outDeltaA800[addr] = static_cast<uint8_t>(delta & 0xFF);
        }
    }
}

uint8_t computeToneChecksum(const RawTone& raw) noexcept {
    uint32_t sum = 0u;
    for (size_t i = 0; i < 34u; ++i)
        sum += raw[i];
    return static_cast<uint8_t>(sum & 0xFFu);
}

bool verifyToneChecksum(const RawTone& raw) noexcept {
    return raw[34] == computeToneChecksum(raw);
}

RawTone packTone(const K3Patch& p) noexcept {
    RawTone b{};
    b[0]  = static_cast<uint8_t>((std::min<uint8_t>(p.osc1Range, 2u) << 6) | (std::min<uint8_t>(p.osc1Wave, 33u) & 0x3Fu));
    b[1]  = static_cast<uint8_t>((p.portaOn ? 0x80u : 0x00u) | (std::min<uint8_t>(p.portaSpeed, 99u) & 0x7Fu));
    b[2]  = static_cast<uint8_t>(((p.chorus > 0u) ? 0x80u : 0x00u) | (std::min<uint8_t>(p.osc2Wave, 33u) & 0x3Fu));
    b[3]  = packSignMag(p.osc2Coarse, 24);
    b[4]  = packSignMag(p.osc2Fine, 10);
    b[5]  = packSignMag(p.balance, 15);
    b[6]  = packSignMag(p.autoBendDepth, 31);
    b[7]  = static_cast<uint8_t>((p.monoMode ? 0x80u : 0x00u) | (std::min<uint8_t>(p.pitchBendRange, 12u) & 0x7Fu));
    b[8]  = std::min<uint8_t>(p.vcfCutoff, 99u);
    b[9]  = std::min<uint8_t>(p.vcfResonance, 31u);
    b[10] = std::min<uint8_t>(p.vcfEnvAmount, 31u);
    b[11] = std::min<uint8_t>(p.vcfAttack, 31u);
    b[12] = std::min<uint8_t>(p.vcfDecay, 31u);
    b[13] = std::min<uint8_t>(p.vcfSustain, 31u);
    b[14] = std::min<uint8_t>(p.vcfRelease, 31u);
    b[15] = std::min<uint8_t>(p.vcaLevel, 31u);
    b[16] = std::min<uint8_t>(p.vcaAttack, 31u);
    b[17] = std::min<uint8_t>(p.vcaDecay, 31u);
    b[18] = std::min<uint8_t>(p.lowCutHpf, 31u);
    b[19] = std::min<uint8_t>(p.vcaSustain, 31u);
    b[20] = std::min<uint8_t>(p.vcaRelease, 31u);
    b[21] = std::min<uint8_t>(p.lfoShape, 6u);
    b[22] = std::min<uint8_t>(p.lfoSpeed, 99u);
    b[23] = std::min<uint8_t>(p.delayTime, 31u);
    b[24] = std::min<uint8_t>(p.lfoToOsc, 31u);
    b[25] = std::min<uint8_t>(p.lfoToVcf, 31u);
    b[26] = std::min<uint8_t>(p.lfoToVca, 31u);
    b[27] = static_cast<uint8_t>(((std::min<uint8_t>(p.pressToVcf, 15u) & 0x0Fu) << 4) | (std::min<uint8_t>(p.pressToBalance, 15u) & 0x0Fu));
    b[28] = static_cast<uint8_t>(((std::min<uint8_t>(p.keyToVcf, 15u) & 0x0Fu) << 4) | (std::min<uint8_t>(p.pressToVca, 15u) & 0x0Fu));
    b[29] = static_cast<uint8_t>(((std::min<uint8_t>(p.pressToLfoOsc, 15u) & 0x0Fu) << 4) | (std::min<uint8_t>(p.keyToVca, 15u) & 0x0Fu));
    b[30] = packSignMag(p.velToVcf, 15);
    b[31] = packSignMag(p.velToVca, 15);
    b[32] = std::min<uint8_t>(p.chorus, 7u);
    b[33] = std::clamp<uint8_t>(p.paramCursor, 1u, 39u);
    b[34] = computeToneChecksum(b);
    return b;
}

K3Patch unpackTone(const RawTone& b, const char* optionalName) noexcept {
    K3Patch p;
    p.osc1Wave       = std::min<uint8_t>(b[0] & 0x3Fu, 33u);
    p.osc1Range      = std::min<uint8_t>((b[0] >> 6) & 0x03u, 2u);
    p.portaSpeed     = std::min<uint8_t>(b[1] & 0x7Fu, 99u);
    p.portaOn        = (b[1] & 0x80u) != 0u;
    p.osc2Wave       = std::min<uint8_t>(b[2] & 0x3Fu, 33u);
    p.osc2Coarse     = unpackSignMag(b[3], 24);
    p.osc2Fine       = unpackSignMag(b[4], 10);
    p.balance        = unpackSignMag(b[5], 15);
    p.autoBendDepth  = unpackSignMag(b[6], 31);
    p.pitchBendRange = std::min<uint8_t>(b[7] & 0x7Fu, 12u);
    p.monoMode       = (b[7] & 0x80u) != 0u;
    p.vcfCutoff      = std::min<uint8_t>(b[8], 99u);
    p.vcfResonance   = std::min<uint8_t>(b[9], 31u);
    p.vcfEnvAmount   = std::min<uint8_t>(b[10], 31u);
    p.vcfAttack      = std::min<uint8_t>(b[11], 31u);
    p.vcfDecay       = std::min<uint8_t>(b[12], 31u);
    p.vcfSustain     = std::min<uint8_t>(b[13], 31u);
    p.vcfRelease     = std::min<uint8_t>(b[14], 31u);
    p.vcaLevel       = std::min<uint8_t>(b[15], 31u);
    p.vcaAttack      = std::min<uint8_t>(b[16], 31u);
    p.vcaDecay       = std::min<uint8_t>(b[17], 31u);
    p.lowCutHpf      = std::min<uint8_t>(b[18], 31u);
    p.vcaSustain     = std::min<uint8_t>(b[19], 31u);
    p.vcaRelease     = std::min<uint8_t>(b[20], 31u);
    p.lfoShape       = std::min<uint8_t>(b[21], 6u);
    p.lfoSpeed       = std::min<uint8_t>(b[22], 99u);
    p.delayTime      = std::min<uint8_t>(b[23], 31u);
    p.lfoToOsc       = std::min<uint8_t>(b[24], 31u);
    p.lfoToVcf       = std::min<uint8_t>(b[25], 31u);
    p.lfoToVca       = std::min<uint8_t>(b[26], 31u);
    p.pressToBalance = static_cast<uint8_t>(b[27] & 0x0Fu);
    p.pressToVcf     = static_cast<uint8_t>((b[27] >> 4) & 0x0Fu);
    p.pressToVca     = static_cast<uint8_t>(b[28] & 0x0Fu);
    p.keyToVcf       = static_cast<uint8_t>((b[28] >> 4) & 0x0Fu);
    p.keyToVca       = static_cast<uint8_t>(b[29] & 0x0Fu);
    p.pressToLfoOsc  = static_cast<uint8_t>((b[29] >> 4) & 0x0Fu);
    p.velToVcf       = unpackSignMag(b[30], 15);
    p.velToVca       = unpackSignMag(b[31], 15);
    p.chorus         = std::min<uint8_t>(b[32], 7u);
    p.paramCursor    = (b[33] >= 1u && b[33] <= 39u) ? b[33] : 10u;

    if (optionalName != nullptr && *optionalName != '\0')
        copyName(p.name, optionalName);
    else
        copyName(p.name, "K3 Tone");
    return p;
}

RawStoredWave packStoredAdditiveWave(const AdditiveHarmonics& harmonics) noexcept {
    // Select top 32 non-zero harmonics (preserving harmonic order after selecting strongest 32)
    struct Item { uint8_t harm; uint8_t lv; };
    std::array<Item, kNumAdditiveHarmonics> nz{};
    size_t count = 0u;
    for (size_t i = 0; i < kNumAdditiveHarmonics; ++i) {
        const uint8_t lv = std::min<uint8_t>(harmonics[i], 31u);
        if (lv > 0u)
            nz[count++] = {static_cast<uint8_t>(i + 1u), lv};
    }
    if (count > 32u) {
        std::stable_sort(nz.begin(), nz.begin() + static_cast<std::ptrdiff_t>(count),
                         [](const Item& a, const Item& b) { return a.lv > b.lv; });
        count = 32u;
        std::sort(nz.begin(), nz.begin() + 32,
                  [](const Item& a, const Item& b) { return a.harm < b.harm; });
    }
    RawStoredWave out{};
    uint32_t chk = 0u;
    for (size_t i = 0; i < count; ++i) {
        out[i * 2u] = nz[i].harm;
        out[i * 2u + 1u] = nz[i].lv;
        chk += uint32_t(nz[i].harm) + uint32_t(nz[i].lv);
    }
    out[64] = static_cast<uint8_t>(chk & 0xFFu);
    return out;
}

AdditiveHarmonics unpackStoredAdditiveWave(const RawStoredWave& raw) noexcept {
    AdditiveHarmonics h{};
    for (size_t i = 0; i < 32u; ++i) {
        const uint8_t harm = raw[i * 2u];
        const uint8_t lv = raw[i * 2u + 1u];
        if (harm == 0u || harm > 128u || lv == 0u)
            continue;
        h[static_cast<size_t>(harm - 1u)] = std::min<uint8_t>(lv, 31u);
    }
    return h;
}

int getNativeParamValue(const K3Patch& p, int k3ParamNum) noexcept {
    switch (k3ParamNum) {
        case 1:   return p.osc1Wave;
        case 2:   return p.osc1Range;
        case 3:   return p.portaSpeed;
        case 4:   return p.balance;
        case 5:   return p.pitchBendRange;
        case 6:   return p.autoBendDepth;
        case 7:   return p.osc2Wave;
        case 8:   return p.osc2Coarse;
        case 9:   return p.osc2Fine;
        case 10:  return p.vcfCutoff;
        case 11:  return p.vcfResonance;
        case 12:  return p.lowCutHpf;
        case 13:  return p.vcfEnvAmount;
        case 14:  return p.vcfAttack;
        case 15:  return p.vcfDecay;
        case 17:  return p.vcfSustain;
        case 18:  return p.vcfRelease;
        case 19:  return p.vcaLevel;
        case 20:  return p.vcaAttack;
        case 21:  return p.vcaDecay;
        case 23:  return p.vcaSustain;
        case 24:  return p.vcaRelease;
        case 25:  return p.lfoShape;
        case 26:  return p.lfoSpeed;
        case 27:  return p.delayTime;
        case 28:  return p.lfoToOsc;
        case 29:  return p.lfoToVcf;
        case 30:  return p.lfoToVca;
        case 31:  return p.pressToBalance;
        case 32:  return p.pressToVcf;
        case 33:  return p.pressToVca;
        case 34:  return p.keyToVcf;
        case 35:  return p.keyToVca;
        case 36:  return p.pressToLfoOsc;
        case 37:  return p.velToVcf;
        case 38:  return p.velToVca;
        case 39:  return p.chorus;
        case 101: return p.portaOn ? 1 : 0;
        case 102: return p.monoMode ? 1 : 0;
        default:  return 0;
    }
}

void setNativeParamValue(K3Patch& p, int k3ParamNum, int v) noexcept {
    switch (k3ParamNum) {
        case 1:   p.osc1Wave       = static_cast<uint8_t>(std::clamp(v, 0, 33)); break;
        case 2:   p.osc1Range      = static_cast<uint8_t>(std::clamp(v, 0, 2)); break;
        case 3:   p.portaSpeed     = static_cast<uint8_t>(std::clamp(v, 0, 99)); break;
        case 4:   p.balance        = static_cast<int8_t>(std::clamp(v, -15, 15)); break;
        case 5:   p.pitchBendRange = static_cast<uint8_t>(std::clamp(v, 0, 12)); break;
        case 6:   p.autoBendDepth  = static_cast<int8_t>(std::clamp(v, -31, 31)); break;
        case 7:   p.osc2Wave       = static_cast<uint8_t>(std::clamp(v, 0, 33)); break;
        case 8:   p.osc2Coarse     = static_cast<int8_t>(std::clamp(v, -24, 24)); break;
        case 9:   p.osc2Fine       = static_cast<int8_t>(std::clamp(v, -10, 10)); break;
        case 10:  p.vcfCutoff      = static_cast<uint8_t>(std::clamp(v, 0, 99)); break;
        case 11:  p.vcfResonance   = static_cast<uint8_t>(std::clamp(v, 0, 31)); break;
        case 12:  p.lowCutHpf      = static_cast<uint8_t>(std::clamp(v, 0, 31)); break;
        case 13:  p.vcfEnvAmount   = static_cast<uint8_t>(std::clamp(v, 0, 31)); break;
        case 14:  p.vcfAttack      = static_cast<uint8_t>(std::clamp(v, 0, 31)); break;
        case 15:  p.vcfDecay       = static_cast<uint8_t>(std::clamp(v, 0, 31)); break;
        case 17:  p.vcfSustain     = static_cast<uint8_t>(std::clamp(v, 0, 31)); break;
        case 18:  p.vcfRelease     = static_cast<uint8_t>(std::clamp(v, 0, 31)); break;
        case 19:  p.vcaLevel       = static_cast<uint8_t>(std::clamp(v, 0, 31)); break;
        case 20:  p.vcaAttack      = static_cast<uint8_t>(std::clamp(v, 0, 31)); break;
        case 21:  p.vcaDecay       = static_cast<uint8_t>(std::clamp(v, 0, 31)); break;
        case 23:  p.vcaSustain     = static_cast<uint8_t>(std::clamp(v, 0, 31)); break;
        case 24:  p.vcaRelease     = static_cast<uint8_t>(std::clamp(v, 0, 31)); break;
        case 25:  p.lfoShape       = static_cast<uint8_t>(std::clamp(v, 0, 6)); break;
        case 26:  p.lfoSpeed       = static_cast<uint8_t>(std::clamp(v, 0, 99)); break;
        case 27:  p.delayTime      = static_cast<uint8_t>(std::clamp(v, 0, 31)); break;
        case 28:  p.lfoToOsc       = static_cast<uint8_t>(std::clamp(v, 0, 31)); break;
        case 29:  p.lfoToVcf       = static_cast<uint8_t>(std::clamp(v, 0, 31)); break;
        case 30:  p.lfoToVca       = static_cast<uint8_t>(std::clamp(v, 0, 31)); break;
        case 31:  p.pressToBalance = static_cast<uint8_t>(std::clamp(v, 0, 15)); break;
        case 32:  p.pressToVcf     = static_cast<uint8_t>(std::clamp(v, 0, 15)); break;
        case 33:  p.pressToVca     = static_cast<uint8_t>(std::clamp(v, 0, 15)); break;
        case 34:  p.keyToVcf       = static_cast<uint8_t>(std::clamp(v, 0, 15)); break;
        case 35:  p.keyToVca       = static_cast<uint8_t>(std::clamp(v, 0, 15)); break;
        case 36:  p.pressToLfoOsc  = static_cast<uint8_t>(std::clamp(v, 0, 15)); break;
        case 37:  p.velToVcf       = static_cast<int8_t>(std::clamp(v, -15, 15)); break;
        case 38:  p.velToVca       = static_cast<int8_t>(std::clamp(v, -15, 15)); break;
        case 39:  p.chorus         = static_cast<uint8_t>(std::clamp(v, 0, 7)); break;
        case 101: p.portaOn        = (v != 0); break;
        case 102: p.monoMode       = (v != 0); break;
        default: break;
    }
    if (k3ParamNum >= 1 && k3ParamNum <= 39 && k3ParamNum != 16 && k3ParamNum != 22)
        p.paramCursor = static_cast<uint8_t>(k3ParamNum);
}

uint8_t encodeNativeParamSysExByte(int k3ParamNum, int value) noexcept {
    switch (k3ParamNum) {
        case 4:  return packSignMag(value, 15);
        case 6:  return packSignMag(value, 31);
        case 8:  return packSignMag(value, 24);
        case 9:  return packSignMag(value, 10);
        case 37: return packSignMag(value, 15);
        case 38: return packSignMag(value, 15);
        default: return static_cast<uint8_t>(std::clamp(value, 0, 127));
    }
}

const char* waveDisplayName(int waveIndex) noexcept {
    return kWaveNames[std::clamp(waveIndex, 0, 33)];
}

const char* chorusDisplayName(int chorusMode) noexcept {
    return kChorusNames[std::clamp(chorusMode, 0, 7)];
}

const char* lfoShapeDisplayName(int lfoShape) noexcept {
    return kLfoShapeNames[std::clamp(lfoShape, 0, 6)];
}

const char* alanMBankAPatchName(int slot0to49) noexcept {
    return kAlanMBankANames[std::clamp(slot0to49, 0, 49)];
}

const char* alanMBankBPatchName(int slot0to49) noexcept {
    return kAlanMBankBNames[std::clamp(slot0to49, 0, 49)];
}

const char* romFactoryPatchName(int slot0to49) noexcept {
    return kRomFactoryNames[std::clamp(slot0to49, 0, 49)];
}

std::string inferDescriptivePatchName(const K3Patch& p, int slot0to49) {
    char buf[32];
    const char* role = "Hybrid";
    if (p.osc1Wave == 32 || p.osc2Wave == 32) role = "Additive";
    else if (p.osc1Wave == 33 || p.osc2Wave == 33) role = "Air Wave";
    else if (p.monoMode) role = "Solo Lead";
    else if (p.vcaAttack >= 7) role = "Warm Pad";
    else if (p.vcaSustain <= 4 && p.vcaDecay <= 15) role = "Pluck";
    else if (p.osc1Range == 0 && p.vcfCutoff <= 46) role = "Bass";
    else if (p.chorus == 3) role = "Ensemble";
    std::snprintf(buf, sizeof(buf), "Tone %02d %s", std::clamp(slot0to49 + 1, 1, 99), role);
    return buf;
}

bool parseK3Sysex(const uint8_t* data, size_t len, ParsedSysex& out) {
    out = ParsedSysex{};
    if (data == nullptr || len < 10u)
        return false;

    bool anyValid = false;
    std::vector<std::pair<int, RawTone>> multiSingles;

    size_t pos = 0u;
    while (pos < len) {
        while (pos < len && data[pos] != 0xF0u)
            ++pos;
        if (pos >= len)
            break;
        size_t end = pos + 1u;
        while (end < len && data[end] != 0xF7u)
            ++end;
        if (end >= len)
            break;

        const size_t msgLen = end - pos + 1u;
        const uint8_t* m = data + pos;
        // K3 SysEx framing: F0 40 <ch> <func> 00 01 <slot> <nibbles...> F7
        if (msgLen >= 10u && m[1] == 0x40u && m[4] == 0x00u && m[5] == 0x01u) {
            const uint8_t func = m[3];
            const uint8_t slot = m[6];
            const uint8_t* payload = m + 7u;
            const size_t payloadLen = msgLen - 8u;

            if (func == 0x20u) {
                if (slot < 100u && payloadLen == kRawToneSize * 2u) {
                    RawTone t{};
                    if (decodeNibbles(payload, kRawToneSize, t.data())) {
                        t[34] = computeToneChecksum(t);
                        out.hasSingleTone = true;
                        out.singleToneSlot = slot;
                        out.singleTone = t;
                        multiSingles.emplace_back(static_cast<int>(slot), t);
                        anyValid = true;
                    }
                } else if ((slot == 0x64u || slot == 0x65u) && payloadLen == kRawStoredWaveSize * 2u) {
                    RawStoredWave w{};
                    if (decodeNibbles(payload, kRawStoredWaveSize, w.data())) {
                        out.hasAdditiveWave = true;
                        out.isCartridgeWave = (slot == 0x65u);
                        out.additiveHarmonics = unpackStoredAdditiveWave(w);
                        anyValid = true;
                    }
                } else if (slot == 0x66u && payloadLen == 257u * 2u) {
                    std::array<uint8_t, 257> w128{};
                    if (decodeNibbles(payload, 257u, w128.data())) {
                        AdditiveHarmonics h{};
                        for (size_t i = 0; i < 128u; ++i) {
                            const uint8_t hn = w128[i * 2u];
                            const uint8_t lv = w128[i * 2u + 1u];
                            if (hn >= 1u && hn <= 128u && lv <= 31u)
                                h[static_cast<size_t>(hn - 1u)] = lv;
                        }
                        out.hasAdditiveWave = true;
                        out.additiveHarmonics = h;
                        anyValid = true;
                    }
                }
            } else if (func == 0x21u && (slot == 0x00u || slot == 0x01u)
                       && payloadLen == kTonesPerBank * kRawToneSize * 2u) {
                bool ok = true;
                for (int t = 0; t < kTonesPerBank; ++t) {
                    if (!decodeNibbles(payload + static_cast<size_t>(t) * kRawToneSize * 2u,
                                       kRawToneSize, out.bankTones[static_cast<size_t>(t)].data())) {
                        ok = false;
                        break;
                    }
                    out.bankTones[static_cast<size_t>(t)][34] = computeToneChecksum(out.bankTones[static_cast<size_t>(t)]);
                }
                if (ok) {
                    out.hasBank = true;
                    out.isCartridgeBank = (slot == 0x01u);
                    anyValid = true;
                }
            }
        }
        pos = end + 1u;
    }

    // Also promote 50 concatenated single-tone dumps into a complete bank automatically.
    if (!out.hasBank && multiSingles.size() >= static_cast<size_t>(kTonesPerBank)) {
        for (int i = 0; i < kTonesPerBank; ++i)
            out.bankTones[static_cast<size_t>(i)] = packTone(makeInitPatch());
        for (size_t i = 0; i < multiSingles.size(); ++i) {
            const int dst = (multiSingles[i].first % kTonesPerBank);
            out.bankTones[static_cast<size_t>(dst)] = multiSingles[i].second;
        }
        out.hasBank = true;
    }
    return anyValid;
}

std::vector<uint8_t> buildSingleToneSysex(const RawTone& tone, int slot0to99, int midiCh0to15) {
    RawTone clean = tone;
    clean[34] = computeToneChecksum(clean);
    std::vector<uint8_t> out;
    out.reserve(8u + kRawToneSize * 2u);
    out.push_back(0xF0u);
    out.push_back(0x40u);
    out.push_back(static_cast<uint8_t>(midiCh0to15 & 0x0F));
    out.push_back(0x20u);
    out.push_back(0x00u);
    out.push_back(0x01u);
    out.push_back(static_cast<uint8_t>(std::clamp(slot0to99, 0, 99)));
    appendNibbles(out, clean.data(), kRawToneSize);
    out.push_back(0xF7u);
    return out;
}

std::vector<uint8_t> buildAdditiveWaveSysex(const AdditiveHarmonics& harmonics, bool full128Temp, int midiCh0to15) {
    std::vector<uint8_t> out;
    if (full128Temp) {
        std::array<uint8_t, 257> raw{};
        uint32_t chk = 0u;
        for (size_t i = 0; i < 128u; ++i) {
            const uint8_t hn = static_cast<uint8_t>(i + 1u);
            const uint8_t lv = std::min<uint8_t>(harmonics[i], 31u);
            raw[i * 2u] = hn;
            raw[i * 2u + 1u] = lv;
            chk += uint32_t(hn) + uint32_t(lv);
        }
        raw[256] = static_cast<uint8_t>(chk & 0xFFu);
        out.reserve(8u + 257u * 2u);
        out.push_back(0xF0u);
        out.push_back(0x40u);
        out.push_back(static_cast<uint8_t>(midiCh0to15 & 0x0F));
        out.push_back(0x20u);
        out.push_back(0x00u);
        out.push_back(0x01u);
        out.push_back(0x66u);
        appendNibbles(out, raw.data(), raw.size());
        out.push_back(0xF7u);
        return out;
    }

    const RawStoredWave packed = packStoredAdditiveWave(harmonics);
    out.reserve(8u + kRawStoredWaveSize * 2u);
    out.push_back(0xF0u);
    out.push_back(0x40u);
    out.push_back(static_cast<uint8_t>(midiCh0to15 & 0x0F));
    out.push_back(0x20u);
    out.push_back(0x00u);
    out.push_back(0x01u);
    out.push_back(0x64u);
    appendNibbles(out, packed.data(), packed.size());
    out.push_back(0xF7u);
    return out;
}

std::vector<uint8_t> buildBankSysex(const std::array<RawTone, kTonesPerBank>& tones,
                                    const AdditiveHarmonics* optionalWave,
                                    bool cartridge,
                                    int midiCh0to15) {
    std::vector<uint8_t> out;
    out.reserve(8u + kTonesPerBank * kRawToneSize * 2u + 140u);
    out.push_back(0xF0u);
    out.push_back(0x40u);
    out.push_back(static_cast<uint8_t>(midiCh0to15 & 0x0F));
    out.push_back(0x21u);
    out.push_back(0x00u);
    out.push_back(0x01u);
    out.push_back(cartridge ? 0x01u : 0x00u);
    for (int i = 0; i < kTonesPerBank; ++i) {
        RawTone clean = tones[static_cast<size_t>(i)];
        clean[34] = computeToneChecksum(clean);
        appendNibbles(out, clean.data(), kRawToneSize);
    }
    out.push_back(0xF7u);

    if (optionalWave != nullptr) {
        const RawStoredWave packed = packStoredAdditiveWave(*optionalWave);
        out.push_back(0xF0u);
        out.push_back(0x40u);
        out.push_back(static_cast<uint8_t>(midiCh0to15 & 0x0F));
        out.push_back(0x20u);
        out.push_back(0x00u);
        out.push_back(0x01u);
        out.push_back(cartridge ? 0x65u : 0x64u);
        appendNibbles(out, packed.data(), packed.size());
        out.push_back(0xF7u);
    }
    return out;
}

std::array<uint8_t, 10> buildParamChangeSysex(int k3ParamNum1to39, uint8_t encodedByte, int midiCh0to15) noexcept {
    return {
        0xF0u,
        0x40u,
        static_cast<uint8_t>(midiCh0to15 & 0x0F),
        0x10u,
        0x00u,
        0x01u,
        static_cast<uint8_t>(std::clamp(k3ParamNum1to39, 1, 39)),
        static_cast<uint8_t>((encodedByte >> 4) & 0x0Fu),
        static_cast<uint8_t>(encodedByte & 0x0Fu),
        0xF7u
    };
}

} // namespace k3
