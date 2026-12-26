# Changelog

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
