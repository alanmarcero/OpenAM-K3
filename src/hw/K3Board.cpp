// SPDX-License-Identifier: MPL-2.0
#include "hw/K3Board.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace k3 {

K3Board::K3Board() {
    userBaseB000_.fill(0x80u);
    userDeltaA800_.fill(0x00u);

    Cpu8051::Bus bus;
    bus.readXram = [this](uint16_t addr) { return onReadXram(addr); };
    bus.writeXram = [this](uint16_t addr, uint8_t val) { onWriteXram(addr, val); };
    bus.readPortPin = [this](int port, uint8_t latch) { return onReadPort(port, latch); };
    bus.writePortLatch = [this](int port, uint8_t latch) { onWritePort(port, latch); };
    bus.onUartTx = [this](uint8_t byte) {
        const size_t next = (txHead_ + 1u) & (txRing_.size() - 1u);
        if (next != txTail_) {
            txRing_[txHead_] = byte;
            txHead_ = next;
        }
    };
    cpu_.setBus(std::move(bus));
    cpu_.setFastXram(sram_.data(), 0x8000u, static_cast<uint16_t>(sram_.size()));
    setSampleRate(48000.0);
    setVintageDrift(0.25f);
}

void K3Board::setSampleRate(double sampleRate) {
    sampleRate_ = std::clamp(sampleRate, 8000.0, 384000.0);
    cyclesPerSample_ = kCpuClockHz / sampleRate_;
    cvSmoothAlpha_ = 1.0 - std::exp(-1.0 / (0.0014 * sampleRate_));
    for (int v = 0; v < kNumVoices; ++v)
        voices_[static_cast<size_t>(v)].vcf.setSampleRate(sampleRate_);
    busHpf_.reset();
    dcBlocker_.setFixedCutoff(16.0, sampleRate_);
    dcBlocker_.reset();
    bbdChorus_.setSampleRate(sampleRate_);
}

void K3Board::setVintageDrift(float drift01) noexcept {
    vintageDrift_ = std::clamp(drift01, 0.0f, 1.0f);
    static constexpr double kDcOffsets[kNumVoices] = {-0.008, 0.006, -0.005, 0.009, -0.007, 0.005};
    static constexpr double kQTrims[kNumVoices]    = {0.994, 1.005, 0.997, 1.007, 0.993, 1.003};
    static constexpr double kCutTrims[kNumVoices]  = {0.988, 1.011, 0.994, 1.008, 0.991, 1.006};
    static constexpr double kPitchTrims[kNumVoices]= {0.9996, 1.0004, 0.9998, 1.0003, 0.9997, 1.0002};
    for (int v = 0; v < kNumVoices; ++v) {
        auto& va = voices_[static_cast<size_t>(v)];
        va.vcf.setChipFingerprint(kDcOffsets[v] * (0.35 + 0.65 * vintageDrift_),
                                  1.0 + (kQTrims[v] - 1.0) * double(vintageDrift_));
        va.cutoffTrim = 1.0 + (kCutTrims[v] - 1.0) * double(vintageDrift_);
        va.pitchTrim = 1.0 + (kPitchTrims[v] - 1.0) * double(vintageDrift_);
    }
}

bool K3Board::loadRomSet(const K3RomSet& rom) {
    if (!rom.isComplete())
        return false;
    rom_ = rom;
    cpu_.loadRom(rom_.os6P16.data(), rom_.os6P16.size());
    romLoaded_ = true;
    reset(true);
    return true;
}

void K3Board::reset(bool coldFactoryInit) {
    if (coldFactoryInit) {
        sram_.fill(0u);
        if (rom_.os6P16Info.present) {
            // Seed battery-backed SRAM 0x8000..0x87C6 directly from ROM factory image at 0x42CB..0x4A91.
            std::memcpy(sram_.data(), rom_.os6P16.data() + 0x42CBu, 0x07C7u);
            // Enable Omni ON (0x8002 = 1) and full MIDI Rx (0x8003 = 4 => Velocity + Bend/Wheel/AT + PC + SysEx ON).
            sram_[0x0000] = 0x00u; // MIDI Channel 1
            sram_[0x0002] = 0x01u; // Omni ON
            sram_[0x0003] = 0x04u; // All MIDI Rx flags enabled (0x1DC9[4] = 0xFF)
            sram_[0x0004] = 0x00u;
            sram_[0x0009] = 0x00u; // Master tune 0
            sram_[0x000A] = 0x00u; // Transpose 0
        }
    }

    dacLatches_.fill(0u);
    ledLatches_.fill(0xFFu);
    osc1Inc24_.fill(0u);
    osc2Inc24_.fill(0u);
    waveRegsA0_.fill(0u);
    switchMatrix_.fill(0u);
    userBaseB000_.fill(0x80u);
    userDeltaA800_.fill(0x00u);
    dialPendingHalfSteps_ = 0;
    dialHoldCycles_ = 0;
    dialPinA_ = true;
    dirtyParamMask_ = 0ULL;
    dirtyPortaSwitch_ = false;
    dirtyMonoSwitch_ = false;
    txHead_ = txTail_ = 0u;
    cycleAccum_ = 0.0;

    for (auto& va : voices_) {
        va.osc1.reset();
        va.osc2.reset();
        va.vcf.reset();
        va.smoothCutoffHz = 800.0;
        va.smoothVca = 0.0;
    }
    busHpf_.reset();
    dcBlocker_.reset();
    bbdChorus_.reset();
    voiceLevels_.fill(0.0f);

    if (romLoaded_) {
        cpu_.reset();
        // Authentic 1986 K3 power-on takes ~3.5M..5M Mcycles (~3.5-5 s @ 12 MHz) because L2BBE -> L276C
        // synthesizes all 6 dyadic mipmaps of User Additive Wave #32 before L3198 enables UART and L0081 unmutes 0x894F.
        int booted = 0;
        while (booted < 12000000 && sram_[0x094Fu] == 0u) {
            booted += cpu_.runCycles(50000);
        }
        cpu_.runCycles(40000);
    }
}

uint8_t K3Board::onReadXram(uint16_t addr) noexcept {
    if (addr >= 0x8000u && addr <= 0x8FFFu)
        return sram_[addr - 0x8000u];
    if (addr >= 0x9000u && addr <= 0x97FFu)
        return cartPresent_ ? cartRam_[addr - 0x9000u] : 0xFFu;
    if (addr >= 0x9800u && addr <= 0x985Fu)
        return dacLatches_[addr - 0x9800u];
    if (addr >= 0x9880u && addr <= 0x988Fu)
        return ledLatches_[addr - 0x9880u];
    if (addr >= 0xA800u && addr <= 0xABFFu)
        return userDeltaA800_[addr - 0xA800u];
    if (addr >= 0xB000u && addr <= 0xB3FFu)
        return userBaseB000_[addr - 0xB000u];
    if (addr >= 0xB800u && addr <= 0xB807u) {
        uint8_t v = switchMatrix_[addr - 0xB800u];
        if (addr == 0xB807u) {
            if (memoryProtect_) v |= 0x08u;
            else v &= static_cast<uint8_t>(~0x08u);
        }
        return v;
    }
    return 0xFFu;
}

void K3Board::onWriteXram(uint16_t addr, uint8_t val) noexcept {
    if (addr >= 0x8000u && addr <= 0x8FFFu) {
        sram_[addr - 0x8000u] = val;
        return;
    }
    if (addr >= 0x9000u && addr <= 0x97FFu) {
        if (cartPresent_)
            cartRam_[addr - 0x9000u] = val;
        return;
    }
    if (addr >= 0x9800u && addr <= 0x985Fu) {
        dacLatches_[addr - 0x9800u] = val;
        return;
    }
    if (addr >= 0x9880u && addr <= 0x988Fu) {
        ledLatches_[addr - 0x9880u] = val;
        return;
    }
    if (addr >= 0xA010u && addr <= 0xA04Fu) {
        const uint16_t off = addr - 0xA010u;
        waveRegsA0_[off] = val;
        if (addr == 0xA040u) {
            osc1WaveSel_ = static_cast<uint8_t>(val & 0x3Fu);
            return;
        }
        if (addr >= 0xA011u && addr <= 0xA03Fu) {
            const int rel = static_cast<int>(addr - 0xA011u);
            const int voice = rel >> 3;
            const int lane = rel & 7;
            if (voice >= 0 && voice < kNumVoices) {
                if (lane <= 2) {
                    const uint8_t b0 = waveRegsA0_[1 + voice * 8 + 0];
                    const uint8_t b1 = waveRegsA0_[1 + voice * 8 + 1];
                    const uint8_t b2 = waveRegsA0_[1 + voice * 8 + 2];
                    osc2Inc24_[static_cast<size_t>(voice)] = uint32_t(b0) | (uint32_t(b1) << 8) | (uint32_t(b2) << 16);
                } else if (lane >= 4 && lane <= 6) {
                    const uint8_t b0 = waveRegsA0_[1 + voice * 8 + 4];
                    const uint8_t b1 = waveRegsA0_[1 + voice * 8 + 5];
                    const uint8_t b2 = waveRegsA0_[1 + voice * 8 + 6];
                    osc1Inc24_[static_cast<size_t>(voice)] = uint32_t(b0) | (uint32_t(b1) << 8) | (uint32_t(b2) << 16);
                }
            }
        }
        return;
    }
    if (addr == 0xA080u) {
        osc2WaveSel_ = static_cast<uint8_t>(val & 0x3Fu);
        return;
    }
    if (addr >= 0xA800u && addr <= 0xABFFu) {
        userDeltaA800_[addr - 0xA800u] = val;
        return;
    }
    if (addr >= 0xB000u && addr <= 0xB3FFu) {
        userBaseB000_[addr - 0xB000u] = val;
        return;
    }
}

uint8_t K3Board::onReadPort(int port, uint8_t /*latch*/) noexcept {
    if (port == 1) {
        // P1.3 = Alpha Dial incremental edge toggle, P1.4 = Footswitch (high = idle).
        uint8_t pins = 0xFFu;
        if (!dialPinA_)
            pins &= static_cast<uint8_t>(~0x08u);
        return pins;
    }
    if (port == 3) {
        // P3.5 = Cartridge write-protect (0 = writable when cartridge present).
        uint8_t pins = 0xFFu;
        if (cartPresent_)
            pins &= static_cast<uint8_t>(~0x20u);
        return pins;
    }
    return 0xFFu;
}

void K3Board::onWritePort(int /*port*/, uint8_t /*latch*/) noexcept {}

void K3Board::sendMidiBytes(const uint8_t* bytes, size_t len) {
    if (!romLoaded_ || bytes == nullptr || len == 0u)
        return;
    for (size_t i = 0; i < len; ++i)
        cpu_.feedUartRx(bytes[i]);
}

void K3Board::sendMidiShort(uint8_t status, uint8_t data1, uint8_t data2) {
    if (!romLoaded_)
        return;
    const uint8_t hi = status & 0xF0u;
    if (hi == 0xB0u && data1 == 120u) {
        panic();
        return;
    }
    if (hi == 0xB0u && data1 == 123u) {
        // Send firmware CC 123 All Notes Off
        const uint8_t msg[3] = {status, 123u, 0u};
        sendMidiBytes(msg, 3u);
        return;
    }
    if (hi == 0xC0u || hi == 0xD0u) {
        const uint8_t msg[2] = {status, static_cast<uint8_t>(data1 & 0x7Fu)};
        sendMidiBytes(msg, 2u);
        return;
    }
    const uint8_t msg[3] = {status, static_cast<uint8_t>(data1 & 0x7Fu), static_cast<uint8_t>(data2 & 0x7Fu)};
    sendMidiBytes(msg, 3u);
}

void K3Board::panic() {
    if (romLoaded_) {
        const uint8_t ch = sram_[0x0000] & 0x0Fu;
        const uint8_t msg[6] = {
            static_cast<uint8_t>(0xB0u | ch), 64u, 0u,
            static_cast<uint8_t>(0xB0u | ch), 123u, 0u
        };
        sendMidiBytes(msg, 6u);
        // Drain CC 64=0 and CC 123=0 through the 8031 first so no key stays held, then zero
        // envelopes/DACs, run one full 3 ms scan to flush any in-flight register writeback, and re-zero.
        auto clearEnvelopeSram = [this]() noexcept {
            for (uint16_t a = 0x083Cu; a < 0x085Au; ++a)
                sram_[a] = 0u;
            for (int v = 0; v < kNumVoices; ++v) {
                sram_[0x0933u + static_cast<size_t>(v * 2)] = 0u;
                sram_[0x0934u + static_cast<size_t>(v * 2)] = 0u;
            }
        };
        int ran = 0;
        while (cpu_.rxFifoCount() > 0 && ran < 40000)
            ran += cpu_.runCycles(2000);
        cpu_.runCycles(5000);
        clearEnvelopeSram();
        cpu_.runCycles(4000);
        clearEnvelopeSram();
    }
    for (auto& va : voices_) {
        va.vcf.reset();
        va.smoothVca = 0.0;
    }
    busHpf_.reset();
    dcBlocker_.reset();
    bbdChorus_.clearAudioState();
    voiceLevels_.fill(0.0f);
}

void K3Board::applyPatchImmediate(const K3Patch& patch, int slotIndex0to49) {
    const RawTone raw = packTone(patch);
    const int slot = (slotIndex0to49 >= 0 && slotIndex0to49 < kTonesPerBank)
        ? slotIndex0to49
        : std::clamp<int>(currentFirmwareToneNumber() - 1, 0, kTonesPerBank - 1);

    // Write directly into internal SRAM slot (0x80F0 + slot*35) and send Program Change so 6P-16 runs
    // its full L18AF unpack + CV recalc cleanly without interrupting held voices unless patch switched.
    std::memcpy(sram_.data() + 0x00F0u + static_cast<size_t>(slot) * kRawToneSize, raw.data(), kRawToneSize);
    if (romLoaded_) {
        const uint8_t ch = sram_[0x0000] & 0x0Fu;
        const uint8_t pcMsg[2] = {static_cast<uint8_t>(0xC0u | ch), static_cast<uint8_t>(slot)};
        sendMidiBytes(pcMsg, 2u);
    }
    dirtyParamMask_ = 0ULL;
    dirtyPortaSwitch_ = false;
    dirtyMonoSwitch_ = false;
}

void K3Board::queueHostParamChange(int k3ParamNum, int value) noexcept {
    if (k3ParamNum == 101) {
        pendingPortaOn_ = (value != 0);
        dirtyPortaSwitch_ = true;
        return;
    }
    if (k3ParamNum == 102) {
        pendingMonoOn_ = (value != 0);
        dirtyMonoSwitch_ = true;
        return;
    }
    if (k3ParamNum >= 1 && k3ParamNum <= 39 && k3ParamNum != 16 && k3ParamNum != 22) {
        pendingParamValues_[static_cast<size_t>(k3ParamNum)] = static_cast<int16_t>(value);
        dirtyParamMask_ |= (1ULL << static_cast<uint32_t>(k3ParamNum));
    }
}

void K3Board::drainCoalescedParamQueue() noexcept {
    if (!romLoaded_ || cpu_.rxFifoCount() > 0)
        return;

    const uint8_t ch = sram_[0x0000] & 0x0Fu;
    if (dirtyPortaSwitch_) {
        dirtyPortaSwitch_ = false;
        const uint8_t cc[3] = {static_cast<uint8_t>(0xB0u | ch), 65u, static_cast<uint8_t>(pendingPortaOn_ ? 127u : 0u)};
        sendMidiBytes(cc, 3u);
        return;
    }
    if (dirtyMonoSwitch_) {
        dirtyMonoSwitch_ = false;
        // Toggle Solo/Poly bit in 0x8907.7 + 8031 IRAM bit 01BH (byte 0x23 bit 3) matching L16CD.
        const bool curMono = (sram_[0x0907] & 0x80u) != 0u;
        if (curMono != pendingMonoOn_) {
            // Pulse front-panel switch 3 (Solo/Poly)
            switchMatrix_[0] |= (1u << 3);
        }
        return;
    }
    if (dirtyParamMask_ == 0ULL)
        return;

    for (int p = 1; p <= 39; ++p) {
        const uint64_t bit = (1ULL << static_cast<uint32_t>(p));
        if ((dirtyParamMask_ & bit) == 0ULL)
            continue;
        dirtyParamMask_ &= ~bit;
        const uint8_t enc = encodeNativeParamSysExByte(p, pendingParamValues_[static_cast<size_t>(p)]);
        const auto syx = buildParamChangeSysex(p, enc, ch);
        sendMidiBytes(syx.data(), syx.size());
        return;
    }
}

void K3Board::setAdditiveHarmonics(const AdditiveHarmonics& harmonics, bool rebuildRamImmediate) {
    const RawStoredWave packed = packStoredAdditiveWave(harmonics);
    std::memcpy(sram_.data() + 0x0070u, packed.data(), packed.size());
    // Also populate unpacked 128-harmonic edit buffer at 0x8970..0x8A6F
    for (size_t i = 0; i < kNumAdditiveHarmonics; ++i) {
        const uint8_t lv = std::min<uint8_t>(harmonics[i], 31u);
        sram_[0x0970u + i * 2u] = (lv > 0u) ? static_cast<uint8_t>(i + 1u) : 0u;
        sram_[0x0970u + i * 2u + 1u] = lv;
    }
    if (rebuildRamImmediate) {
        buildDyadicUserWaveRam(harmonics, userBaseB000_, userDeltaA800_);
    }
}

void K3Board::seedInternalBank(const std::array<RawTone, kTonesPerBank>& tones,
                               const AdditiveHarmonics* optionalWave,
                               int activeSlot0to49) {
    for (int i = 0; i < kTonesPerBank; ++i) {
        RawTone clean = tones[static_cast<size_t>(i)];
        clean[34] = computeToneChecksum(clean);
        std::memcpy(sram_.data() + 0x00F0u + static_cast<size_t>(i) * kRawToneSize,
                    clean.data(), kRawToneSize);
    }
    if (optionalWave != nullptr)
        setAdditiveHarmonics(*optionalWave, true);

    const int slot = std::clamp(activeSlot0to49, 0, kTonesPerBank - 1);
    if (romLoaded_) {
        const uint8_t ch = sram_[0x0000] & 0x0Fu;
        const uint8_t pcMsg[2] = {static_cast<uint8_t>(0xC0u | ch), static_cast<uint8_t>(slot)};
        sendMidiBytes(pcMsg, 2u);
        cpu_.runCycles(25000);
    }
}

void K3Board::loadCartridgeBank(const std::array<RawTone, kTonesPerBank>& tones,
                                const AdditiveHarmonics* optionalWave) {
    cartRam_.fill(0u);
    cartRam_[0x0000] = 0xA8u; // Cartridge presence signature verified at L311B
    cartRam_[0x0001] = 0x01u;
    for (int i = 0; i < kTonesPerBank; ++i) {
        RawTone clean = tones[static_cast<size_t>(i)];
        clean[34] = computeToneChecksum(clean);
        std::memcpy(cartRam_.data() + 0x00F0u + static_cast<size_t>(i) * kRawToneSize,
                    clean.data(), kRawToneSize);
    }
    if (optionalWave != nullptr) {
        const RawStoredWave packed = packStoredAdditiveWave(*optionalWave);
        std::memcpy(cartRam_.data() + 0x0070u, packed.data(), packed.size());
    }
    cartPresent_ = true;
}

void K3Board::setPanelSwitch(uint8_t switchCode0to63, bool pressed) noexcept {
    if (switchCode0to63 >= 64u)
        return;
    const size_t row = switchCode0to63 >> 3;
    const uint8_t mask = static_cast<uint8_t>(1u << (switchCode0to63 & 7u));
    if (pressed) switchMatrix_[row] |= mask;
    else switchMatrix_[row] &= static_cast<uint8_t>(~mask);
}

void K3Board::stepAlphaDial(int deltaSteps) noexcept {
    // Note: in L2698..L2761, P1.3 transitions step tones sequentially while INC/DEC (61/60) steps values.
    // For parameter value editing via the UI Alpha Dial, we pulse INC/DEC or coalesced param steps cleanly.
    dialPendingHalfSteps_ = std::clamp(dialPendingHalfSteps_ + std::abs(deltaSteps), 0, 64);
    (void)deltaSteps;
}

uint16_t K3Board::readDac12(int ch) const noexcept {
    // Verified from L1000..L13C0: sram[0x8923 + 2*ch] = even (low4 in upper nibble), sram[0x8924 + 2*ch] = odd (upper8).
    const size_t base = 0x0923u + static_cast<size_t>(ch * 2);
    const uint8_t even = sram_[base];
    const uint8_t odd  = sram_[base + 1u];
    return static_cast<uint16_t>((uint16_t(odd) << 4) | (uint16_t(even) >> 4));
}

uint32_t K3Board::nextNoiseSample() noexcept {
    noiseRng_ ^= noiseRng_ << 13;
    noiseRng_ ^= noiseRng_ >> 17;
    noiseRng_ ^= noiseRng_ << 5;
    return noiseRng_;
}

void K3Board::renderAudio(float* outL, float* outR, int numSamples) {
    if (outL == nullptr || numSamples <= 0)
        return;
    if (outR == nullptr)
        outR = outL;

    if (!romLoaded_) {
        std::fill(outL, outL + numSamples, 0.0f);
        std::fill(outR, outR + numSamples, 0.0f);
        return;
    }

    for (int i = 0; i < numSamples; ++i) {
        drainCoalescedParamQueue();

        cycleAccum_ += cyclesPerSample_;
        const int cyc = static_cast<int>(cycleAccum_);
        if (cyc > 0) {
            const int ran = cpu_.runCycles(cyc);
            cycleAccum_ -= double(ran);

            // Release any auto-pulsed Solo/Poly switch after scan interval (~12 ms)
            if ((switchMatrix_[0] & (1u << 3)) != 0u && (cpu_.totalCycles() & 0x3FFFu) < uint64_t(ran)) {
                const bool curMono = (sram_[0x0907] & 0x80u) != 0u;
                if (curMono == pendingMonoOn_)
                    switchMatrix_[0] &= static_cast<uint8_t>(~(1u << 3));
            }
            if (dialPendingHalfSteps_ > 0) {
                dialHoldCycles_ += ran;
                if (dialHoldCycles_ >= 4000) {
                    dialHoldCycles_ = 0;
                    dialPinA_ = !dialPinA_;
                    --dialPendingHalfSteps_;
                }
            }
        }

        // Read global 12-bit S&H CVs from 8031 DAC shadow table (0x8923..0x8950):
        // ch 16 (0x8943) = VCF Reso, ch 17 (0x8945) = HPF, ch 18 (0x8947) = Master VCA,
        // ch 19 (0x8949) = Osc Balance, ch 20 (0x894B) = Noise VCA, ch 22 (0x894F) = Master Unmute.
        const bool unmuted = (sram_[0x094Fu] != 0u) || (sram_[0x0950u] != 0u);
        const double targetReso01  = std::clamp(double(readDac12(16)) * (1.0 / 4092.0), 0.0, 1.0);
        const double targetHpf01   = std::clamp(double(readDac12(17)) * (1.0 / 4092.0), 0.0, 1.0);
        const double targetMstVca  = std::clamp(double(readDac12(18)) * (1.0 / 1905.0), 0.0, 1.8);
        const double targetOsc2Mix = std::clamp(double(readDac12(19)) * (1.0 / 3840.0), 0.0, 1.0);
        const double targetNoise   = std::clamp(double(readDac12(20)) * (1.0 / 4095.0), 0.0, 1.0);

        smoothResoK_     += (targetReso01 * 4.32 - smoothResoK_) * cvSmoothAlpha_;
        const double hpfTargetHz = (targetHpf01 <= 0.002) ? 5.0 : (14.0 * std::exp2(targetHpf01 * 6.75));
        smoothHpfHz_     += (hpfTargetHz - smoothHpfHz_) * cvSmoothAlpha_;
        smoothMasterVca_ += ((unmuted ? targetMstVca : 0.0) - smoothMasterVca_) * cvSmoothAlpha_;
        smoothOsc2Mix_   += (targetOsc2Mix - smoothOsc2Mix_) * cvSmoothAlpha_;
        smoothNoiseGain_ += (targetNoise - smoothNoiseGain_) * cvSmoothAlpha_;

        const double osc1Gain = 1.0 - smoothOsc2Mix_;
        const double osc2Gain = smoothOsc2Mix_;
        const double whiteNoise = (double(int32_t(nextNoiseSample())) * (1.0 / 2147483648.0)) * 0.55;

        double voiceSum = 0.0;
        for (int v = 0; v < kNumVoices; ++v) {
            auto& va = voices_[static_cast<size_t>(v)];
            const uint16_t rawCutInv = readDac12(v);         // ch 0..5: inverted SSM2044 Pin 13 CV
            const uint16_t rawVca12  = readDac12(8 + v);     // ch 8..13: per-voice VCA CV

            const double linCut12 = double(4095u - std::min<uint16_t>(4095u, rawCutInv));
            // Verified 360..380 DAC LSBs/octave from L2433 Key->VCF=15 calibration.
            const double targetCutHz = std::clamp(18.0 * std::exp2(linCut12 * (1.0 / 372.0)) * va.cutoffTrim,
                                                  18.0, 20500.0);
            const double targetVoiceVca = double(rawVca12) * (1.0 / 4095.0);

            va.smoothCutoffHz += (targetCutHz - va.smoothCutoffHz) * cvSmoothAlpha_;
            va.smoothVca      += (targetVoiceVca - va.smoothVca) * cvSmoothAlpha_;

            voiceLevels_[static_cast<size_t>(v)] = static_cast<float>(va.smoothVca);

            if (va.smoothVca < 1e-5 && rawVca12 == 0u) {
                va.vcf.decayIdle();
                continue;
            }

            const uint32_t inc1 = static_cast<uint32_t>(
                std::llround(double(osc1Inc24_[static_cast<size_t>(v)]) * masterTuneRatio_ * va.pitchTrim));
            const uint32_t inc2 = static_cast<uint32_t>(
                std::llround(double(osc2Inc24_[static_cast<size_t>(v)]) * masterTuneRatio_ * va.pitchTrim));

            const double s1 = va.osc1.stepHostSample(inc1, osc1WaveSel_, sampleRate_, authenticDac_,
                                                     rom_, userBaseB000_, userDeltaA800_);
            const double s2 = va.osc2.stepHostSample(inc2, osc2WaveSel_, sampleRate_, authenticDac_,
                                                     rom_, userBaseB000_, userDeltaA800_);

            const double mixIn = (s1 * osc1Gain + s2 * osc2Gain + whiteNoise * smoothNoiseGain_) * 0.85;
            const double vcfOut = va.vcf.process(mixIn, va.smoothCutoffHz, smoothResoK_);
            voiceSum += vcfOut * va.smoothVca;
        }

        // Global 1-pole OTA Low-Cut HPF + ROHM BA6110 Master Bus VCA + DC blocker
        const double hpfOut = busHpf_.process(voiceSum * 0.36, smoothHpfHz_, sampleRate_);
        const double vcaOut = dcBlocker_.processFixed(Ba6110Ota::processVca(hpfOut, smoothMasterVca_ * 1.35));

        // 7-Mode MN3009 Stereo BBD Chorus driven directly by 8031 Timer 0 ISR CVs (0x892F, 0x8931, 0x894E)
        const bool chorusOn  = (sram_[0x092Fu] == 0u);
        const bool chorus7   = (sram_[0x0931u] != 0u);
        const double modCv01 = double(sram_[0x094Eu]) * (1.0 / 255.0);

        double chL = 0.0, chR = 0.0;
        bbdChorus_.processHardwareCv(vcaOut, chorusOn, chorus7, modCv01, chL, chR);
        outL[i] = static_cast<float>(chL);
        outR[i] = static_cast<float>(chR);
    }
}

size_t K3Board::popMidiTx(uint8_t* dst, size_t maxLen) noexcept {
    size_t count = 0u;
    while (count < maxLen && txTail_ != txHead_) {
        if (dst != nullptr)
            dst[count] = txRing_[txTail_];
        txTail_ = (txTail_ + 1u) & (txRing_.size() - 1u);
        ++count;
    }
    return count;
}

K3Patch K3Board::readEditBufferPatch(const char* optionalName) const noexcept {
    RawTone raw{};
    std::memcpy(raw.data(), sram_.data() + 0x0900u, kRawToneSize);
    raw[34] = computeToneChecksum(raw);
    return unpackTone(raw, optionalName);
}

RawTone K3Board::readInternalTone(int slot0to49) const noexcept {
    const int s = std::clamp(slot0to49, 0, kTonesPerBank - 1);
    RawTone raw{};
    std::memcpy(raw.data(), sram_.data() + 0x00F0u + static_cast<size_t>(s) * kRawToneSize, kRawToneSize);
    return raw;
}

AdditiveHarmonics K3Board::readInternalAdditiveHarmonics() const noexcept {
    RawStoredWave w{};
    std::memcpy(w.data(), sram_.data() + 0x0070u, kRawStoredWaveSize);
    return unpackStoredAdditiveWave(w);
}

int K3Board::currentFirmwareToneNumber() const noexcept {
    const uint8_t t = sram_[0x0C37u];
    return (t >= 1u && t <= 50u) ? int(t) : 1;
}

int K3Board::currentFirmwareParamNumber() const noexcept {
    const uint8_t p = sram_[0x0C32u];
    return (p >= 1u && p <= 51u) ? int(p) : 10;
}

bool K3Board::isCartridgeSelected() const noexcept {
    return (cpu_.iram(0x23u) & 0x80u) != 0u;
}

std::array<uint8_t, 8> K3Board::ledShadowBytes() const noexcept {
    std::array<uint8_t, 8> out{};
    std::memcpy(out.data(), sram_.data() + 0x0951u, 8u);
    return out;
}

int K3Board::activeVoiceCount() const noexcept {
    int n = 0;
    for (float lv : voiceLevels_) {
        if (lv > 0.002f)
            ++n;
    }
    return n;
}

bool K3Board::restoreSram(const uint8_t* data, size_t len) {
    if (data == nullptr || len != kNvramBackupSize)
        return false;
    std::memcpy(sram_.data(), data, kNvramBackupSize);
    AdditiveHarmonics h = readInternalAdditiveHarmonics();
    buildDyadicUserWaveRam(h, userBaseB000_, userDeltaA800_);
    return true;
}

} // namespace k3
