/*
 * Vocal reduction for a stereo spectrum.
 *
 * Lead vocals are normally mixed to the centre, so each bin's centre part is
 * estimated from its mid/side balance, then removed from both channels. Two
 * things keep the backing alive: only the vocal range is touched, and bins
 * that look like a drum hit (energy spread evenly over frequency instead of
 * standing out as a sustained partial) are mostly left alone.
 */
#ifndef KEYCUT_VOCAL_CUT_H
#define KEYCUT_VOCAL_CUT_H

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstring>
#include <vector>

namespace keycut {

/* log2/exp2 good to a fraction of a dB, and simple enough to vectorise. */
static inline float fast_log2(float x) {
    int32_t i;
    std::memcpy(&i, &x, sizeof i);
    const float exponent = (float)((i >> 23) - 127);
    i = (i & 0x007fffff) | 0x3f800000;
    float m;
    std::memcpy(&m, &i, sizeof m);
    m -= 1.0f;
    return exponent + m * (1.3465f - 0.3465f * m);
}

static inline float fast_exp2(float x) {
    x = std::max(x, -126.0f); /* the smallest exponent a normal float has */
    const float whole = std::floor(x);
    const float frac = x - whole;
    const int32_t i = ((int32_t)whole + 127) * (1 << 23);
    float scale;
    std::memcpy(&scale, &i, sizeof scale);
    return scale * (1.0f + frac * (0.6565f + 0.3435f * frac));
}

class VocalCut {
public:
    void configure(int bands, float bin_hz) {
        bands_ = bands;
        bin_hz_ = bin_hz;
        mid_.assign(bands, 0.0f);
        side_.assign(bands, 0.0f);
        sustained_.assign(bands, 0.0f);
        log_mid_.assign(bands, 0.0f);
        range_.assign(bands, 1.0f);
        gain_.assign(bands, 0.0f);
    }

    void reset() {
        std::fill(mid_.begin(), mid_.end(), 0.0f);
        std::fill(side_.begin(), side_.end(), 0.0f);
        std::fill(sustained_.begin(), sustained_.end(), 0.0f);
        std::fill(gain_.begin(), gain_.end(), 0.0f);
    }

    /* 0..1 */
    void set_amount(float amount) { amount_ = amount; }

    /* 0..1: from "only what is dead centre" to "anything not hard-panned". */
    void set_width(float width) { slope_ = std::exp2(4.0f * width - 2.0f); }

    void set_range(float low_hz, float high_hz) {
        for (int b = 0; b < bands_; ++b) {
            const float hz = ((float)b + 0.5f) * bin_hz_;
            range_[b] = 1.0f / ((1.0f + pow8(low_hz / hz)) * (1.0f + pow8(hz / high_hz)));
        }
    }

    void process(std::complex<float> *left, std::complex<float> *right) {
        if (amount_ <= 0.0f) return;
        analyse(left, right);
        apply(left, right);
    }

    /* The same cut as last time, for a second look at audio already processed. */
    void repeat(std::complex<float> *left, std::complex<float> *right) const {
        if (amount_ > 0.0f) apply(left, right);
    }

    /* Work out how much of each bin to remove. */
    void analyse(const std::complex<float> *left, const std::complex<float> *right) {
        const int n = bands_;

        for (int b = 0; b < n; ++b) {
            const float lr = left[b].real(), li = left[b].imag();
            const float rr = right[b].real(), ri = right[b].imag();
            const float m = (lr + rr) * (lr + rr) + (li + ri) * (li + ri) + kFloor;
            const float s = (lr - rr) * (lr - rr) + (li - ri) * (li - ri);
            mid_[b] += 0.7f * (m - mid_[b]);
            side_[b] += 0.7f * (s - side_[b]);
            sustained_[b] += 0.5f * (m - sustained_[b]);
            log_mid_[b] = fast_log2(m);
        }

        /* Mean level around each bin, in log terms so that peaks don't dominate. */
        float sum = log_mid_[0] * (float)(kSpread + 1);
        for (int b = 0; b < kSpread; ++b) sum += log_mid_[b];
        for (int b = 0; b < n; ++b) {
            sum += log_mid_[std::min(b + kSpread, n - 1)] - log_mid_[std::max(b - kSpread - 1, 0)];
            gain_[b] = sum * (1.0f / (float)(2 * kSpread + 1));
        }

        for (int b = 0; b < n; ++b) {
            const int lo = std::max(b - 1, 0), hi = std::min(b + 1, n - 1);
            const float m = mid_[lo] + mid_[b] + mid_[hi];
            const float s = side_[lo] + side_[b] + side_[hi];
            /* 1 in the centre, 0 when hard-panned (side == mid), whatever the width. */
            const float side_ratio = std::min(1.0f, s / m);
            const float centre = 1.0f - fast_exp2(slope_ * fast_log2(side_ratio + kFloor));
            float tonal = sustained_[b] / fast_exp2(gain_[b]);
            tonal *= tonal;
            gain_[b] = amount_ * range_[b] * centre * tonal / (1.0f + tonal);
        }
    }

    void apply(std::complex<float> *left, std::complex<float> *right) const {
        for (int b = 0; b < bands_; ++b) {
            const float g = gain_[b], keep = 1.0f - g, half = 0.5f * g;
            const float lr = left[b].real(), li = left[b].imag();
            const float rr = right[b].real(), ri = right[b].imag();
            const float cr = half * (lr + rr), ci = half * (li + ri);
            left[b] = {(lr - cr) * keep, (li - ci) * keep};
            right[b] = {(rr - cr) * keep, (ri - ci) * keep};
        }
    }

private:
    static constexpr int kSpread = 15;
    static constexpr float kFloor = 1e-9f;

    static float pow8(float x) {
        x *= x;
        x *= x;
        return x * x;
    }

    int bands_ = 0;
    float bin_hz_ = 1.0f;
    float amount_ = 0.0f, slope_ = 1.0f;
    std::vector<float> mid_, side_, sustained_, log_mid_, range_, gain_;
};

}  // namespace keycut

#endif
