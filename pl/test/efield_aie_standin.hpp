#ifndef PL_TEST_EFIELD_AIE_STANDIN_HPP
#define PL_TEST_EFIELD_AIE_STANDIN_HPP

// The AIE FFT pool in software, for efield_CU's offline checks (pl/test/efield_CU_test.cpp, host/sw_flat's
// efield_check.cpp). Each lane: every whole frame waiting on the to-AIE stream -> a forward, unnormalized,
// natural-order 1024-point FFT (EXPLAINER_45_aie_fft_interface_20261119.md) -> the from-AIE stream. In double
// (the PL's own error) or in float (roughly what a cfloat AIE adds; DSPLib's radix and twiddles differ, so not its
// exact error). It also checks the stream protocol: TKEEP all ones, TLAST 0, and counts frames per lane. Meow.

#include "modules/efield_CU.hpp"

#include <cmath>
#include <complex>
#include <cstdio>
#include <vector>

namespace efield_test {

using plalgo::efield::FftBeat;
using plalgo::efield::GRID;
using plalgo::efield::LANES;
using plalgo::efield::BEATS_PER_FRAME;

template <class T>
void fft_forward(std::vector<std::complex<T>>& a) {
    const int n = (int)a.size();
    for (int i = 1, j = 0; i < n; i++) {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (int len = 2; len <= n; len <<= 1)
        for (int i = 0; i < n; i += len)
            for (int k = 0; k < len / 2; k++) {
                const double angle = -2 * M_PI * k / len;
                const std::complex<T> w((T)std::cos(angle), (T)std::sin(angle));
                const std::complex<T> u = a[i + k], v = a[i + k + len / 2] * w;
                a[i + k] = u + v;
                a[i + k + len / 2] = u - v;
            }
}

struct AieStandin {
    hls::stream<FftBeat> to[LANES], from[LANES];
    bool in_double = true;
    long frames[LANES] = {};
    long protocol_errors = 0;

    void transform_waiting() {
        for (int lane = 0; lane < LANES; lane++)
            while ((int)to[lane].size() >= BEATS_PER_FRAME) {
                std::vector<std::complex<double>> zd(GRID);
                std::vector<std::complex<float>> zf(GRID);
                for (int b = 0; b < BEATS_PER_FRAME; b++) {
                    const FftBeat beat = to[lane].read();
                    if (beat.keep != (ap_uint<16>)0xFFFF || beat.last != 0) protocol_errors++;
                    for (int h = 0; h < 2; h++) {
                        const float re = plalgo::efield::bits_float(beat.data.range(64 * h + 31, 64 * h));
                        const float im = plalgo::efield::bits_float(beat.data.range(64 * h + 63, 64 * h + 32));
                        zd[2 * b + h] = {re, im};
                        zf[2 * b + h] = {re, im};
                    }
                }
                if (in_double) fft_forward(zd);
                else { fft_forward(zf); for (int k = 0; k < GRID; k++) zd[k] = {zf[k].real(), zf[k].imag()}; }
                for (int b = 0; b < BEATS_PER_FRAME; b++) {
                    FftBeat beat;
                    for (int h = 0; h < 2; h++) {
                        beat.data.range(64 * h + 31, 64 * h) = plalgo::efield::float_bits((float)zd[2 * b + h].real());
                        beat.data.range(64 * h + 63, 64 * h + 32) = plalgo::efield::float_bits((float)zd[2 * b + h].imag());
                    }
                    beat.keep = -1;
                    beat.last = 0;
                    from[lane].write(beat);
                }
                frames[lane]++;
            }
    }

    // Leftover beats on any stream after a run: a frame the CU did not finish sending or did not read back.
    long leftover_beats() {
        long beats = 0;
        for (int lane = 0; lane < LANES; lane++) beats += (long)to[lane].size() + (long)from[lane].size();
        return beats;
    }
};

inline AieStandin* active_standin = nullptr;
inline void run_active_standin() { active_standin->transform_waiting(); }

// efield_CU on field_DDR (4 regions, RHO filled by the caller) with `standin` as the AIE. Meow.
inline void run_efield(std::vector<pinrec::SlotBeat>& field_DDR, float forward_scale, AieStandin& standin) {
    active_standin = &standin;
    plalgo::efield::aie_standin = run_active_standin;
    auto& s = standin;
    plalgo::efield_CU(field_DDR.data(), field_DDR.data(), field_DDR.data(), field_DDR.data(), forward_scale,
                      s.to[0], s.to[1], s.to[2], s.to[3], s.to[4], s.to[5], s.to[6], s.to[7],
                      s.from[0], s.from[1], s.from[2], s.from[3], s.from[4], s.from[5], s.from[6], s.from[7]);
    plalgo::efield::aie_standin = nullptr;
}

// sqrt(sum (got - want)^2 / sum want^2) over a whole matrix region of field_DDR, a tiled region (EX, EY: every one
// efield_CU writes) against a column-order want. Meow.
inline double rel_rms(const std::vector<pinrec::SlotBeat>& field_DDR, int region, const std::vector<float>& want) {
    std::vector<float> got(want.size());
    fieldtile::from_tiles(&field_DDR[(size_t)region * plalgo::efield::MATRIX_BEATS].v[0], got.data(), plalgo::efield::GRID);
    double err = 0, ref = 0;
    for (size_t i = 0; i < want.size(); i++) {
        const double d = (double)got[i] - want[i];
        err += d * d;
        ref += (double)want[i] * want[i];
    }
    return std::sqrt(err / ref);
}

} // namespace efield_test

#endif
