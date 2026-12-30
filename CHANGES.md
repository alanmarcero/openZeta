# Changelog

## v1.0.3 (2026-12-30)

- Fixed all 6 FX Stage status LEDs on the Matrix & FX tab failing to repaint when FX modes, mixes, presets, or undo/redo states changed.
- Added interactive MIDI Learn and MIDI Unlearn across all single- and multi-parameter context menus with an editor-anchored status banner, Escape/click cancel, learned confirmation readout, and live hover-bar status.
- Wired `ARP ENABLE`, full `X-Y Morph Pad` (`xy_x` / `xy_y`), and vertical fader label areas to the parameter context menu; routed CC 0-119 through MIDI Learn and CC mappings before built-in handlers with immediate parameter sync; and guarded MIDI Learn against channel mode messages (CC 120/121/123).

## v1.0.2 (2026-12-27)

- Added a clean bottom-right plugin version readout (`v1.0.2`) to the docked hover info bar, positioned clear of hover text and the bottom-right window resize grip.

## v1.0.1 (2026-12-27)

- Fixed Windows CI `pluginval` validation and release zip packaging to target `Release` VST3, CLAP, and Standalone artefacts explicitly, verify a non-empty `x86_64-win` VST3 binary before validating and zipping, and fail the job if `pluginval.exe` returns a non-zero exit code.
- Raised default polyphony from 16 to 24 voices (retaining the 32-voice maximum).

## v1.0.0 (2026-12-25)

- Initial release of **openZeta** (`VST3`, `AU`, `CLAP`, `LV2`, and `Standalone`).
- **6-Oscillator Real-Time FFT-Bandlimited Waveshaping Engine**:
  - 60 clean-room mathematically generated single-cycle waveforms + 6 user `.wav` single-cycle slots.
  - 14 real-time waveshapers per oscillator (`Warp`, `Twist`, `Multipoint`, `Window`, `Drive`, `Wave`, `Offset`, `Shrink`, `SelfSync`, `Bit Crush`, `Symmetry`, `DC Adjust`, `Spectral HPF`, `Spectral LPF`) with zero-allocation 2048-point radix-2 real FFT 10-octave mip-map anti-aliasing.
  - `SMULTI` and `FMULTI` 8-saw stereo oscillator modes (up to 48 detuned waveshaped oscillators per voice) and circular `ADD / RING / SYNC / PM / FM` inter-oscillator modulation.
- **Dual 36 dB/oct `Separation` ZDF Filters & Analog Unison**:
  - Parallel and Serial (`72 dB/oct` cascade) routing across 11 filter modes with `Separation` twin-peak formant stage offsets and per-filter soft `Limiter`.
  - Integrated Analog Unison Ensemble (`Analog 60%` default with ZDF Body center fundamental anchor).
- **Modulation, Arpeggiator & 6-Stage Mastering FX**:
  - 8× 6-stage sloped envelopes, 6 local + 2 global dual-wave morphing LFOs, 2D X-Y Morph Pad, tempo-synced Arpeggiator, and 16-row curved Modulation Matrix.
  - 6-stage Mastering FX Rack (`Distortion/Decimator`, `6-Voice Modulator`, `3-Mode Compressor`, `Stereo Tempo Delay`, `4-Mode Stereo Reverb`, and `7-Band Graphic EQ` + `30-Curve Cabinet Simulator`).
- **Native Zeta `.fxb` / `.fxp` Bank Support**:
  - Full RFC 1950 `zlib` 768-program `.fxb` and single `.fxp` loader/exporter plus embedded 128-patch **Alan M Bank A**.
