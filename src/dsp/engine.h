/*
 * Key & Cut engine: key change and vocal reduction in one shared STFT.
 *
 * The input always runs through a delay line exactly as long as the STFT's
 * latency. With both controls at zero that delay is all there is, and the STFT
 * does not run. Otherwise the two are time-aligned, so switching between them
 * is a plain crossfade, with no jump in the song.
 */
#ifndef KEYCUT_ENGINE_H
#define KEYCUT_ENGINE_H

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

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
        stretch_.configure(2, KEYCUT_BLOCK, KEYCUT_INTERVAL, true);
        stretch_.setUnityRate(true);
        stretch_.setSpectrumHook(&Engine::spectrum_hook, this);
        const int bands = stretch_.spectrumBands();
        vocal_cut_.configure(bands, 0.5f * sample_rate / (float)bands);
        latency_ = stretch_.inputLatency() + stretch_.outputLatency();
        delay_.assign((size_t)(latency_ + kMaxFrames) * 2, 0);
    }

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

    static void spectrum_hook(void *context, std::complex<float> *left, std::complex<float> *right) {
        static_cast<Engine *>(context)->vocal_cut_.process(left, right);
    }

    bool wanted() const { return semitones_ != 0 || cut_ > 0.0f; }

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

        const int size = (int)delay_.size() / 2;
        int read = delay_pos_ - latency_;
        if (read < 0) read += size;
        for (int i = 0; i < n; ++i) {
            delay_[delay_pos_ * 2] = audio[i * 2];
            delay_[delay_pos_ * 2 + 1] = audio[i * 2 + 1];
            if (++delay_pos_ == size) delay_pos_ = 0;
        }

        if (running_) {
            for (int i = 0; i < n; ++i) {
                in_[0][i] = (float)audio[i * 2] * (1.0f / 32768.0f);
                in_[1][i] = (float)audio[i * 2 + 1] * (1.0f / 32768.0f);
            }
            float *in[2] = {in_[0], in_[1]}, *out[2] = {out_[0], out_[1]};
            stretch_.process(in, n, out, n);
        }

        const float step = 1.0f / (float)kFadeFrames;
        for (int i = 0; i < n; ++i) {
            const int16_t left = delay_[read * 2], right = delay_[read * 2 + 1];
            if (++read == size) read = 0;

            if (!on) mix_ = std::max(0.0f, mix_ - step);
            else if (warmup_ > 0) --warmup_;
            else mix_ = std::min(1.0f, mix_ + step);

            audio[i * 2] = mix_ > 0.0f ? blend(left, out_[0][i]) : left;
            audio[i * 2 + 1] = mix_ > 0.0f ? blend(right, out_[1][i]) : right;
        }
        if (!on && mix_ <= 0.0f) running_ = false;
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

    std::vector<int16_t> delay_;
    int delay_pos_ = 0;
    bool running_ = false;
    int warmup_ = 0;
    float mix_ = 0.0f;
    float in_[2][kMaxFrames] = {}, out_[2][kMaxFrames] = {};
};

}  // namespace keycut

#endif
