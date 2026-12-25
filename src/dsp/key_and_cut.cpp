/*
 * Key & Cut - Schwung audio FX (API v2).
 *
 * All entry points except create/destroy run on the audio callback: no
 * allocation, locking, file access or logging in any of them.
 */
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "engine.h"

extern "C" {
#include "schwung/audio_fx_api_v2.h"
}

namespace {

struct ParamSpec {
    const char *key;
    float min, max, def;
};

enum Param { PITCH, CUT, WIDTH, LOW, HIGH, TEMPO, PARAM_COUNT };

/* Ranges and defaults must match module.json. Tempo's unit there is "% " with a
 * space: Schwung shows and speaks a plain "%" times 100 when the maximum is <= 1. */
const ParamSpec kParams[PARAM_COUNT] = {
    {"pitch", -12, 12, 0},
    {"vocal_cut", 0, 100, 0},
    {"width", 0, 100, 80},
    {"low", 60, 500, 200},
    {"high", 2000, 16000, 9000},
    {"tempo", -5, 0, 0},
};

struct Instance {
    keycut::Engine engine;
    int values[PARAM_COUNT];

    explicit Instance(float sample_rate) : engine(sample_rate) {
        for (int p = 0; p < PARAM_COUNT; ++p) values[p] = (int)kParams[p].def;
        for (int p = 0; p < PARAM_COUNT; ++p) apply(p);
    }

    void set(int p, float v) {
        const int value = (int)std::lrintf(std::min(kParams[p].max, std::max(kParams[p].min, v)));
        if (value == values[p]) return;
        values[p] = value;
        apply(p);
    }

    void apply(int p) {
        switch (p) {
            case PITCH: engine.set_semitones(values[PITCH]); break;
            case CUT: engine.set_cut((float)values[CUT] * 0.01f); break;
            case WIDTH: engine.set_width((float)values[WIDTH] * 0.01f); break;
            case TEMPO: engine.set_tempo((float)values[TEMPO] * 0.01f); break;
            default: engine.set_range((float)values[LOW], (float)values[HIGH]); break;
        }
    }
};

float g_sample_rate = 44100.0f;

int find_param(const char *key) {
    for (int p = 0; p < PARAM_COUNT; ++p) {
        if (std::strcmp(key, kParams[p].key) == 0) return p;
    }
    return -1;
}

bool parse(const char *text, float *out) {
    char *end = nullptr;
    *out = std::strtof(text, &end);
    return end != text;
}

void *create_instance(const char *, const char *) {
    return new Instance(g_sample_rate);
}

void destroy_instance(void *instance) {
    delete static_cast<Instance *>(instance);
}

void process_block(void *instance, int16_t *audio, int frames) {
    if (instance && audio) static_cast<Instance *>(instance)->engine.process(audio, frames);
}

void set_param(void *instance, const char *key, const char *val) {
    if (!instance || !key || !val) return;
    Instance &inst = *static_cast<Instance *>(instance);
    float v;

    if (std::strcmp(key, "state") == 0) {
        for (int p = 0; p < PARAM_COUNT; ++p) {
            char quoted[24];
            std::snprintf(quoted, sizeof quoted, "\"%s\":", kParams[p].key);
            const char *at = std::strstr(val, quoted);
            if (at && parse(at + std::strlen(quoted), &v)) inst.set(p, v);
        }
        return;
    }

    const int p = find_param(key);
    if (p >= 0 && parse(val, &v)) inst.set(p, v);
}

int get_param(void *instance, const char *key, char *buf, int buf_len) {
    if (!instance || !key || !buf || buf_len <= 0) return -1;
    const Instance &inst = *static_cast<Instance *>(instance);

    int written = -1;
    if (std::strcmp(key, "state") == 0) {
        const int *v = inst.values;
        written = std::snprintf(buf, buf_len,
                                "{\"pitch\":%d,\"vocal_cut\":%d,\"width\":%d,\"low\":%d,\"high\":%d,\"tempo\":%d}",
                                v[PITCH], v[CUT], v[WIDTH], v[LOW], v[HIGH], v[TEMPO]);
    } else if (std::strcmp(key, "name") == 0) {
        written = std::snprintf(buf, buf_len, "Key & Cut");
    } else {
        const int p = find_param(key);
        if (p >= 0) written = std::snprintf(buf, buf_len, "%d", inst.values[p]);
    }
    return written < buf_len ? written : -1;
}

audio_fx_api_v2_t g_api = {
    AUDIO_FX_API_VERSION_2, create_instance, destroy_instance, process_block, set_param, get_param, nullptr,
};

}  // namespace

extern "C" __attribute__((visibility("default"))) audio_fx_api_v2_t *move_audio_fx_init_v2(const host_api_v1_t *host) {
    if (host && host->sample_rate > 0) g_sample_rate = (float)host->sample_rate;
    return &g_api;
}
