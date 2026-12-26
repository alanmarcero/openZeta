// SPDX-License-Identifier: MPL-2.0
#include "dsp/ZetaFft.h"
#include <cmath>

namespace zeta {

namespace {
constexpr double kTwoPi = 6.28318530717958647692;
} // namespace

ZetaFft2048::ZetaFft2048() noexcept {
    // 10-bit bit-reversal table for N/2 = 1024 complex FFT
    for (int i = 0; i < kHalf; ++i) {
        uint16_t rev = 0;
        uint16_t x = static_cast<uint16_t>(i);
        for (int b = 0; b < 10; ++b) {
            rev = static_cast<uint16_t>((rev << 1) | (x & 1u));
            x >>= 1;
        }
        bitRev_[static_cast<size_t>(i)] = rev;

        const double ang1024 = -kTwoPi * static_cast<double>(i) / static_cast<double>(kHalf);
        twCos1024_[static_cast<size_t>(i)] = static_cast<float>(std::cos(ang1024));
        twSin1024_[static_cast<size_t>(i)] = static_cast<float>(std::sin(ang1024));
    }

    for (int k = 0; k <= kHalf; ++k) {
        const double ang2048 = -kTwoPi * static_cast<double>(k) / static_cast<double>(kN);
        splitCos_[static_cast<size_t>(k)] = static_cast<float>(std::cos(ang2048));
        splitSin_[static_cast<size_t>(k)] = static_cast<float>(std::sin(ang2048));
    }
}

void ZetaFft2048::complexFft1024(float* re, float* im, bool invert) const noexcept {
    for (int i = 0; i < kHalf; ++i) {
        const int j = bitRev_[static_cast<size_t>(i)];
        if (i < j) {
            std::swap(re[i], re[j]);
            std::swap(im[i], im[j]);
        }
    }

    const float sign = invert ? -1.0f : 1.0f;
    for (int len = 2; len <= kHalf; len <<= 1) {
        const int halfLen = len >> 1;
        const int step = kHalf / len;
        for (int base = 0; base < kHalf; base += len) {
            int twIdx = 0;
            for (int j = 0; j < halfLen; ++j, twIdx += step) {
                const float wr = twCos1024_[static_cast<size_t>(twIdx)];
                const float wi = sign * twSin1024_[static_cast<size_t>(twIdx)];
                const int u = base + j;
                const int v = u + halfLen;
                const float tr = wr * re[v] - wi * im[v];
                const float ti = wr * im[v] + wi * re[v];
                re[v] = re[u] - tr;
                im[v] = im[u] - ti;
                re[u] += tr;
                im[u] += ti;
            }
        }
    }

    if (invert) {
        constexpr float invHalf = 1.0f / static_cast<float>(kHalf);
        for (int i = 0; i < kHalf; ++i) {
            re[i] *= invHalf;
            im[i] *= invHalf;
        }
    }
}

void ZetaFft2048::forward(const float* timeIn, float* outRe, float* outIm) noexcept {
    for (int i = 0; i < kHalf; ++i) {
        workRe_[static_cast<size_t>(i)] = timeIn[2 * i];
        workIm_[static_cast<size_t>(i)] = timeIn[2 * i + 1];
    }

    complexFft1024(workRe_.data(), workIm_.data(), false);

    // DC (k = 0) and Nyquist (k = 1024)
    outRe[0] = workRe_[0] + workIm_[0];
    outIm[0] = 0.0f;
    outRe[kHalf] = workRe_[0] - workIm_[0];
    outIm[kHalf] = 0.0f;

    for (int k = 1; k < kHalf; ++k) {
        const int nk = kHalf - k;
        const float zrK_re = workRe_[static_cast<size_t>(k)];
        const float zrK_im = workIm_[static_cast<size_t>(k)];
        const float zrN_re = workRe_[static_cast<size_t>(nk)];
        const float zrN_im = workIm_[static_cast<size_t>(nk)];

        // Even & Odd 1024-pt DFT components
        const float er = 0.5f * (zrK_re + zrN_re);
        const float ei = 0.5f * (zrK_im - zrN_im);
        const float or_ = 0.5f * (zrK_im + zrN_im);
        const float oi = -0.5f * (zrK_re - zrN_re);

        const float wr = splitCos_[static_cast<size_t>(k)];
        const float wi = splitSin_[static_cast<size_t>(k)];
        const float twOr = wr * or_ - wi * oi;
        const float twOi = wr * oi + wi * or_;

        outRe[k] = er + twOr;
        outIm[k] = ei + twOi;
    }
}

void ZetaFft2048::inverse(const float* inRe, const float* inIm, float* timeOut) noexcept {
    // Reconstruct packed 1024-point spectrum Z[k] = E[k] + i * O[k]
    workRe_[0] = 0.5f * (inRe[0] + inRe[kHalf]);
    workIm_[0] = 0.5f * (inRe[0] - inRe[kHalf]);

    for (int k = 1; k < kHalf; ++k) {
        const int nk = kHalf - k;
        const float xkRe = inRe[k];
        const float xkIm = inIm[k];
        // Conjugate symmetry X[N - k] = conj(X[k])
        const float xnRe = inRe[nk];
        const float xnIm = -inIm[nk];

        const float er = 0.5f * (xkRe + xnRe);
        const float ei = 0.5f * (xkIm + xnIm);

        const float dr = 0.5f * (xkRe - xnRe);
        const float di = 0.5f * (xkIm - xnIm);

        // Multiply (dr + i*di) by conj(W_2048^k) = wr - i*wi to recover O[k]
        const float wr = splitCos_[static_cast<size_t>(k)];
        const float wi = -splitSin_[static_cast<size_t>(k)];
        const float or_ = wr * dr - wi * di;
        const float oi = wr * di + wi * dr;

        // Z[k] = E[k] + i * O[k] = (er - oi) + i * (ei + or_)
        workRe_[static_cast<size_t>(k)] = er - oi;
        workIm_[static_cast<size_t>(k)] = ei + or_;
    }

    complexFft1024(workRe_.data(), workIm_.data(), true);

    for (int i = 0; i < kHalf; ++i) {
        timeOut[2 * i] = workRe_[static_cast<size_t>(i)];
        timeOut[2 * i + 1] = workIm_[static_cast<size_t>(i)];
    }
}

} // namespace zeta
