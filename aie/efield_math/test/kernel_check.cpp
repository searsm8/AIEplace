// kernel_check -- the AIE field-math kernels (spectral_scale, dct_pre, dct_post) in simulation against their C++
// model (pl/test/efield_aie_model.hpp), with the FFT taken out (efield_math_graph.cpp built -DEFIELD_MATH_NO_FFT):
// no FFT rounding sits between, so the verdict is bit for bit.
//
//   kernel_check gen   <dir>    writes <dir>/data/in0.txt: FRAMES frames, every transform x scale the six passes
//                                use, rows u = 0, 1, 511, 1023 and random, random lines of mixed sign and magnitude
//   kernel_check check <dir> <out.txt>   the simulator's out0.txt vs the model: exit 0 only if every word matches
//                                        (a zero whose sign differs counts as a match, reported apart)
// FRAMES must equal the graph's -DFRAMES (run_kernel_check.sh passes both). Meow.

#include "efield_aie_model.hpp"

#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#ifndef FRAMES
#define FRAMES 16
#endif

using namespace fieldframe;

namespace {

// Frame f: the six passes' (transform, scale) pairs in turn, then repeats with other rows. Meow.
std::vector<uint32_t> make_frames() {
    const int modes[6][2] = {{TF_DCT, SCALE_NONE}, {TF_DCT, SCALE_NONE}, {TF_IDCT, SCALE_X},
                             {TF_IDXST, SCALE_NONE}, {TF_IDXST, SCALE_Y}, {TF_IDCT, SCALE_NONE}};
    const int rows[] = {0, 1, 511, 1023, 77, 900};
    std::mt19937 rng(45);
    std::normal_distribution<float> normal(0.0f, 1.0f);
    std::uniform_int_distribution<int> exponent(-6, 6);
    const float forward_scale = 1.0f / ((float)POINTS * POINTS);
    std::vector<uint32_t> words((size_t)FRAMES * FRAME_WORDS);
    for (int f = 0; f < FRAMES; f++) {
        uint32_t* frame = &words[(size_t)f * FRAME_WORDS];
        for (int v = 0; v < POINTS; v++) frame[v] = efield_aie_model::float_word(std::ldexp(normal(rng), exponent(rng)));
        const int* mode = modes[f % 6];
        frame[MODE_WORD] = mode_word(mode[0], mode[1], rows[(f / 6 + f) % 6]);
        frame[SCALE_WORD] = efield_aie_model::float_word(mode[1] == SCALE_NONE ? 1.0f : forward_scale);
    }
    return words;
}

// The 32-bit words of a PLIO text file, skipping the simulator's time stamps and TLAST markers. Meow.
std::vector<uint32_t> read_words(const char* path) {
    std::ifstream in(path);
    std::vector<uint32_t> words;
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == 'T') continue;
        std::istringstream fields(line);
        long long value;
        while (fields >> value) words.push_back((uint32_t)value);
    }
    return words;
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 3) { std::fprintf(stderr, "usage: kernel_check gen <dir> | check <dir> <out.txt>\n"); return 2; }
    const std::vector<uint32_t> frames = make_frames();
    if (!std::strcmp(argv[1], "gen")) {
        const std::string path = std::string(argv[2]) + "/data/in0.txt";
        FILE* out = std::fopen(path.c_str(), "w");
        if (!out) { std::perror(path.c_str()); return 1; }
        for (size_t i = 0; i < frames.size(); i += 2) std::fprintf(out, "%d %d\n", (int32_t)frames[i], (int32_t)frames[i + 1]);
        std::fclose(out);
        std::printf("wrote %d frames to %s\n", FRAMES, path.c_str());
        return 0;
    }
    if (argc < 4) return 2;
    const std::vector<uint32_t> got = read_words(argv[3]);
    long mismatches = 0, zero_sign_only = 0;
    int first_bad_frame = -1;
    for (int f = 0; f < FRAMES; f++) {
        const uint32_t* frame = &frames[(size_t)f * FRAME_WORDS];
        float line[POINTS], want[POINTS];
        efield_aie_model::cfloat_t spectrum[POINTS];
        efield_aie_model::scale_line(frame, line);
        efield_aie_model::pre(line, frame[MODE_WORD], spectrum);
        efield_aie_model::post(spectrum, frame[MODE_WORD], want);
        for (int k = 0; k < POINTS; k++) {
            const size_t i = (size_t)f * POINTS + k;
            const uint32_t want_bits = efield_aie_model::float_word(want[k]);
            // The AIE returns +0 where x86 gives -0 (observed 2026-12-01 on a scaled line's v = 0 point): the same
            // value, so counted apart and allowed. Meow.
            if (i < got.size() && got[i] != want_bits && ((got[i] | want_bits) & 0x7FFFFFFFu) == 0) { zero_sign_only++; continue; }
            if (i >= got.size() || got[i] != want_bits) {
                if (first_bad_frame < 0) {
                    first_bad_frame = f;
                    std::printf("first mismatch: frame %d (mode %u) point %d: got %08x want %08x (%g)\n", f,
                                frame[MODE_WORD], k, i < got.size() ? got[i] : 0u, efield_aie_model::float_word(want[k]),
                                want[k]);
                }
                mismatches++;
            }
        }
    }
    const bool ok = mismatches == 0 && got.size() == (size_t)FRAMES * POINTS;
    std::printf("%s kernel_check: %d frames, %zu words read (want %d), %ld mismatched words, %ld differing only in a "
                "zero's sign\n", ok ? "PASS" : "FAIL", FRAMES, got.size(), FRAMES * POINTS, mismatches, zero_sign_only);
    return ok ? 0 : 1;
}
