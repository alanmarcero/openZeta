// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "dsp/ZetaTypes.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace zeta {

// Zero-allocation realtime Arpeggiator supporting Up, Down, Up/Down, Random, and Chord modes
// across 1..4 octaves with tempo sync, gate length, and swing.
class ZetaArpeggiator final {
public:
    struct StepCallback {
        template <typename NoteOnFn, typename NoteOffFn>
        static void noop(NoteOnFn&&, NoteOffFn&&) noexcept {}
    };

    void prepare(double sampleRate) noexcept {
        sr_ = (std::isfinite(sampleRate) && sampleRate >= 8000.0) ? sampleRate : 48000.0;
        reset();
    }

    void reset() noexcept {
        heldCount_ = 0;
        stepIdx_ = 0;
        dir_ = 1;
        stepPhase_ = 0.0;
        gateOpen_ = false;
        activeCount_ = 0;
        stepCounter_ = 0;
    }

    void noteOn(int note, int velocity) noexcept {
        if (note < 0 || note > 127 || velocity <= 0)
            return;
        for (int i = 0; i < heldCount_; ++i) {
            if (heldNotes_[static_cast<size_t>(i)] == note) {
                heldVels_[static_cast<size_t>(i)] = static_cast<uint8_t>(std::clamp(velocity, 1, 127));
                return;
            }
        }
        if (heldCount_ >= 16)
            return;
        heldNotes_[static_cast<size_t>(heldCount_)] = static_cast<uint8_t>(note);
        heldVels_[static_cast<size_t>(heldCount_)]  = static_cast<uint8_t>(std::clamp(velocity, 1, 127));
        ++heldCount_;
        sortHeld();
        if (heldCount_ == 1) {
            stepPhase_ = 0.9999; // Trigger immediately on first key
            stepIdx_ = 0;
            dir_ = 1;
        }
    }

    void noteOff(int note) noexcept {
        for (int i = 0; i < heldCount_; ++i) {
            if (heldNotes_[static_cast<size_t>(i)] == note) {
                for (int j = i; j < heldCount_ - 1; ++j) {
                    heldNotes_[static_cast<size_t>(j)] = heldNotes_[static_cast<size_t>(j + 1)];
                    heldVels_[static_cast<size_t>(j)]  = heldVels_[static_cast<size_t>(j + 1)];
                }
                --heldCount_;
                break;
            }
        }
    }

    template <typename NoteOffFn>
    void releaseActive(NoteOffFn&& onNoteOff) noexcept {
        for (int i = 0; i < activeCount_; ++i)
            onNoteOff(static_cast<int>(activeNotes_[static_cast<size_t>(i)]));
        activeCount_ = 0;
        gateOpen_ = false;
    }

    bool isGateOpen() const noexcept { return gateOpen_; }
    int heldCount() const noexcept { return heldCount_; }

    template <typename NoteOnFn, typename NoteOffFn>
    void advance(int numSamples, const ArpParams& p, double bpm,
                 NoteOnFn&& onNoteOn, NoteOffFn&& onNoteOff) noexcept {
        if (!p.enabled || heldCount_ <= 0) {
            if (activeCount_ > 0)
                releaseActive(onNoteOff);
            return;
        }

        static constexpr double kStepBeats[8] = {
            1.0, 0.5, 0.75, 0.3333333, 0.25, 0.375, 0.1666667, 0.125
        };
        const double safeBpm = std::clamp(bpm, 40.0, 260.0);
        const double beats = kStepBeats[std::clamp(p.sync, 0, 7)];
        const double swingFactor = ((stepCounter_ & 1) != 0)
            ? (1.0 + 0.5 * std::clamp(static_cast<double>(p.swing), 0.0, 0.6))
            : (1.0 - 0.5 * std::clamp(static_cast<double>(p.swing), 0.0, 0.6));
        const double stepSec = std::max(0.02, (60.0 / safeBpm) * beats * swingFactor);
        const double inc = static_cast<double>(std::max(1, numSamples)) / (sr_ * stepSec);
        const double gateLen = std::clamp(static_cast<double>(p.gate), 0.08, 0.98);

        stepPhase_ += inc;
        if (gateOpen_ && stepPhase_ >= gateLen && stepPhase_ < 1.0) {
            releaseActive(onNoteOff);
        }

        if (stepPhase_ >= 1.0) {
            stepPhase_ -= std::floor(stepPhase_);
            if (activeCount_ > 0)
                releaseActive(onNoteOff);

            ++stepCounter_;
            const int octs = std::clamp(p.octaves, 1, 4);
            const int totalNotes = heldCount_ * octs;

            if (p.mode == 4) {
                // Chord trigger mode
                activeCount_ = 0;
                for (int i = 0; i < heldCount_ && activeCount_ < 16; ++i) {
                    const int n = std::clamp(static_cast<int>(heldNotes_[static_cast<size_t>(i)]), 0, 127);
                    activeNotes_[static_cast<size_t>(activeCount_++)] = static_cast<uint8_t>(n);
                    onNoteOn(n, static_cast<int>(heldVels_[static_cast<size_t>(i)]));
                }
                gateOpen_ = true;
                return;
            }

            int pick = 0;
            if (p.mode == 0) { // Up
                pick = stepIdx_ % totalNotes;
                stepIdx_ = (stepIdx_ + 1) % totalNotes;
            } else if (p.mode == 1) { // Down
                pick = (totalNotes - 1) - (stepIdx_ % totalNotes);
                stepIdx_ = (stepIdx_ + 1) % totalNotes;
            } else if (p.mode == 2) { // Up/Down
                if (totalNotes <= 1) {
                    pick = 0;
                } else {
                    stepIdx_ = std::clamp(stepIdx_, 0, totalNotes - 1);
                    pick = stepIdx_;
                    stepIdx_ += dir_;
                    if (stepIdx_ >= totalNotes) {
                        stepIdx_ = std::max(0, totalNotes - 2);
                        dir_ = -1;
                    } else if (stepIdx_ < 0) {
                        stepIdx_ = std::min(totalNotes - 1, 1);
                        dir_ = 1;
                    }
                }
            } else { // Random
                rng_ = rng_ * 1664525u + 1013904223u;
                pick = static_cast<int>((rng_ >> 16) % static_cast<uint32_t>(totalNotes));
            }

            const int baseSlot = pick % heldCount_;
            const int octOff   = pick / heldCount_;
            const int note = std::clamp(static_cast<int>(heldNotes_[static_cast<size_t>(baseSlot)]) + octOff * 12, 0, 127);
            const int vel  = static_cast<int>(heldVels_[static_cast<size_t>(baseSlot)]);

            activeNotes_[0] = static_cast<uint8_t>(note);
            activeCount_ = 1;
            gateOpen_ = true;
            onNoteOn(note, vel);
        }
    }

private:
    void sortHeld() noexcept {
        for (int i = 1; i < heldCount_; ++i) {
            const uint8_t n = heldNotes_[static_cast<size_t>(i)];
            const uint8_t v = heldVels_[static_cast<size_t>(i)];
            int j = i - 1;
            while (j >= 0 && heldNotes_[static_cast<size_t>(j)] > n) {
                heldNotes_[static_cast<size_t>(j + 1)] = heldNotes_[static_cast<size_t>(j)];
                heldVels_[static_cast<size_t>(j + 1)]  = heldVels_[static_cast<size_t>(j)];
                --j;
            }
            heldNotes_[static_cast<size_t>(j + 1)] = n;
            heldVels_[static_cast<size_t>(j + 1)]  = v;
        }
    }

    double sr_ = 48000.0;
    std::array<uint8_t, 16> heldNotes_{};
    std::array<uint8_t, 16> heldVels_{};
    int heldCount_ = 0;

    std::array<uint8_t, 16> activeNotes_{};
    int activeCount_ = 0;
    int stepIdx_ = 0;
    int dir_ = 1;
    uint32_t stepCounter_ = 0;
    uint32_t rng_ = 0x9E3779B9u;
    double stepPhase_ = 0.0;
    bool gateOpen_ = false;
};

} // namespace zeta
