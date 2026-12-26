// SPDX-License-Identifier: MPL-2.0
#include "DumpPath.h"
#include "hw/K3Rom.h"
#include "hw/K3WaveOsc.h"
#include "sysex/K3Patch.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <vector>

#define K3_CHECK(cond) do { if (!(cond)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); std::abort(); } } while (0)

namespace {

std::vector<uint8_t> readBinaryFile(const std::string& path) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs)
        return {};
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(ifs)),
                                std::istreambuf_iterator<char>());
}

void testPatchSignMagnitudeAndSysexRoundTrip() {
    k3::K3Patch p = k3::makeInitPatch();
    p.osc1Wave = 2;
    p.osc1Range = 1;
    p.portaSpeed = 47;
    p.portaOn = true;
    p.osc2Wave = 32;
    p.osc2Coarse = -12;
    p.osc2Fine = -7;
    p.balance = -11;
    p.autoBendDepth = -23;
    p.pitchBendRange = 7;
    p.monoMode = true;
    p.vcfCutoff = 84;
    p.vcfResonance = 19;
    p.lowCutHpf = 14;
    p.vcfEnvAmount = 25;
    p.vcfAttack = 5;
    p.vcfDecay = 18;
    p.vcfSustain = 12;
    p.vcfRelease = 16;
    p.vcaLevel = 30;
    p.vcaAttack = 2;
    p.vcaDecay = 15;
    p.vcaSustain = 22;
    p.vcaRelease = 13;
    p.lfoShape = 5;
    p.lfoSpeed = 61;
    p.delayTime = 9;
    p.lfoToOsc = 6;
    p.lfoToVcf = 11;
    p.lfoToVca = 4;
    p.pressToBalance = 5;
    p.pressToVcf = 9;
    p.pressToVca = 3;
    p.keyToVcf = 12;
    p.keyToVca = 4;
    p.pressToLfoOsc = 8;
    p.velToVcf = -9;
    p.velToVca = -6;
    p.chorus = 3;

    const auto raw = k3::packTone(p);
    K3_CHECK(k3::verifyToneChecksum(raw));
    // Verify sign-magnitude bit 7 (0x80 | mag) on negative parameters
    K3_CHECK(raw[3]  == (0x80u | 12u));
    K3_CHECK(raw[4]  == (0x80u | 7u));
    K3_CHECK(raw[5]  == (0x80u | 11u));
    K3_CHECK(raw[6]  == (0x80u | 23u));
    K3_CHECK(raw[30] == (0x80u | 9u));
    K3_CHECK(raw[31] == (0x80u | 6u));
    K3_CHECK(raw[18] == 14u); // VCF Low Cut sits at t[18]
    // Verify 6P-16 verified nibble packing at t[27..29] (R7 = 31..36)
    K3_CHECK(raw[27] == ((4u << 4) | 12u)); // (keyToVca << 4) | keyToVcf
    K3_CHECK(raw[28] == ((9u << 4) | 5u));  // (pressToVcf << 4) | pressToBalance
    K3_CHECK(raw[29] == ((8u << 4) | 3u));  // (pressToLfoOsc << 4) | pressToVca

    const auto u = k3::unpackTone(raw);
    for (int pNum = 1; pNum <= 39; ++pNum) {
        if (pNum == 16 || pNum == 22)
            continue;
        K3_CHECK(k3::getNativeParamValue(u, pNum) == k3::getNativeParamValue(p, pNum));
    }
    K3_CHECK(u.portaOn == p.portaOn);
    K3_CHECK(u.monoMode == p.monoMode);

    // Single Tone SysEx (78 bytes)
    const auto singleSyx = k3::buildSingleToneSysex(raw, 17, 0);
    K3_CHECK(singleSyx.size() == 78u);
    k3::ParsedSysex parsedSingle;
    K3_CHECK(k3::parseK3Sysex(singleSyx.data(), singleSyx.size(), parsedSingle));
    K3_CHECK(parsedSingle.hasSingleTone);
    K3_CHECK(parsedSingle.singleToneSlot == 17);
    K3_CHECK(parsedSingle.singleTone == raw);

    // Stored Additive Wave SysEx (138 bytes) & Full 128-Harmonic Wave SysEx
    const auto vocal = k3::makeAdditivePreset(k3::AdditivePreset::VocalFormant);
    const auto waveSyx64 = k3::buildAdditiveWaveSysex(vocal, false, 0);
    K3_CHECK(waveSyx64.size() == 138u);
    k3::ParsedSysex parsedWave;
    K3_CHECK(k3::parseK3Sysex(waveSyx64.data(), waveSyx64.size(), parsedWave));
    K3_CHECK(parsedWave.hasAdditiveWave);
    K3_CHECK(parsedWave.additiveHarmonics[3] > 0u);
}

void testBundledAlanMBanks() {
    for (const char* bankFile : {"Alan_M_K3_Bank_A.syx", "Alan_M_K3_Bank_B.syx"}) {
        const auto path = k3_test::bundledBankPath(bankFile);
        K3_CHECK(!path.empty());
        const auto bytes = readBinaryFile(path);
        K3_CHECK(bytes.size() == 3646u); // 3508B All-50-Tone Dump + 138B Additive Wave Dump

        k3::ParsedSysex parsed;
        K3_CHECK(k3::parseK3Sysex(bytes.data(), bytes.size(), parsed));
        K3_CHECK(parsed.hasBank);
        K3_CHECK(parsed.hasAdditiveWave);
        for (int i = 0; i < k3::kTonesPerBank; ++i) {
            K3_CHECK(k3::verifyToneChecksum(parsed.bankTones[static_cast<size_t>(i)]));
            const auto patch = k3::unpackTone(parsed.bankTones[static_cast<size_t>(i)]);
            K3_CHECK(patch.osc1Wave >= 1u && patch.osc1Wave <= 33u);
            K3_CHECK(patch.vcaLevel > 0u);
        }
    }
}

void testRealFiveRomArchiveAndWaveOsc() {
    const auto zipPath = k3_test::findK3RomZipPath();
    if (zipPath.empty()) {
        std::printf("[SKIP] Real K3 5-ROM archive not present on this machine\n");
        return;
    }

    k3::K3RomSet rom;
    K3_CHECK(k3::ingestRomPath(rom, zipPath));
    K3_CHECK(rom.isComplete());
    K3_CHECK(rom.hasAllFiveAuthenticChips());
    K3_CHECK(rom.os6P16Info.crc32   == k3::K3RomSet::kCrc6P16);
    K3_CHECK(rom.prom6P11Info.crc32 == k3::K3RomSet::kCrc6P11);
    K3_CHECK(rom.prom6P12Info.crc32 == k3::K3RomSet::kCrc6P12);
    K3_CHECK(rom.wave6P09Info.crc32 == k3::K3RomSet::kCrc6P09);
    K3_CHECK(rom.wave6P10Info.crc32 == k3::K3RomSet::kCrc6P10);

    // Verify Wave 1 (blk 31 = Pure Sine), Wave 2 (blk 30 = Saw), Wave 3 (blk 29 = Square) produce clean non-silent waveforms
    std::array<uint8_t, 1024> userBase{}, userDelta{};
    k3::buildDyadicUserWaveRam(k3::makeDefaultAdditiveHarmonics(), userBase, userDelta);

    for (uint8_t wave : {uint8_t(1), uint8_t(2), uint8_t(3), uint8_t(32)}) {
        k3::K3WaveOsc osc;
        double energy = 0.0;
        const uint32_t inc440 = static_cast<uint32_t>(std::llround((440.0 / k3::K3WaveOsc::kCrystalOscClockHz) * 16777216.0));
        for (int i = 0; i < 1024; ++i) {
            const double s = osc.stepHostSample(inc440, wave, 48000.0, true, rom, userBase, userDelta);
            K3_CHECK(std::isfinite(s));
            energy += s * s;
        }
        K3_CHECK(energy > 5.0);
    }
}

} // namespace

int main() {
    testPatchSignMagnitudeAndSysexRoundTrip();
    testBundledAlanMBanks();
    testRealFiveRomArchiveAndWaveOsc();
    std::printf("[PASS] test_k3_rom_and_sysex\n");
    return 0;
}
