/*
 * Runs raw audio through the built module the way Schwung's chain does.
 *
 *   render <module.so> [key=value ...] < in.s16 > out.s16
 *
 * Audio is stereo interleaved s16le at 44.1 kHz. "@SECONDS" makes the settings
 * after it apply from that point on. Block timings go to stderr.
 */
#include <dlfcn.h>
#include <time.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

extern "C" {
#include "schwung/audio_fx_api_v2.h"
}

static double now_us() {
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e6 + t.tv_nsec * 1e-3;
}

int main(int argc, char **argv) {
    if (argc < 2) return fprintf(stderr, "usage: render <module.so> [key=value | @seconds ...]\n"), 2;
    void *lib = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!lib) return fprintf(stderr, "%s\n", dlerror()), 1;
    auto init = (audio_fx_init_v2_fn)dlsym(lib, AUDIO_FX_INIT_V2_SYMBOL);
    host_api_v1_t host = {};
    host.api_version = 1;
    host.sample_rate = MOVE_SAMPLE_RATE;
    host.frames_per_block = MOVE_FRAMES_PER_BLOCK;
    audio_fx_api_v2_t *api = init(&host);
    void *fx = api->create_instance(".", nullptr);

    std::vector<double> times;
    int16_t block[MOVE_FRAMES_PER_BLOCK * 2];
    long frame = 0;
    int arg = 2;
    double at = 0;
    size_t got;
    while ((got = fread(block, 4, MOVE_FRAMES_PER_BLOCK, stdin)) > 0) {
        std::fill(block + got * 2, block + MOVE_FRAMES_PER_BLOCK * 2, 0);
        while (arg < argc) {
            std::string a = argv[arg];
            if (a[0] == '@') at = atof(a.c_str() + 1);
            else if (frame < at * MOVE_SAMPLE_RATE) break;
            else api->set_param(fx, a.substr(0, a.find('=')).c_str(), a.substr(a.find('=') + 1).c_str());
            ++arg;
        }
        double t = now_us();
        api->process_block(fx, block, MOVE_FRAMES_PER_BLOCK);
        times.push_back(now_us() - t);
        fwrite(block, 4, got, stdout);
        frame += (long)got;
    }
    api->destroy_instance(fx);

    double sum = 0;
    for (double t : times) sum += t;
    std::sort(times.begin(), times.end());
    if (!times.empty()) {
        fprintf(stderr, "us per block: mean %.1f  p99 %.1f  max %.1f\n", sum / times.size(),
                times[times.size() * 99 / 100], times.back());
    }
    return 0;
}
