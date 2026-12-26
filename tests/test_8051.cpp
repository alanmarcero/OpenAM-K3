// SPDX-License-Identifier: MPL-2.0
#include "hw/Cpu8051.h"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <vector>

#define K3_CHECK(cond) do { if (!(cond)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); std::abort(); } } while (0)

namespace {

void testArithmeticAndBcd() {
    k3::Cpu8051 cpu;
    // MOV A,#29h ; ADD A,#38h ; DA A ; MOV B,#07h ; MUL AB ; MOV B,#05h ; DIV AB ; SJMP $
    const uint8_t prog[] = {
        0x74, 0x29,       // MOV A,#29h
        0x24, 0x38,       // ADD A,#38h -> 0x61, AC=1
        0xD4,             // DA A -> BCD 0x67
        0xF5, 0x30,       // MOV 30h,A
        0x75, 0xF0, 0x07, // MOV B,#07h
        0xA4,             // MUL AB -> 0x67 * 7 = 103 * 7 = 721 = 0x02D1 (A=0xD1, B=0x02)
        0xF5, 0x31,       // MOV 31h,A
        0x85, 0xF0, 0x32, // MOV 32h,B
        0x74, 0x2F,       // MOV A,#47
        0x75, 0xF0, 0x05, // MOV B,#5
        0x84,             // DIV AB -> A=9, B=2
        0x80, 0xFE        // SJMP $
    };
    cpu.loadRom(prog, sizeof(prog));
    cpu.reset();
    cpu.runCycles(40);

    K3_CHECK(cpu.iram(0x30) == 0x67u);
    K3_CHECK(cpu.iram(0x31) == 0xD1u);
    K3_CHECK(cpu.iram(0x32) == 0x02u);
    K3_CHECK(cpu.acc() == 9u);
    K3_CHECK(cpu.bReg() == 2u);
}

void testXramAndTimer0Interrupt() {
    k3::Cpu8051 cpu;
    std::array<uint8_t, 256> xram{};
    cpu.setBus({
        [&](uint16_t addr) { return xram[addr & 0xFFu]; },
        [&](uint16_t addr, uint8_t val) { xram[addr & 0xFFu] = val; },
        nullptr,
        nullptr,
        nullptr
    });

    std::vector<uint8_t> rom(256, 0x00);
    // Reset vector -> LJMP 0x0030
    rom[0x00] = 0x02; rom[0x01] = 0x00; rom[0x02] = 0x30;
    // Timer 0 vector 0x000B: INC 40h ; RETI
    rom[0x0B] = 0x05; rom[0x0C] = 0x40; rom[0x0D] = 0x32;

    // 0x0030: Configure Timer 0 Mode 1 near overflow (0xFFF0), enable ET0+EA, write XRAM[0x42]=0xA5
    const uint8_t mainCode[] = {
        0x90, 0x00, 0x42, // MOV DPTR,#0042h
        0x74, 0xA5,       // MOV A,#A5h
        0xF0,             // MOVX @DPTR,A
        0x75, 0x89, 0x01, // MOV TMOD,#01h (T0 mode 1 16-bit)
        0x75, 0x8C, 0xFF, // MOV TH0,#FFh
        0x75, 0x8A, 0xF0, // MOV TL0,#F0h
        0x75, 0xA8, 0x82, // MOV IE,#82h (EA + ET0)
        0xD2, 0x8C,       // SETB TR0
        0x80, 0xFE        // SJMP $
    };
    for (size_t i = 0; i < sizeof(mainCode); ++i)
        rom[0x30 + i] = mainCode[i];

    cpu.loadRom(rom.data(), rom.size());
    cpu.reset();
    cpu.runCycles(80);

    K3_CHECK(xram[0x42] == 0xA5u);
    K3_CHECK(cpu.iram(0x40) == 1u);
}

void testUart31250BaudLoop() {
    k3::Cpu8051 cpu;
    std::vector<uint8_t> txOut;
    cpu.setBus({
        nullptr,
        nullptr,
        nullptr,
        nullptr,
        [&](uint8_t b) { txOut.push_back(b); }
    });

    std::vector<uint8_t> rom(256, 0x00);
    rom[0x00] = 0x02; rom[0x01] = 0x00; rom[0x02] = 0x30;
    // Serial ISR 0x0023: JNB RI,chkTi ; CLR RI ; MOV A,SBUF ; INC A ; MOV SBUF,A ; RETI ; chkTi: CLR TI ; RETI
    const uint8_t isr[] = {
        0x30, 0x98, 0x08, // JNB SCON.0 (RI), +8
        0xC2, 0x98,       // CLR RI
        0xE5, 0x99,       // MOV A,SBUF
        0x04,             // INC A
        0xF5, 0x99,       // MOV SBUF,A
        0x32,             // RETI
        0xC2, 0x99,       // CLR TI
        0x32              // RETI
    };
    for (size_t i = 0; i < sizeof(isr); ++i)
        rom[0x23 + i] = isr[i];

    // Setup 31,250 baud (PCON=0x80 SMOD=1, TMOD=0x20 T1 Mode 2, TH1=TL1=0xFE, SCON=0x50, IE=0x90)
    const uint8_t init[] = {
        0x75, 0x87, 0x80, // MOV PCON,#80h
        0x75, 0x89, 0x20, // MOV TMOD,#20h
        0x75, 0x8D, 0xFE, // MOV TH1,#FEh
        0x75, 0x8B, 0xFE, // MOV TL1,#FEh
        0x75, 0x98, 0x50, // MOV SCON,#50h
        0x75, 0xA8, 0x90, // MOV IE,#90h (EA + ES)
        0xD2, 0x8E,       // SETB TR1
        0x80, 0xFE        // SJMP $
    };
    for (size_t i = 0; i < sizeof(init); ++i)
        rom[0x30 + i] = init[i];

    cpu.loadRom(rom.data(), rom.size());
    cpu.reset();
    cpu.runCycles(50);

    cpu.feedUartRx(0x90u);
    cpu.feedUartRx(0x3Cu);
    cpu.runCycles(4000); // > 2 RX + 2 TX bytes @ 320 Mcycles/byte

    K3_CHECK(txOut.size() == 2u);
    K3_CHECK(txOut[0] == 0x91u);
    K3_CHECK(txOut[1] == 0x3Du);
}

} // namespace

int main() {
    testArithmeticAndBcd();
    testXramAndTimer0Interrupt();
    testUart31250BaudLoop();
    std::printf("[PASS] test_8051\n");
    return 0;
}
