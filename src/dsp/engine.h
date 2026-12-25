/*
 * Key & Cut engine: key change, vocal reduction and slowdown in one shared STFT.
 *
 * The input is written to a ring buffer. With all controls at zero the output
 * is read from it exactly the STFT's latency later, and the STFT does not run.
 * Otherwise the two are time-aligned, so switching between them is a plain
 * crossfade, with no jump in the song.
 *
 * Slowing down feeds the STFT less audio than arrives, so the song falls behind
 * its source by `lag_` frames. That is unavoidable on a live input, but it is
 * given back wherever it can be: in silence, and when the tempo returns to 0.
 */
#ifndef KEYCUT_ENGINE_H
#define KEYCUT_ENGINE_H

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>

#include "signalsmith-stretch/signalsmith-stretch.h"
#include "vocal_cut.h"

#ifndef KEYCUT_BLOCK
#define KEYCUT_BLOCK 4096
#endif
#ifndef KEYCUT_INTERVAL
#define KEYCUT_INTERVAL 1024
#endif

namespace keycut {

class Engine {
public:
    explicit Engine(float sample_rate) : stretch_(1), sample_rate_(sample_rate) {
        /* Not splitting the work over the interval saves an interval of latency,
         * at the price of one busier audio block per interval. */
        stretch_.configure(2, KEYCUT_BLOCK, KEYCUT_INTERVAL, false);
        stretch_.setUnityRate(true);
        stretch_.setSpectrumHook(&Engine::spectrum_hook, this);
        const int bands = stretch_.spectrumBands();
        vocal_cut_.configure(bands, 0.5f * sample_rate / (float)bands);
        latency_ = stretch_.inputLatency() + stretch_.outputLatency();
        quiet_after_ = (int)sample_rate;
        /* calloc, because clearing this much memory by hand takes milliseconds. */
        ring_ = static_cast<int16_t *>(std::calloc(kRingFrames, 2 * sizeof(int16_t)));
        if (!ring_) std::abort();
    }
    ~Engine() { std::free(ring_); }
    Engine(const Engine &) = delete;
    Engine &operator=(const Engine &) = delete;

    int latency() const { return latency_; }
    bool running() const { return running_; }

    void set_semitones(int semitones) {
        if (semitones == semitones_) return;
        semitones_ = semitones;
        apply();
    }

    /* 0..1 */
    void set_cut(float amount) {
        cut_ = amount;
        apply();
    }

    /* Relative to the source: 0 = as it is, -0.05 = 5% slower. Never above 0. */
    void set_tempo(float change) {
        tempo_ = change;
        apply();
    }

    /* 0..1 */
    void set_width(float width) { vocal_cut_.set_width(width); }
    void set_range(float low_hz, float high_hz) { vocal_cut_.set_range(low_hz, high_hz); }

    /* Stereo interleaved, in place. */
    void process(int16_t *audio, int frames) {
        while (frames > 0) {
            const int n = std::min(frames, (int)kMaxFrames);
            process_chunk(audio, n);
            audio += n * 2;
            frames -= n;
        }
    }

private:
    static constexpr int kMaxFrames = 256;
    static constexpr int kFadeFrames = 1024;
    static constexpr int kRingFrames = 1 << 21; /* 47 s at 44.1 kHz, 8 MB */
    static constexpr int kMaxLag = kRingFrames - 4096;
    static constexpr int kCell = 128; /* silence is tracked in steps of this */
    static constexpr int kSkipCells = 64;
    static constexpr int kQuietPeak = 32; /* -60 dBFS */

    static void spectrum_hook(void *context, std::complex<float> *left, std::complex<float> *right, bool previous) {
        VocalCut &cut = static_cast<Engine *>(context)->vocal_cut_;
        if (previous) cut.repeat(left, right);
        else cut.process(left, right);
    }

    bool wanted() const {
        return semitones_ != 0 || cut_ > 0.0f || tempo_ < 0.0f || lag_ > 0 || settle_ > 0;
    }

    void apply() {
        /* On the way to "off", what is playing fades out as it is. */
        if (!wanted()) return;
        vocal_cut_.set_amount(cut_);
        /* Above ~8 kHz the spectrum is moved instead of scaled, which keeps the air. */
        stretch_.setTransposeSemitones((float)semitones_, 8000.0f / sample_rate_);
    }

    void process_chunk(int16_t *audio, int n) {
        const bool on = wanted();
        if (on && !running_) {
            stretch_.reset();
            vocal_cut_.reset();
            running_ = true;
            warmup_ = latency_ + KEYCUT_INTERVAL;
        }

        const int now = write_;
        write(audio, n);

        if (running_) {
            const int used = read_input(now, n);
            float *in[2] = {in_[0], in_[1]}, *out[2] = {out_[0], out_[1]};
            stretch_.process(in, used, out, n);
            settle_ = std::max(0, settle_ - n);
        }

        const float step = 1.0f / (float)kFadeFrames;
        for (int i = 0; i < n; ++i) {
            const int16_t *dry = frame(now - latency_ + i);
            const int16_t left = dry[0], right = dry[1];

            if (!on) mix_ = std::max(0.0f, mix_ - step);
            else if (warmup_ > 0) --warmup_;
            else mix_ = std::min(1.0f, mix_ + step);

            audio[i * 2] = mix_ > 0.0f ? blend(left, out_[0][i]) : left;
            audio[i * 2 + 1] = mix_ > 0.0f ? blend(right, out_[1][i]) : right;
        }
        if (!on && mix_ <= 0.0f) running_ = false;
    }

    int16_t *frame(int pos) { return ring_ + (size_t)(pos & (kRingFrames - 1)) * 2; }

    void write(const int16_t *audio, int n) {
        for (int i = 0; i < n; ++i) {
            int16_t *to = frame(write_);
            to[0] = audio[i * 2];
            to[1] = audio[i * 2 + 1];
            cell_peak_ = std::max(cell_peak_, std::max(std::abs((int)to[0]), std::abs((int)to[1])));
            if ((write_ + 1) % kCell == 0) {
                quiet_[write_ / kCell] = cell_peak_ <= kQuietPeak;
                cell_peak_ = 0;
            }
            write_ = (write_ + 1) & (kRingFrames - 1);
        }
    }

    bool quiet_at(int pos) const { return quiet_[(pos & (kRingFrames - 1)) / kCell]; }

    /* Fills in_ with what the STFT hears during the n frames from `now` on, and
     * returns how many frames that is. */
    int read_input(int now, int n) {
        if (splice_ == 0 && lag_ > 0 && (tempo_ >= 0.0f || lag_ > kMaxLag)) {
            /* Back to live, by crossfading what goes into the STFT. */
            splice_ = kFadeFrames;
            splice_lag_ = lag_;
            lag_ = 0;
            settle_ = kFadeFrames + latency_ + 2 * KEYCUT_INTERVAL;
        }

        /* Start only when the STFT is what is heard, so that it fades in aligned. */
        const bool slow = tempo_ < 0.0f && splice_ == 0 && mix_ >= 1.0f;
        stretch_.setUnityRate(!slow);
        int used = n;
        if (slow) {
            skip_silence(now);
            owed_ += (float)n * (1.0f + tempo_);
            used = std::min(n, (int)owed_);
            owed_ -= (float)used;
        }

        const float scale = 1.0f / 32768.0f, step = 1.0f / (float)kFadeFrames;
        int peak = 0;
        for (int i = 0; i < used; ++i) {
            const int16_t *from = frame(now - lag_ + i);
            peak = std::max(peak, std::max(std::abs((int)from[0]), std::abs((int)from[1])));
            float left = from[0], right = from[1];
            if (splice_ > 0) {
                const int16_t *old = frame(now - splice_lag_ + i);
                const float w = (float)splice_-- * step;
                left += w * ((float)old[0] - left);
                right += w * ((float)old[1] - right);
            }
            in_[0][i] = left * scale;
            in_[1][i] = right * scale;
        }
        quiet_run_ = peak <= kQuietPeak ? std::min(quiet_run_ + used, quiet_after_) : 0;
        lag_ += n - used;
        return used;
    }

    /* After a second of silence the rest of it is dropped instead of played: long
     * enough not to touch a rest in the music, and it wins back the gap between
     * songs or the time the source is paused. */
    void skip_silence(int now) {
        if (quiet_run_ < quiet_after_) return;
        for (int i = 0; i < kSkipCells && lag_ >= 2 * kCell; ++i) {
            if (!quiet_at(now - lag_) || !quiet_at(now - lag_ + kCell)) break;
            lag_ -= kCell;
        }
    }

    int16_t blend(int16_t dry, float wet) const {
        const float v = (float)dry * (1.0f - mix_) + soft_clip(wet) * 32768.0f * mix_;
        return (int16_t)std::lrintf(std::min(32767.0f, std::max(-32768.0f, v)));
    }

    /* New phases can push a loud master over full scale; round those peaks off. */
    static float soft_clip(float x) {
        const float knee = 0.9f, room = 1.0f - knee;
        const float a = std::fabs(x);
        if (a <= knee) return x;
        const float over = (a - knee) / room;
        return std::copysign(knee + room * over / (1.0f + over), x);
    }

    signalsmith::stretch::SignalsmithStretch<float> stretch_;
    VocalCut vocal_cut_;
    float sample_rate_;
    int latency_ = 0;

    int semitones_ = 0;
    float cut_ = 0.0f;
    float tempo_ = 0.0f;

    int16_t *ring_ = nullptr;
    int write_ = 0;
    bool quiet_[kRingFrames / kCell] = {};
    int cell_peak_ = 0;

    int lag_ = 0;        /* frames the STFT's input is behind the source */
    float owed_ = 0.0f;  /* fraction of a frame still to be read */
    int splice_ = 0;     /* frames left of a crossfade back to live... */
    int splice_lag_ = 0; /* ...from this far behind */
    int settle_ = 0;     /* frames until that has left the STFT */
    int quiet_run_ = 0;   /* frames of silence read so far, up to... */
    int quiet_after_ = 0; /* ...this many */

    bool running_ = false;
    int warmup_ = 0;
    float mix_ = 0.0f;
    float in_[2][kMaxFrames] = {}, out_[2][kMaxFrames] = {};
};

}  // namespace keycut

#endif
