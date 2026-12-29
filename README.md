# OpenAM-K3

**OpenAM-K3** is a hardware-level and zero-ROM-fallback virtual instrument (VST3, AU, CLAP, LV2, and Standalone) modeling the 1986 **K3 / K3m** Hybrid Digital Wave Memory, 128-Harmonic User Additive, **SSM2044** 4-Pole Analog VCF, and **MN3009** Stereo BBD Chorus Synthesizer with 24-voice polyphony in both Hardware ROM and Standalone DSP modes.

![OpenAM-K3 Hardware & Studio Interface](docs/screenshots/preview.png)

![OpenAM-K3 128-Harmonic Additive Drawbar Deck](docs/screenshots/additive_deck.png)

## Architecture

OpenAM-K3 features a dual-engine hybrid architecture that works immediately out of the box with zero external files and upgrades seamlessly to cycle-accurate firmware execution the moment a user supplies a K3 / K3m ROM set:

1. **Cycle-Accurate 8031 Hardware ROM Engine (`HW 8031 5-ROM`)**
   - Executes the unmodified 32 KB `6P-16` 8031 OS firmware at **12.000 MHz** (`1.0 MHz` machine-cycle clock, Timer 0 `333.33 Hz` control/EG/LED interrupt, Timer 1 `31,250`-baud hardware UART MIDI).
   - Stacks 4 synchronized 6-voice **41.667 kHz** (`12 MHz / 288`) K3 boards for **24-voice polyphony** (with idle secondary boards sleeping at minimal CPU), decoding the Digital Wave ASIC directly through the `6P-12` dyadic 6-octave bandlimit mipmap decoder PROM, `6P-09` & `6P-10` 32-wavetable base/delta Wave ROMs, `6P-11` 3-bit hardware linear interpolator PROM, and dual 1 KB User Additive Wave RAM (`0xA800` / `0xB000`).
   - Demultiplexes all 23 channels of the 12-bit DAC sample-and-hold bus (`0x9800..0x985C`) per board into 24 per-voice **SSM2044** 4-pole active-capacitor analog low-pass filters, 1-pole OTA Low-Cut HPF, **BA6110** VCA, and 7-mode **MN3009** Stereo BBD Chorus / Ensemble.

2. **Zero-ROM Clean-Room Standalone Engine (`STANDALONE DSP`)**
   - Synthesizes clean-room mathematical harmonic equivalents of all 31 cyclic digital waveforms across 6 octave-bandlimited mipmaps (zero copyrighted ROM bytes embedded), paired with the full **128-Harmonic DFT User Additive Wave (#32)** and **Analog White Noise (#33)**.
   - Feeds the identical Newton-Raphson **SSM2044** 4-pole analog VCF, 1-pole Low-Cut HPF, **BA6110** VCA, and 7-mode **MN3009** Stereo BBD Chorus with 24-voice polyphony.

3. **Studio & Performance Features**
   - **Bundled 100-Tone Curated Library**: Ships with **Alan M Bank A** (50 patches + User Wave) and **Alan M Bank B** (50 patches + User Wave), plus automatic extraction of the 50 internal factory tones when hardware ROMs are loaded.
   - **Knob-Per-Function Studio Deck**: Direct rotary control over all 39 K3 synthesis parameters alongside the authentic 1986 Twin 7-Segment LED bezel, 5x10 Bank/Tone tactile membrane matrix, parameter quick-jump tiles, and machined Alpha Dial.
   - **Interactive 128-Harmonic User Additive Wave (#32) Drawbar Deck**: Mouse-draggable H1..H64 and H65..H128 harmonic bars (`0..31`), spectral shape generators (`Saw, Square, Bell, Vocal, Organ, Metal, Clear`), one-click oscillator assignment, and live single-cycle DFT waveform preview.
   - **Analog Unison Ensemble**: Front-panel 2..12 voice stereo unison with ZDF center low-end body anchor and per-card vintage drift.
   - **Full K3 / K3m `.syx` SysEx Compatibility**: Import and export Single Tone (`78` B), User Additive Wave (`138` B / `522` B), and 50-Tone Bulk Bank (`3,508` B / `3,646` B) SysEx files, plus 4 KB NVRAM backup and restore.

## Optional Hardware ROM Setup

OpenAM-K3 does **not** bundle any copyrighted hardware ROM binaries. To enable cycle-accurate 8031 Hardware ROM mode, click **LOAD ROM...** in the utility bar (or drop a `.zip` / folder onto the plugin window) containing:

- `6P-16` (`32,768` bytes — 8031 Main OS Program ROM)
- `6P-09` & `6P-10` (`32,768` bytes each — Digital Wave Base & Signed-Delta ROMs)
- `6P-11` & `6P-12` (`8,192` bytes each — Hardware Interpolator & Dyadic Mipmap PROMs; automatically synthesized from exact combinational equations if loading a 3-ROM socketed dump)

Auto-discovery also scans `~/Documents/Alan Marcero/OpenAM-K3/ROMs` and `~/Documents/OpenAM-K3/ROMs`.

## Building from Source

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release -j 8
ctest --test-dir build --output-on-failure
```

## License

Distributed under the **GNU Affero General Public License v3.0 (AGPL-3.0)** — see [LICENSE](LICENSE) and [THIRD_PARTY.md](THIRD_PARTY.md). Bundled UI fonts under `fonts/` are licensed under the SIL Open Font License 1.1 (`fonts/OFL-*.txt`).
