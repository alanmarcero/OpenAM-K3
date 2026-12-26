// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace k3 {

struct K3RomChipInfo {
    bool present = false;
    bool synthesizedFallback = false;
    std::string sourceName;
    uint32_t crc32 = 0u;
    std::string sha256;
    size_t size = 0u;
};

struct K3RomSet {
    static constexpr size_t kOsSize   = 32768u; // 6P-16 (27C256) 8031 Main OS + Factory Tones + Pitch/Sine/EG tables
    static constexpr size_t kPromSize = 8192u;  // 6P-11 & 6P-12 (27C64D) Hardware Interpolator & Dyadic Mipmap PROMs
    static constexpr size_t kWaveSize = 32768u; // 6P-09 & 6P-10 (27C256) 32-Wavetable Base & Signed-Delta Wave ROMs

    // Verified factory K3 / K3m ROM CRC32 digests.
    static constexpr uint32_t kCrc6P16 = 0x67d2d93du;
    static constexpr uint32_t kCrc6P11 = 0x0353f36du;
    static constexpr uint32_t kCrc6P12 = 0xdf336ab9u;
    static constexpr uint32_t kCrc6P09 = 0x875057a3u;
    static constexpr uint32_t kCrc6P10 = 0x1d7824c2u;

    // Optional alternate custom wave ROMs present in community archives.
    static constexpr uint32_t kCrcJl09 = 0x45c31fb4u;
    static constexpr uint32_t kCrcJl10 = 0x457ffbb7u;

    std::array<uint8_t, kOsSize> os6P16{};
    std::array<uint8_t, kPromSize> prom6P11{};
    std::array<uint8_t, kPromSize> prom6P12{};
    std::array<uint8_t, kWaveSize> wave6P09{};
    std::array<uint8_t, kWaveSize> wave6P10{};

    K3RomChipInfo os6P16Info{};
    K3RomChipInfo prom6P11Info{};
    K3RomChipInfo prom6P12Info{};
    K3RomChipInfo wave6P09Info{};
    K3RomChipInfo wave6P10Info{};

    std::string firmwareRevision;
    std::string warning;

    bool isComplete() const noexcept {
        return os6P16Info.present
            && prom6P11Info.present
            && prom6P12Info.present
            && wave6P09Info.present
            && wave6P10Info.present;
    }

    bool hasAllFiveAuthenticChips() const noexcept {
        return isComplete()
            && !prom6P11Info.synthesizedFallback
            && !prom6P12Info.synthesizedFallback;
    }
};

uint32_t computeCrc32(const uint8_t* data, size_t len) noexcept;
std::string computeSha256Hex(const uint8_t* data, size_t len);
std::string formatHex32(uint32_t v);

// Synthesize combinational logic equivalents of 6P-11 and 6P-12 if a user loads a socketed-only 3-ROM dump.
void fillCombinationalPromFallbacks(K3RomSet& set) noexcept;

bool ingestRomBlob(K3RomSet& set, const std::string& sourceName, const uint8_t* data, size_t len);
int ingestZipBytes(K3RomSet& set, const uint8_t* zipData, size_t zipLen);
bool ingestRomPath(K3RomSet& set, const std::string& path);

// Standard user ROM discovery directories (Documents/Alan Marcero/OpenAM-K3/ROMs, Documents/OpenAM-K3/ROMs).
std::vector<std::string> defaultRomSearchPaths();

} // namespace k3
