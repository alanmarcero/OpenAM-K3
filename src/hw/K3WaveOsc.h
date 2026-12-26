// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "hw/K3Rom.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace k3 {

// Exact 1986 K3 / K3m 4-ROM + User-Wave-RAM Digital Wavetable Oscillator Circuit:
//   - Crystal TDM clock: 12,000,000 Hz / 288 = 41,666.6667 Hz (250 kHz / 6 voices)
//   - 24-bit phase accumulator (phase24 += inc24 per 41.667 kHz tick)
//   - Octave bandlimit mipmap & 3-bit interpolation index decoded directly through PROM 6P-12:
//       addr12 = (min(63, inc24 >> 15) << 6) | ((phase24 >> 13) & 0x3F)
//       m12    = prom6P12[addr12]
//       wa10   = (((phase24 >> 19) & 0x1F) << 5) | ((m12 >> 3) & 0x1F)
//       k3bit  = m12 & 0x07
//   - Wave select:
//       0x00       -> ROM wave 0 (flat 0x80 silence)
//       0x01..0x1F -> ROM waves 1..31 from 6P-09 (base u8) + 6P-10 (signed delta s8)
//       0x20..0x21 -> User Additive Wave RAM (0xB000..0xB3FF base u8 + 0xA800..0xABFF signed delta s8)
//   - Hardware 3-bit linear interpolator PROM 6P-11 + 8-bit 74LS283 adder:
//       out_u8 = (base_u8 + prom6P11[(k3bit << 8) | delta_u8]) & 0xFF
struct K3WaveOsc {
    static constexpr double kCrystalOscClockHz = 12000000.0 / 288.0; // 41,666.6667 Hz

    uint32_t phase24 = 0u;
    double clockPhase = 0.0;
    double prevDacSample = 0.0;
    double curDacSample = 0.0;

    void reset() noexcept {
        phase24 = 0u;
        clockPhase = 0.0;
        prevDacSample = 0.0;
        curDacSample = 0.0;
    }

    static inline uint8_t evaluateHardwareSampleU8(
        uint32_t ph24,
        uint32_t inc24,
        uint8_t waveSelect,
        const K3RomSet& rom,
        const std::array<uint8_t, 1024>& userBaseRam,
        const std::array<uint8_t, 1024>& userDeltaRam) noexcept
    {
        if (waveSelect == 0u || inc24 == 0u)
            return 0x80u;

        const uint32_t oct6 = std::min<uint32_t>(63u, inc24 >> 15);
        const uint32_t lo6 = (ph24 >> 13) & 0x3Fu;
        const uint8_t m12 = rom.prom6P12[(oct6 << 6) | lo6];
        const uint32_t hi5 = (ph24 >> 19) & 0x1Fu;
        const uint32_t wa10 = (hi5 << 5) | ((uint32_t(m12) >> 3) & 0x1Fu);
        const uint32_t interp3 = uint32_t(m12) & 0x07u;

        uint8_t baseU8 = 0x80u;
        uint8_t deltaU8 = 0x00u;
        if (waveSelect <= 0x1Fu) {
            const size_t blk = (32u - static_cast<size_t>(waveSelect)) & 0x1Fu;
            const size_t addr15 = (blk << 10) | wa10;
            baseU8 = rom.wave6P09[addr15];
            deltaU8 = rom.wave6P10[addr15];
        } else if (waveSelect == 0x20u || waveSelect == 0x21u) {
            baseU8 = userBaseRam[wa10];
            deltaU8 = userDeltaRam[wa10];
        }
        const uint8_t scaledDelta = rom.prom6P11[(interp3 << 8) | deltaU8];
        return static_cast<uint8_t>((uint32_t(baseU8) + uint32_t(scaledDelta)) & 0xFFu);
    }

    // Advance one host audio sample:
    // - authenticDac == true: steps the physical 41.667 kHz TDM sample-and-hold DAC with continuous-time boxcar integration
    // - authenticDac == false: evaluates the hardware mipmap/interpolator directly at host sample rate for hi-fi smoothness
    inline double stepHostSample(
        uint32_t inc24,
        uint8_t waveSelect,
        double hostSr,
        bool authenticDac,
        const K3RomSet& rom,
        const std::array<uint8_t, 1024>& userBaseRam,
        const std::array<uint8_t, 1024>& userDeltaRam) noexcept
    {
        if (waveSelect == 0u || inc24 == 0u)
            return 0.0;

        if (!authenticDac) {
            const double ratio = kCrystalOscClockHz / std::max(8000.0, hostSr);
            const uint32_t hostInc24 = static_cast<uint32_t>(std::llround(double(inc24) * ratio));
            const uint8_t u8 = evaluateHardwareSampleU8(phase24, inc24, waveSelect, rom, userBaseRam, userDeltaRam);
            phase24 = (phase24 + hostInc24) & 0x00FFFFFFu;
            return (double(u8) - 128.0) * (1.0 / 128.0);
        }

        const double clkInc = kCrystalOscClockHz / std::max(8000.0, hostSr);
        double nextClk = clockPhase + clkInc;
        if (nextClk < 1.0) {
            clockPhase = nextClk;
            return curDacSample;
        }

        const double invClkInc = 1.0 / clkInc;
        double tCursor = 0.0;
        double acc = 0.0;
        double curVal = curDacSample;
        while (nextClk >= 1.0) {
            nextClk -= 1.0;
            const double tEdge = std::clamp(1.0 - nextClk * invClkInc, tCursor, 1.0);
            acc += curVal * (tEdge - tCursor);
            tCursor = tEdge;

            const uint8_t u8 = evaluateHardwareSampleU8(phase24, inc24, waveSelect, rom, userBaseRam, userDeltaRam);
            phase24 = (phase24 + inc24) & 0x00FFFFFFu;
            prevDacSample = curVal;
            curVal = (double(u8) - 128.0) * (1.0 / 128.0);
        }
        acc += curVal * (1.0 - tCursor);
        curDacSample = curVal;
        clockPhase = nextClk;
        return acc;
    }
};

} // namespace k3
