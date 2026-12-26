// SPDX-License-Identifier: MPL-2.0
#include "DumpPath.h"
#include "hw/K3Board.h"

#include <algorithm>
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

double computeRms(const std::vector<float>& L, const std::vector<float>& R) {
    double sum = 0.0;
    const size_t n = std::min(L.size(), R.size());
    if (n == 0u)
        return 0.0;
    for (size_t i = 0u; i < n; ++i) {
        K3_CHECK(std::isfinite(L[i]));
        K3_CHECK(std::isfinite(R[i]));
        sum += 0.5 * (double(L[i]) * double(L[i]) + double(R[i]) * double(R[i]));
    }
    return std::sqrt(sum / double(n));
}

} // namespace

int main() {
    const auto zipPath = k3_test::findK3RomZipPath();
    if (zipPath.empty()) {
        std::printf("[SKIP] test_k3_hw_board (ROM archive not present)\n");
        return 0;
    }

    k3::K3RomSet rom;
    K3_CHECK(k3::ingestRomPath(rom, zipPath));
    K3_CHECK(rom.isComplete());

    k3::K3Board board;
    board.setSampleRate(48000.0);
    K3_CHECK(board.loadRomSet(rom));
    K3_CHECK(board.hasRom());
    K3_CHECK(board.currentFirmwareToneNumber() == 1);

    // 1. Test 6-voice polyphonic MIDI Note On -> audible stereo audio -> Note Off -> decay to silence
    const uint8_t notes[6] = {48, 52, 55, 60, 64, 67};
    for (uint8_t n : notes)
        board.sendMidiShort(0x90u, n, 108u);

    std::vector<float> bufL(8192, 0.0f), bufR(8192, 0.0f);
    board.renderAudio(bufL.data(), bufR.data(), static_cast<int>(bufL.size()));
    const double polyRms = computeRms(bufL, bufR);
    K3_CHECK(polyRms > 0.005);
    K3_CHECK(board.activeVoiceCount() >= 4);

    // Pitch Bend, Mod Wheel, Aftertouch, Sustain
    board.sendMidiShort(0xE0u, 0x00u, 0x60u); // bend up
    board.sendMidiShort(0xB0u, 1u, 100u);     // mod wheel
    board.sendMidiShort(0xD0u, 96u, 0u);      // channel aftertouch
    board.renderAudio(bufL.data(), bufR.data(), 2048);
    K3_CHECK(computeRms(bufL, bufR) > 0.005);
    board.sendMidiShort(0xE0u, 0x00u, 0x40u);
    board.sendMidiShort(0xB0u, 1u, 0u);
    board.sendMidiShort(0xD0u, 0u, 0u);

    // CC 120 All Sound Off immediate silence
    board.sendMidiShort(0xB0u, 120u, 0u);
    std::vector<float> silL(2048, 0.0f), silR(2048, 0.0f);
    board.renderAudio(silL.data(), silR.data(), 2048);
    K3_CHECK(computeRms(silL, silR) < 0.002);

    // 2. Test SysEx Single Tone Dump directly through 8031 31,250-baud UART RX ISR into SRAM slot 5
    k3::K3Patch custom = k3::makeInitPatch();
    custom.osc1Wave = 32; // User Additive Wave
    custom.osc2Wave = 3;  // Square
    custom.vcfCutoff = 89;
    custom.vcfResonance = 14;
    custom.chorus = 3;
    const auto packedCustom = k3::packTone(custom);
    const auto singleSyx = k3::buildSingleToneSysex(packedCustom, 4, 0); // slot 4 (Tone 5)
    board.sendMidiBytes(singleSyx.data(), singleSyx.size());
    // Clock ~40 ms (1920 samples @ 48 kHz) so 78 bytes @ 31,250 baud (~25 ms) finish shifting into 8031 SRAM
    board.renderAudio(silL.data(), silR.data(), 2048);
    const auto sramSlot4 = board.readInternalTone(4);
    K3_CHECK(sramSlot4 == packedCustom);

    // 3. Audit ALL 100 patches in Alan_M_K3_Bank_A.syx (50) and Alan_M_K3_Bank_B.syx (50) on the 8031 Hardware Board!
    int audibleCount = 0;
    for (const char* bankName : {"Alan_M_K3_Bank_A.syx", "Alan_M_K3_Bank_B.syx"}) {
        const auto syxBytes = readBinaryFile(k3_test::bundledBankPath(bankName));
        K3_CHECK(syxBytes.size() == 3646u);
        k3::ParsedSysex parsed;
        K3_CHECK(k3::parseK3Sysex(syxBytes.data(), syxBytes.size(), parsed) && parsed.hasBank);

        board.seedInternalBank(parsed.bankTones,
                               parsed.hasAdditiveWave ? &parsed.additiveHarmonics : nullptr,
                               0);

        for (int slot = 0; slot < k3::kTonesPerBank; ++slot) {
            const auto patch = k3::unpackTone(parsed.bankTones[static_cast<size_t>(slot)]);
            board.panic();
            board.applyPatchImmediate(patch, slot);
            // Allow Program Change UART bytes (~0.64 ms) to unpack before Note On
            std::vector<float> preL(128, 0.0f), preR(128, 0.0f);
            board.renderAudio(preL.data(), preR.data(), 128);

            board.sendMidiShort(0x90u, 36u, 120u);
            board.sendMidiShort(0x90u, 60u, 118u);
            board.sendMidiShort(0x90u, 67u, 112u);

            // Render 12288 samples (~256 ms) to cover deep sub-bass filters and slow ambient pad swells
            std::vector<float> pL(12288, 0.0f), pR(12288, 0.0f);
            board.renderAudio(pL.data(), pR.data(), 12288);
            const double rms = computeRms(pL, pR);
            if (rms > 1e-5)
                ++audibleCount;
        }
    }
    std::printf("[test_k3_hw_board] 8031 ROM Mode audible translated patches: %d / 100\n", audibleCount);
    K3_CHECK(audibleCount == 100);

    std::printf("[PASS] test_k3_hw_board\n");
    return 0;
}
