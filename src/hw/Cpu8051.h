// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>

namespace k3 {

// Cycle-accurate Intel 8031 (MCS-51) microcontroller emulator.
// Clocked in machine cycles (1 Mcycle = 12 oscillator clocks = 1.0 us @ 12 MHz).
class Cpu8051 {
public:
    static constexpr int kRxFifoSize = 16384;
    static constexpr int kRxFifoMask = kRxFifoSize - 1;

    struct Bus {
        std::function<uint8_t(uint16_t addr)> readXram;
        std::function<void(uint16_t addr, uint8_t val)> writeXram;
        std::function<uint8_t(int port, uint8_t latch)> readPortPin;
        std::function<void(int port, uint8_t latch)> writePortLatch;
        std::function<void(uint8_t byte)> onUartTx;
    };

    Cpu8051();

    void setBus(Bus bus) { bus_ = std::move(bus); }
    void setFastXram(uint8_t* ptr, uint16_t base, uint16_t size) noexcept {
        fastXram_ = ptr;
        fastXramBase_ = base;
        fastXramSize_ = size;
    }
    void loadRom(const uint8_t* data, size_t size);
    void reset();

    int step();
    int runCycles(int cycles);

    void pulseInt0FallingEdge();
    void setInt0Pin(bool high);
    void setInt1Pin(bool high);

    // Enqueue a byte arriving on RXD (shifted in at authentic 31,250-baud Timer 1 rate).
    void feedUartRx(uint8_t byte);
    void deliverUartRxTimed(uint8_t byte);
    int rxFifoCount() const noexcept { return (rxHead_ - rxTail_) & kRxFifoMask; }

    uint16_t pc() const noexcept { return pc_; }
    uint8_t acc() const noexcept { return acc_; }
    uint8_t bReg() const noexcept { return b_; }
    uint8_t psw() const noexcept { return getPsw(); }
    uint8_t sp() const noexcept { return sp_; }
    uint16_t dptr() const noexcept { return static_cast<uint16_t>((uint16_t(dph_) << 8) | dpl_); }
    uint8_t portLatch(int p) const noexcept { return portLatch_[p & 3]; }
    uint8_t iram(uint8_t addr) const noexcept { return iram_[addr & 0x7F]; }
    uint64_t totalCycles() const noexcept { return totalCycles_; }
    bool hasRom() const noexcept { return romSize_ > 0; }
    size_t romSize() const noexcept { return romSize_; }
    void setPcForTest(uint16_t pc) noexcept { pc_ = pc; }

private:
    std::array<uint8_t, 65536> rom_{};
    size_t romSize_ = 0;
    std::array<uint8_t, 128> iram_{};

    uint16_t pc_ = 0;
    uint8_t sp_ = 0x07;
    uint8_t dpl_ = 0;
    uint8_t dph_ = 0;
    uint8_t pcon_ = 0;
    uint8_t tcon_ = 0;
    uint8_t tmod_ = 0;
    uint8_t tl0_ = 0, th0_ = 0;
    uint8_t tl1_ = 0, th1_ = 0;
    uint8_t scon_ = 0;
    uint8_t sbufRx_ = 0;
    uint8_t sbufTx_ = 0;
    uint8_t ie_ = 0;
    uint8_t ip_ = 0;
    uint8_t psw_ = 0;
    uint8_t acc_ = 0;
    uint8_t b_ = 0;
    std::array<uint8_t, 4> portLatch_{0xFF, 0xFF, 0xFF, 0xFF};

    uint8_t irqInService_ = 0;
    bool blockIrqOneInst_ = false;
    bool int0Pin_ = true;
    bool int1Pin_ = true;

    bool txActive_ = false;
    int txDivCounter_ = 0;
    int txBitsLeft_ = 0;
    uint8_t txShiftByte_ = 0;

    std::array<uint8_t, kRxFifoSize> rxFifo_{};
    int rxHead_ = 0, rxTail_ = 0;
    bool rxImmediateMode_ = false;
    bool rxActive_ = false;
    int rxDivCounter_ = 0;
    int rxBitsLeft_ = 0;
    uint8_t rxShiftByte_ = 0;

    uint64_t totalCycles_ = 0;
    uint16_t romMask_ = 0;
    bool romPow2_ = false;
    uint8_t* fastXram_ = nullptr;
    uint16_t fastXramBase_ = 0;
    uint32_t fastXramSize_ = 0;
    Bus bus_{};

    uint8_t fetchCode(uint16_t addr) const noexcept;
    uint8_t fetch8() noexcept;
    uint16_t fetch16() noexcept;

    uint8_t getPsw() const noexcept;
    uint8_t& regRef(int r) noexcept;

    uint8_t readDirect(uint8_t addr, bool rmw = false);
    void writeDirect(uint8_t addr, uint8_t val);

    uint8_t readIndirect(uint8_t addr) const noexcept;
    void writeIndirect(uint8_t addr, uint8_t val) noexcept;

    bool readBit(uint8_t bitAddr, bool rmw = false);
    void writeBit(uint8_t bitAddr, bool val);

    uint8_t readXram(uint16_t addr);
    void writeXram(uint16_t addr, uint8_t val);

    void push8(uint8_t val) noexcept;
    uint8_t pop8() noexcept;

    void doAdd(uint8_t val, bool withCarry) noexcept;
    void doSubb(uint8_t val) noexcept;
    void doDa() noexcept;

    void tickPeripherals(int cycles);
    void tickTimer0();
    void tickTimer1();
    void onTimer1Overflow();
    bool checkInterrupts();
};

} // namespace k3
