/* Loads the built module like Schwung does and checks what it does to audio. */
#include <dlfcn.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <random>
#include <string>
#include <vector>

extern "C" {
#include "schwung/audio_fx_api_v2.h"

/* Everything the audio callback runs must be allocation-free. */
static bool counting = false;
static int allocations = 0;
void *__libc_malloc(size_t);
void __libc_free(void *);
void *malloc(size_t n) { allocations += counting; return __libc_malloc(n); }
void free(void *p) { allocations += counting && p; __libc_free(p); }
}

static constexpr int kRate = MOVE_SAMPLE_RATE, kBlock = MOVE_FRAMES_PER_BLOCK, kLatency = 4096;
static audio_fx_api_v2_t *api;
static int failures = 0;

#define CHECK(ok, ...) do { if (!(ok)) { ++failures; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

using Audio = std::vector<int16_t>;
using Source = std::function<double(int frame, int channel)>;

struct Fx {
    void *p = api->create_instance(".", nullptr);
    ~Fx() { api->destroy_instance(p); }

    void set(const char *key, const char *val) {
        counting = true;
        api->set_param(p, key, val);
        counting = false;
    }
    std::string get(const char *key) {
        char buf[256];
        counting = true;
        int n = api->get_param(p, key, buf, sizeof buf);
        counting = false;
        return n < 0 ? "<none>" : std::string(buf, n);
    }
    Audio run(const Audio &in) {
        Audio out = in;
        counting = true;
        for (size_t i = 0; i + kBlock * 2 <= out.size(); i += kBlock * 2) api->process_block(p, &out[i], kBlock);
        counting = false;
        return out;
    }
};

static Audio make(int blocks, const Source &source) {
    Audio a((size_t)blocks * kBlock * 2);
    for (size_t i = 0; i < a.size(); ++i) a[i] = (int16_t)std::lrint(32767 * source((int)(i / 2), (int)(i & 1)));
    return a;
}

static double sine(double hz, int frame) { return std::sin(2 * M_PI * hz * frame / kRate); }

/* Amplitude of one frequency in the second half of a channel (0..1). */
static double level(const Audio &a, int channel, double hz) {
    const int frames = (int)a.size() / 2, from = frames / 2, n = frames - from;
    double re = 0, im = 0, norm = 0;
    for (int i = 0; i < n; ++i) {
        double w = 0.5 - 0.5 * std::cos(2 * M_PI * i / n), x = a[(size_t)(from + i) * 2 + channel] / 32767.0;
        re += w * x * std::cos(2 * M_PI * hz * i / kRate);
        im += w * x * std::sin(2 * M_PI * hz * i / kRate);
        norm += w;
    }
    return 2 * std::hypot(re, im) / norm;
}

static double db(double x) { return 20 * std::log10(x + 1e-9); }

static bool delayed_copy(const Audio &out, const Audio &in, int from_frame, int to_frame) {
    return std::equal(out.begin() + from_frame * 2, out.begin() + to_frame * 2, in.begin() + (from_frame - kLatency) * 2);
}

static void test_off_is_a_pure_delay() {
    std::mt19937 rng(1);
    Audio in = make(200, [&](int, int) { return (double)(int)(rng() % 65535 - 32767) / 32767; });
    Fx fx;
    CHECK(delayed_copy(fx.run(in), in, kLatency, 200 * kBlock), "off must pass audio through unchanged");
}

static void test_switching_keeps_time_and_does_not_click() {
    Audio in = make(400, [](int i, int ch) { return 0.5 * sine(ch ? 330 : 220, i); });
    const double natural = 0.5 * 2 * M_PI * 330 / kRate * 32767;
    Fx fx;
    Audio all;
    /* Width 0 with a far-away range: the STFT runs, but must reproduce the input. */
    const char *steps[][2] = {{"high", "2000"}, {"low", "500"}, {"width", "0"}, {"vocal_cut", "1"}, {"vocal_cut", "0"}};
    for (auto &s : steps) {
        fx.set(s[0], s[1]);
        Audio out = fx.run(in);
        all.insert(all.end(), out.begin(), out.end());
        CHECK(delayed_copy(out, in, 400 * kBlock - 100, 400 * kBlock) || !strcmp(s[1], "1"), "%s=%s lost sync", s[0], s[1]);
        double worst = 0;
        for (int i = 300 * kBlock * 2; i < 400 * kBlock * 2; ++i) worst = std::max(worst, std::fabs((double)out[i] - in[i - kLatency * 2]));
        CHECK(worst < 40, "%s=%s: %.0f LSB away from the delayed input", s[0], s[1], worst);
    }
    /* Skip the seams between runs, where the test signal itself restarts. */
    const size_t run = in.size();
    double jump = 0;
    for (size_t i = 2; i < all.size(); ++i) {
        if (i % run < (size_t)(kLatency + 2) * 2 && i % run >= (size_t)(kLatency - 2) * 2) continue;
        if (i < (size_t)(kLatency + 2) * 2) continue;
        jump = std::max(jump, std::fabs((double)all[i] - all[i - 2]));
    }
    CHECK(jump < natural * 1.1, "click: step of %.0f, the signal itself moves at most %.0f", jump, natural);
}

static void test_tuning() {
    for (int semitones = -12; semitones <= 12; ++semitones) {
        if (!semitones) continue;
        for (double hz : {110.0, 440.0}) {
            Fx fx;
            fx.set("pitch", std::to_string(semitones).c_str());
            Audio out = fx.run(make(1400, [&](int i, int) { return 0.3 * sine(hz, i); }));
            const double target = hz * std::pow(2, semitones / 12.0);
            double best = 0, cents = 0;
            for (int c = -60; c <= 60; ++c) {
                double l = level(out, 0, target * std::pow(2, c / 1200.0));
                if (l > best) best = l, cents = c;
            }
            CHECK(std::fabs(cents) <= 8, "%+d st at %.0f Hz is %.0f cents off", semitones, hz, cents);
            CHECK(std::fabs(db(best / 0.3)) < 1, "%+d st at %.0f Hz: level off by %.1f dB", semitones, hz, db(best / 0.3));
        }
    }
}

static void test_cut_removes_centre_only() {
    Audio in = make(800, [](int i, int ch) {
        double centre = 0.2 * sine(700, i) + 0.2 * sine(60, i);
        return centre + (ch ? 0.2 * sine(1900, i) : 0.2 * sine(1200, i));
    });
    Fx fx;
    fx.set("vocal_cut", "100");
    Audio out = fx.run(in);
    CHECK(db(level(out, 0, 700) / 0.2) < -25, "centred voice band only down %.1f dB", db(level(out, 0, 700) / 0.2));
    CHECK(db(level(out, 0, 60) / 0.2) > -1, "bass lost %.1f dB", db(level(out, 0, 60) / 0.2));
    CHECK(db(level(out, 0, 1200) / 0.2) > -3, "left instrument lost %.1f dB", db(level(out, 0, 1200) / 0.2));
    CHECK(db(level(out, 1, 1900) / 0.2) > -3, "right instrument lost %.1f dB", db(level(out, 1, 1900) / 0.2));

    fx.set("vocal_cut", "50");
    out = fx.run(in);
    const double half = db(level(out, 0, 700) / 0.2);
    CHECK(half < -6 && half > -15, "50%% should be a partial cut, got %.1f dB", half);
}

static void test_cut_never_adds_level() {
    std::mt19937 rng(2);
    /* Mono, so there is no side signal at all: the extreme of the width curve. */
    double noise = 0;
    Audio in = make(300, [&](int i, int ch) {
        if (ch == 0) noise = 0.2 * ((double)(rng() % 2000) / 1000 - 1);
        return 0.4 * sine(300, i) + noise;
    });
    for (const char *width : {"0", "50", "100"}) {
        Fx fx;
        fx.set("vocal_cut", "100");
        fx.set("width", width);
        Audio out = fx.run(in);
        double e_in = 0, e_out = 0;
        for (size_t i = in.size() / 2; i < in.size(); ++i) e_in += (double)in[i] * in[i], e_out += (double)out[i] * out[i];
        CHECK(e_out < e_in, "width %s: output louder than input (%.1f dB)", width, 10 * std::log10(e_out / e_in));
    }
}

static void test_recovers_after_silence() {
    Fx fx;
    fx.set("pitch", "5");
    Audio tone = make(600, [](int i, int) { return 0.3 * sine(440, i); });
    fx.run(tone);
    Audio quiet = fx.run(Audio(tone.size(), 0));
    CHECK(std::all_of(quiet.end() - 2000, quiet.end(), [](int16_t v) { return v == 0; }), "silence in must end in silence out");
    CHECK(std::fabs(db(level(fx.run(tone), 0, 440 * std::pow(2, 5 / 12.0)) / 0.3)) < 1, "no shifted tone after silence");
}

/* Frames at which each tone burst reaches half its level. */
static std::vector<int> onsets(const Audio &a) {
    std::vector<int> at;
    int quiet = kRate;
    for (int i = 0; i < (int)a.size() / 2; ++i) {
        if (std::abs(a[(size_t)i * 2]) < 8000) { ++quiet; continue; }
        if (quiet > kRate / 8) at.push_back(i);
        quiet = 0;
    }
    return at;
}

static double burst(double hz, int frame) { return frame % kRate < kRate / 2 ? 0.5 * sine(hz, frame) : 0; }

static void test_tempo_slows_down_and_keeps_the_pitch() {
    for (int tempo : {-1, -5}) {
        for (int semitones : {0, 3}) {
            const double hz = 440 * std::pow(2, semitones / 12.0);
            Fx tone, beat;
            for (Fx *fx : {&tone, &beat}) {
                fx->set("tempo", std::to_string(tempo).c_str());
                fx->set("pitch", std::to_string(semitones).c_str());
            }
            Audio out = tone.run(make(1400, [](int i, int) { return 0.3 * sine(440, i); }));
            double best = 0, cents = 0;
            for (int c = -60; c <= 60; ++c) {
                double l = level(out, 0, hz * std::pow(2, c / 1200.0));
                if (l > best) best = l, cents = c;
            }
            CHECK(std::fabs(cents) <= 8, "tempo %d, %+d st: %.0f cents off", tempo, semitones, cents);
            CHECK(std::fabs(db(best / 0.3)) < 1, "tempo %d, %+d st: level off by %.1f dB", tempo, semitones, db(best / 0.3));

            std::vector<int> at = onsets(beat.run(make(16 * kRate / kBlock, [](int i, int) { return burst(440, i); })));
            CHECK(at.size() >= 14, "tempo %d, %+d st: found %d of the bursts", tempo, semitones, (int)at.size());
            if (at.size() < 14) continue;
            const double speed = 10.0 * kRate / (at[13] - at[3]);
            CHECK(std::fabs(speed - (1 + tempo / 100.0)) < 0.002, "tempo %d, %+d st: plays at %.4f", tempo, semitones, speed);
        }
    }
}

static void test_tempo_returns_to_live() {
    Audio in = make(3000, [](int i, int ch) { return 0.5 * sine(ch ? 330 : 220, i); });
    Audio slow(in.begin(), in.begin() + 2000 * kBlock * 2), live(in.begin() + 2000 * kBlock * 2, in.end());
    Fx fx;
    fx.set("tempo", "-5");
    Audio out = fx.run(slow);
    fx.set("tempo", "0");
    Audio rest = fx.run(live);
    out.insert(out.end(), rest.begin(), rest.end());
    CHECK(delayed_copy(out, in, 2000 * kBlock + 3 * kLatency, 3000 * kBlock), "tempo 0 must be the plain delay again");
    double jump = 0;
    for (size_t i = (size_t)(kLatency + 2) * 2; i < out.size(); ++i) jump = std::max(jump, std::fabs((double)out[i] - out[i - 2]));
    const double natural = 0.5 * 2 * M_PI * 330 / kRate * 32767;
    CHECK(jump < natural * 1.25, "click: step of %.0f, the signal itself moves at most %.0f", jump, natural);
}

static void test_silence_wins_back_the_lag() {
    /* 20 s of music, 4 s pause, then a new song. */
    const int pause = 20 * kRate, next = 24 * kRate;
    Audio in = make(30 * kRate / kBlock, [&](int i, int) { return i >= pause && i < next ? 0.0 : 0.5 * sine(440, i); });
    Fx fx;
    fx.set("tempo", "-5");
    std::vector<int> at = onsets(fx.run(in));
    CHECK(at.size() == 2, "expected two songs, got %d", (int)at.size());
    if (at.size() != 2) return;
    const double late = (double)(at[1] - next - kLatency) / kRate;
    CHECK(late > -0.03 && late < 0.03, "the next song starts %.3f s late", late);

    /* A short rest is music and must keep its length. */
    Fx rest;
    rest.set("tempo", "-5");
    at = onsets(rest.run(make(12 * kRate / kBlock, [](int i, int) { return i / kRate % 2 ? 0.0 : 0.5 * sine(440, i); })));
    CHECK(at.size() >= 5 && std::fabs((at[4] - at[2]) / (4.0 * kRate / 0.95) - 1) < 0.002, "a rest in the music was shortened");
}

static void test_cut_is_as_deep_while_slowed_down() {
    /* Out of phase between the sides, so that cutting it also turns its phase. */
    Audio in = make(1400, [](int i, int ch) { return 0.3 * std::sin(2 * M_PI * 700 * i / kRate + ch); });
    double left[2];
    for (int slow : {0, 1}) {
        Fx fx;
        fx.set("vocal_cut", "100");
        fx.set("tempo", slow ? "-5" : "0");
        left[slow] = db(level(fx.run(in), 0, 700) / 0.3);
    }
    CHECK(left[0] < -25 && std::fabs(left[1] - left[0]) < 1, "cut by %.1f dB, but %.1f dB when slowed down", left[0], left[1]);
}

static void test_params_and_state() {
    Fx a, b;
    a.set("pitch", "-4.000");
    a.set("vocal_cut", "999");
    a.set("width", "junk");
    a.set("low", "250");
    a.set("tempo", "3");
    CHECK(a.get("tempo") == "0", "tempo must not go above 0");
    a.set("tempo", "-3");
    CHECK(a.get("pitch") == "-4" && a.get("vocal_cut") == "100" && a.get("width") == "80", "clamping or parsing");
    CHECK(a.get("nope") == "<none>", "unknown keys must be refused");
    b.set("state", a.get("state").c_str());
    CHECK(a.get("state") == b.get("state") && b.get("low") == "250" && b.get("tempo") == "-3", "state round trip: %s", b.get("state").c_str());
    char tiny[8];
    CHECK(api->get_param(a.p, "state", tiny, sizeof tiny) == -1, "truncated state must not be reported as valid");
}

int main(int argc, char **argv) {
    void *lib = dlopen(argc > 1 ? argv[1] : "", RTLD_NOW | RTLD_LOCAL);
    if (!lib) return printf("%s\n", dlerror()), 1;
    host_api_v1_t host = {};
    host.api_version = 1;
    host.sample_rate = kRate;
    host.frames_per_block = kBlock;
    api = ((audio_fx_init_v2_fn)dlsym(lib, AUDIO_FX_INIT_V2_SYMBOL))(&host);

    test_off_is_a_pure_delay();
    test_switching_keeps_time_and_does_not_click();
    test_tuning();
    test_cut_removes_centre_only();
    test_cut_never_adds_level();
    test_recovers_after_silence();
    test_tempo_slows_down_and_keeps_the_pitch();
    test_tempo_returns_to_live();
    test_silence_wins_back_the_lag();
    test_cut_is_as_deep_while_slowed_down();
    test_params_and_state();
    CHECK(allocations == 0, "%d allocations on the audio callback", allocations);
    printf(failures ? "%d check(s) failed\n" : "all passed\n", failures);
    return failures != 0;
}
