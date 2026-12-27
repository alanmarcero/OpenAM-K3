// SPDX-License-Identifier: MPL-2.0
#include "DumpPath.h"
#include "dsp/K3StandaloneEngine.h"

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

double computeRms(const float* L, const float* R, int n) {
    double sum = 0.0;
    for (int i = 0; i < n; ++i) {
        K3_CHECK(std::isfinite(L[i]));
        K3_CHECK(std::isfinite(R[i]));
        sum += 0.5 * (double(L[i]) * double(L[i]) + double(R[i]) * double(R[i]));
    }
    return (n > 0) ? std::sqrt(sum / double(n)) : 0.0;
}

void testAll34WavesAndAdditiveDrawbars() {
    k3::K3StandaloneEngine eng;
    eng.prepare(48000.0);

    // Wave 0 + Wave 0 => pure silence
    k3::K3Patch p = k3::makeInitPatch();
    p.osc1Wave = 0;
    p.osc2Wave = 0;
    p.vcfCutoff = 90;
    p.chorus = 0;
    eng.setPatch(p);
    eng.noteOn(60, 110);
    std::vector<float> L(2048, 0.0f), R(2048, 0.0f);
    eng.render(L.data(), R.data(), 2048);
    K3_CHECK(computeRms(L.data(), R.data(), 2048) < 1e-6);

    // Waves 1..33 all produce clean audible output
    for (uint8_t w = 1u; w <= 33u; ++w) {
        eng.reset();
        p.osc1Wave = w;
        p.osc2Wave = 0;
        p.balance = -15; // full OSC 1
        eng.setPatch(p);
        eng.noteOn(60, 110);
        eng.render(L.data(), R.data(), 2048);
        const double rms = computeRms(L.data(), R.data(), 2048);
        K3_CHECK(rms > 0.005);
    }

    // Verify User Additive Wave #32 reacts to live 128-harmonic drawbar edits
    eng.reset();
    p.osc1Wave = 32;
    p.osc2Wave = 0;
    p.balance = -15;
    p.vcfCutoff = 99;
    eng.setPatch(p);

    k3::AdditiveHarmonics h1{};
    h1[0] = 31; // pure H1 sine
    eng.setAdditiveHarmonics(h1);
    eng.noteOn(60, 110);
    std::vector<float> sinL(2048), sinR(2048);
    eng.render(sinL.data(), sinR.data(), 2048);

    eng.reset();
    eng.setAdditiveHarmonics(k3::makeAdditivePreset(k3::AdditivePreset::Metallic));
    eng.noteOn(60, 110);
    std::vector<float> metL(2048), metR(2048);
    eng.render(metL.data(), metR.data(), 2048);

    double diffAcc = 0.0;
    for (size_t i = 512; i < 2048; ++i)
        diffAcc += std::abs(double(sinL[i]) - double(metL[i]));
    K3_CHECK(diffAcc > 10.0);
}

void testSsm2044SelfOscillationAndChorusModes() {
    // 1. SSM2044 4-pole filter self-oscillation at maximum feedback k = 4.32
    k3::Ssm2044Filter vcf;
    vcf.setSampleRate(48000.0);
    vcf.reset();
    double selfOscEnergy = 0.0;
    for (int i = 0; i < 4096; ++i) {
        const double exc = (i < 8) ? 0.02 : 0.0;
        const double y = vcf.process(exc, 880.0, 4.32);
        K3_CHECK(std::isfinite(y));
        if (i >= 2048)
            selfOscEnergy += y * y;
    }
    K3_CHECK(selfOscEnergy > 1.0);

    // 2. MN3009 Stereo BBD Chorus modes 1..7 produce decorrelated stereo L != R; mode 0 is mono L == R
    k3::K3StandaloneEngine eng;
    eng.prepare(48000.0);
    k3::K3Patch p = k3::makeInitPatch();
    p.osc1Wave = 2;
    p.osc2Wave = 3;
    p.vcfCutoff = 82;

    for (uint8_t mode = 0u; mode <= 7u; ++mode) {
        eng.reset();
        p.chorus = mode;
        eng.setPatch(p);
        eng.noteOn(60, 108);
        std::vector<float> L(4096), R(4096);
        eng.render(L.data(), R.data(), 4096);
        K3_CHECK(computeRms(L.data(), R.data(), 4096) > 0.01);

        double stereoDiff = 0.0;
        for (size_t i = 1024; i < 4096; ++i)
            stereoDiff += std::abs(double(L[i]) - double(R[i]));
        if (mode == 0u)
            K3_CHECK(stereoDiff < 1e-5);
        else
            K3_CHECK(stereoDiff > 5.0);
    }
}

void testSampleRatesAndBlockSizes() {
    for (double sr : {44100.0, 48000.0, 96000.0, 192000.0}) {
        k3::K3StandaloneEngine eng;
        eng.prepare(sr);
        eng.setPatch(k3::makeInitPatch());
        eng.noteOn(60, 100);
        eng.noteOn(64, 100);
        eng.noteOn(67, 100);

        // Advance past sample-0 zero crossing & 4-pole VCF group delay before testing 1-sample blocks
        std::vector<float> warmL(64), warmR(64);
        eng.render(warmL.data(), warmR.data(), 64);

        for (int blk : {1, 7, 64, 256, 2048}) {
            std::vector<float> L(static_cast<size_t>(blk)), R(static_cast<size_t>(blk));
            eng.render(L.data(), R.data(), blk);
            K3_CHECK(computeRms(L.data(), R.data(), blk) > 1e-4);
        }
        eng.allSoundOff();
        std::vector<float> silL(256), silR(256);
        eng.render(silL.data(), silR.data(), 256);
        K3_CHECK(computeRms(silL.data(), silR.data(), 256) < 1e-6);
    }
}

void testAll100TranslatedPatchesStandalone() {
    k3::K3StandaloneEngine eng;
    eng.prepare(48000.0);

    int audibleCount = 0;
    for (const char* bankFile : {"Alan_M_K3_Bank_A.syx", "Alan_M_K3_Bank_B.syx"}) {
        const auto bytes = readBinaryFile(k3_test::bundledBankPath(bankFile));
        K3_CHECK(bytes.size() == 3646u);
        k3::ParsedSysex parsed;
        K3_CHECK(k3::parseK3Sysex(bytes.data(), bytes.size(), parsed) && parsed.hasBank);
        if (parsed.hasAdditiveWave)
            eng.setAdditiveHarmonics(parsed.additiveHarmonics);

        for (int slot = 0; slot < k3::kTonesPerBank; ++slot) {
            eng.reset();
            eng.setPatch(k3::unpackTone(parsed.bankTones[static_cast<size_t>(slot)]));
            // Trigger C2 + C4 + G4 so deep sub-bass patches (cutoff=4) and bright leads/pads all speak in range
            eng.noteOn(36, 120);
            eng.noteOn(60, 118);
            eng.noteOn(67, 112);

            std::vector<float> L(12288), R(12288);
            eng.render(L.data(), R.data(), 12288);
            if (computeRms(L.data(), R.data(), 12288) > 1e-5)
                ++audibleCount;
        }
    }
    std::printf("[test_k3_standalone_dsp] Zero-ROM Standalone audible translated patches: %d / 100\n", audibleCount);
    K3_CHECK(audibleCount == 100);
}

void test24VoicePolyphony() {
    k3::K3StandaloneEngine eng;
    eng.prepare(48000.0);
    k3::K3Patch p = k3::makeInitPatch();
    p.chorus = 0;
    p.vcaAttack = 0;
    p.vcaSustain = 31;
    p.vcfCutoff = 85;
    eng.setPatch(p);
    eng.setVoiceSpread(0.75f);

    K3_CHECK(k3::K3StandaloneEngine::kMaxVoices == 24);
    for (int i = 0; i < 24; ++i)
        eng.noteOn(48 + i, 100);

    std::vector<float> L(4096, 0.0f), R(4096, 0.0f);
    eng.render(L.data(), R.data(), 4096);
    K3_CHECK(eng.activeVoiceCount() == 24);
    K3_CHECK(computeRms(L.data(), R.data(), 4096) > 0.01);

    double stereoDiff = 0.0;
    for (size_t i = 512; i < 4096; ++i)
        stereoDiff += std::abs(double(L[i]) - double(R[i]));
    K3_CHECK(stereoDiff > 1.0);

    const auto leds = eng.hardwareVoiceLevels();
    for (float lv : leds)
        K3_CHECK(lv > 0.1f);

    eng.allSoundOff();
    K3_CHECK(eng.activeVoiceCount() == 0);
}

} // namespace

int main() {
    testAll34WavesAndAdditiveDrawbars();
    testSsm2044SelfOscillationAndChorusModes();
    testSampleRatesAndBlockSizes();
    test24VoicePolyphony();
    testAll100TranslatedPatchesStandalone();
    std::printf("[PASS] test_k3_standalone_dsp\n");
    return 0;
}
