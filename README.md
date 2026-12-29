# openZeta

**openZeta** is a clean-room 6-oscillator real-time FFT-bandlimited spectral waveshaping synthesizer available in **VST3**, **AU**, **CLAP**, **LV2**, and low-latency **Standalone** formats for macOS, Windows, and Linux.

![openZeta Synth & Waveshaper Cockpit](docs/screenshots/preview.png)

![openZeta 16-Row Modulation Matrix & 6-Stage Mastering FX](docs/screenshots/matrix_fx.png)

---

## Highlights

- **6 Bandlimited Waveshaping Oscillators & `MULTI` 48-Saw Stack**:
  - **60 Clean-Room Factory Waveforms** (Vintage Saws, Squares, Pulses, Triangles, Sync Sweeps, 2-Op FM Spectra, Vowel Formants, Additive Drawbar Organs, Chimes, Sub-Waves, and Filtered/White Noise) plus **6 User Single-Cycle `.wav` Slots** with drag-and-drop import.
  - **14 Real-Time FFT-Bandlimited Waveshapers per Oscillator**: `Warp` (wavefolder), `Twist` (phase wrap & polarity flip), `Multipoint` (3-point notch), `Window` (triangular envelope), `Drive` (high-gain saturation), `Wave` (fundamental boost), `Offset` (opposite-polarity wrap), `Shrink` (cycle time-compression), `SelfSync` (`1x..8x` internal hard-sync), `Bit Crush`, `Symmetry` (continuous bipolar time-axis PWM skew), `DC Adjust`, `Spectral HPF`, and `Spectral LPF`.
  - **Zero-Allocation 2048-Point FFT Mip-Mapping**: Every waveshaper edit or live Mod Matrix modulation is transformed through an in-place 2048-point radix-2 real FFT and brickwall-filtered across 10 octave mip-tables for alias-free playback across the full MIDI range.
  - **`SMULTI` & `FMULTI` 8-Saw Stereo Unison**: Expands each oscillator into 8 detuned stereo sub-oscillators (4 balanced L/R pairs) — up to **48 detuned waveshaped oscillators per voice** before global Analog Unison.
  - **Circular Inter-Oscillator Group Modulation**: `ADD`, `RING`, `HARD SYNC`, `PM` (Phase Modulation), and `FM` (Through-Zero Linear Frequency Modulation) across circular neighbor oscillators (`1 -> 2 -> 3 -> 4 -> 5 -> 6 -> 1`) with continuous `BUS 1/2` filter crossfading.
- **Dual 36 dB/oct `Separation` ZDF Multimode Filters**:
  - Parallel or Serial/Dual routing (**up to 72 dB/oct** when two 36 dB/oct 6-pole ZDF filters run in series).
  - 11 Filter Modes (`Off`, `12/24/36 dB LPF`, `12/24 dB HPF`, `12/24 dB BPF`, `12 dB Notch`, `36 dB 3-Formant Vowel`, `Reso Comb`) with per-filter **`Separation`** (`±2` octaves stage frequency offset for vocal/reese twin resonant peaks) and stage soft `Limiter`.
- **Built-In Analog Unison Ensemble**:
  - Up to 32 polyphonic voices (24-voice default) + Mono / Legato / Glide + front-panel **Analog Unison** (`Analog 60%` default model with ZDF ~210 Hz Body center fundamental crossover and per-card Hermite drift).
- **8× 6-Stage Sloped Envelopes, 8× Dual-Wave Morphing LFOs, 2D X-Y Pad & 16-Row Curved Mod Matrix**:
  - `EG 1..6`, `Amp EG`, and bipolar `Pitch EG` (`Delay -> Attack -> Slope Time / Slope Level -> Decay -> Sustain -> Release` with `Linear`, `Exponential`, and `Convex` curves).
  - 6 per-voice local LFOs + 2 global LFOs combining `Wave 1` and `Wave 2` via `Time Morph`, `Add`, `Subtract`, `Multiply`, `Minimum`, `Maximum`, `Half 1/2`, and `One-Shot`.
  - **16-Row Modulation Matrix**: `35 Sources × Min Range × Bipolar Depth × 16 Transfer Curves × 21 Secondary Controls -> 87 Synth, Waveshaper, Filter & FX Destinations`.
  - Interactive **2D X-Y Vector Morph Pad** & tempo-synced **Arpeggiator** (`Up`, `Down`, `Up/Down`, `Random`, `Chord`, `1..4` octaves, `Gate`, `Swing`).
- **6-Stage Mastering FX Rack + 7-Band Graphic EQ / 30-Curve Cabinet Simulator**:
  - `1. Distortion / Decimator` -> `2. 6-Voice Modulator` (`6-Voice Chorus`, `Flanger`, `Quad Phaser`) -> `3. 3-Mode Compressor` -> `4. Stereo Ping-Pong Tempo Delay` -> `5. 4-Mode Stereo Reverb` -> **`6. 7-Band Graphic Master EQ` (`63 Hz .. 16 kHz` + 12 `EQ Mode` shift profiles) + 30-Curve Stereo Amp/Cabinet `Simulator`** -> optional `Post-FX` & `Safety Limiter`.
- **Native Zeta `.fxb` / `.fxp` Bank Loader & Saver**:
  - Directly loads and exports zlib-compressed 768-slot `.fxb` banks, single `.fxp` presets, and `.zip` soundbank archives.
  - Bundled with **128-patch `Alan M Bank A`** (`Leads`, `48-Saw Supersaws`, `Twin-Peak Separation Reeses`, `Trance Plucks`, `Spectral Pads`, `Arpeggios`, `Keys`, and `FX`).

---

## Building from Source

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel 4
ctest --test-dir build -C Release --output-on-failure
```

---

## License

Distributed under the **GNU Affero General Public License v3.0 (AGPL-3.0)** — see [LICENSE](LICENSE) and [THIRD_PARTY.md](THIRD_PARTY.md). Bundled UI fonts under `fonts/` are licensed under the SIL Open Font License 1.1 (`fonts/OFL-*.txt`).
