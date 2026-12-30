# Changelog

## 1.0.4

- **Interactive MIDI Learn**:
  - Added top-level MIDI Learn and MIDI Unlearn items to every parameter right-click menu (including Analog Unison group menus), an in-editor MIDI Learn banner (Esc or click to cancel), and active MIDI Learn status in the utility bar readout.
  - Routed CC 0, CC 32, and CC 64 through MIDI Learn and CC mapping before Bank Select and Sustain while ignoring MIDI Channel Mode Messages (CC 120-127) during MIDI Learn, and synced learned CCs live to the Authentic 8-Bit DAC toggle and Analog Unison strip.

## v1.0.3

- **Real-Time DAW Performance**:
  - Switched Windows builds to `ClangCL` (`/O2 /clang:-O3`), added `8051` direct XRAM fast-memory pointers across all 4 stacked hardware boards, and added bounded audio-thread spin-retry without falling back to the standalone engine on brief lock contention.

## v1.0.2

- **Bottom Version Footer Bar**:
  - Added a 20 px bottom footer bar across all editor views (standard `1180 x 780`, additive deck expanded `1180 x 960`, and keybed-hidden layouts) showing the plugin version right-aligned clear of the bottom-right resize grip with zero overlap against the keybed, drawbars, or overlays.

## v1.0.1

- **24-Voice Polyphony in Both Standalone DSP and Hardware ROM Modes**:
  - Raised `K3StandaloneEngine` maximum and default polyphony from 12/6 voices to 24 voices, with full 24-voice stereo spread, SSM2044 filtering, and folded 6-LED voice telemetry.
  - Stacked 4 synchronized 6-voice `K3Board` instances (`4 x 6 = 24` voices) in Hardware ROM mode with per-note board ownership, Solo/Mono routing to primary Board 0, full patch/controller/SysEx mirroring, and automatic idle sleep on secondary boards to keep low-polyphony CPU minimal while preserving full release tails and identical single-voice loudness.
  - Updated Extended Settings polyphony limit max/default to 24 voices.
- **Windows Release Packaging Fix**:
  - Explicitly targeted `Release` VST3, Standalone, and CLAP outputs in Windows CI, verified non-empty `Contents/x86_64-win/*.vst3` binary before validation and zipping, and enforced `pluginval` exit-code checking.

## v1.0.0 - Initial Release

- **Cycle-Accurate 1986 K3 / K3m Hardware Motherboard Emulation (`src/hw/`)**:
  - 12.000 MHz 8031 (`Cpu8051`) executing `6P-16` firmware with Timer 0 `333.33 Hz` control/LED ISR and `31,250`-baud Timer 1 UART MIDI.
  - 6-voice `41.667 kHz` Digital Wave ASIC decoding `6P-12` dyadic 6-mipmap octave tables, `6P-09` / `6P-10` Wave ROMs, `6P-11` 3-bit linear interpolator PROM, and live 1 KB User Additive Wave RAM (`0xA800` / `0xB000`).
  - 23-channel 12-bit DAC S&H demux feeding 6 per-voice Newton-Raphson **SSM2044** 4-pole analog low-pass filters, 1-pole OTA Low-Cut HPF, **BA6110** VCA, and 7-mode **MN3009** Stereo BBD Chorus / Ensemble.
- **Zero-ROM Clean-Room Standalone Synthesis Engine (`src/dsp/`)**:
  - Mathematical 6-mipmap harmonic synthesis of all 31 cyclic digital waves, full 128-harmonic DFT User Additive Wave (#32), and Analog White Noise (#33) with up to 12-voice polyphony.
- **SysEx & 100-Patch Bundled Library (`src/sysex/`, `presets/`)**:
  - Authentic sign-magnitude & high-nibble-first K3 Single Tone, Additive Wave, and 50-Tone Bulk Bank `.syx` import/export.
  - Bundled **Alan M Bank A** (50 patches + User Wave) and **Alan M Bank B** (50 patches + User Wave).
- **Hybrid 1986 Hardware + Studio Programmer + Additive Drawbar UI (`src/ui/`, `src/plugin/`)**:
  - `1180 x 760` Hardware + 39-knob Studio Programmer + Live Phosphor Oscilloscope + 61-key Velocity/Aftertouch Keyboard, expanding to `1180 x 940` with the interactive 128-Harmonic User Additive Drawbar Deck.
  - Integrated OpenAM Suite toolbar, 3-pane Patch Browser, Analog Unison Ensemble (`2..12` voices), Drag-to-DAW WAV preview, MIDI CC Learn, Parameter Lock, A/B Compare, Coalesced Undo/Redo, and Extended Settings.
