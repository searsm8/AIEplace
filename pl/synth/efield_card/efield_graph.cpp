// efield_graph.cpp -- the AIE side of efield_CU on the card (#45): 8 lanes, each a forward, unnormalized,
// natural-order 1024-point cfloat FFT (EXPLAINER_45_aie_fft_interface_20261119.md). The lane is Geert's
// (origin/geert a36dce8, vck5000/aie/src/v2/src/DensityGraph.h, card-verified 2026-11-21 at 96 lanes): DSPLib
// fft_ifft_dit_1ch, cascade 3, a 2x2 tile area per lane. Changed from his: 8 lanes, and 128-bit PLIO (two cfloat a
// beat, efield::FftBeat) instead of 64-bit. The graph free-runs from load; XRT 2.18 refuses graph control. Meow.

#include <adf.h>
#include "fft_ifft_dit_1ch_graph.hpp"

#include <string>

namespace dsplib = xf::dsp::aie;

constexpr int EFIELD_LANES = 8;
constexpr int FFT_POINTS = 1024;
constexpr int FFT_CASCADE = 3;

class FftLane : public adf::graph {
public:
    adf::port<input> in;
    adf::port<output> out;
    dsplib::fft::dit_1ch::fft_ifft_dit_1ch_graph<cfloat, cfloat, FFT_POINTS, 1, 0, FFT_CASCADE, 0> fft;

    FftLane() {
        adf::kernel* kernels = fft.getKernels();
        for (int i = 0; i < FFT_CASCADE; i++) adf::runtime<ratio>(kernels[i]) = 1.0;
        adf::connect<adf::stream>(in, fft.in[0]);
        adf::connect<adf::stream>(fft.out[0], out);
    }

    void place(int col, int row) {
        adf::location<adf::graph>(*this) = adf::area_group({{adf::aie_tile, col, row, col + 1, row + 1},
                                                            {adf::shim_tile, 0, 0, 49, 0}});
    }
};

class EfieldGraph : public adf::graph {
public:
    adf::input_plio fft_in[EFIELD_LANES];
    adf::output_plio fft_out[EFIELD_LANES];
    FftLane lane[EFIELD_LANES];

    EfieldGraph() {
        for (int i = 0; i < EFIELD_LANES; i++) {
            lane[i].place((i / 4) * 2, (i % 4) * 2);
            fft_in[i] = adf::input_plio::create("fft_in" + std::to_string(i), adf::plio_128_bits, "data/in.txt");
            fft_out[i] = adf::output_plio::create("fft_out" + std::to_string(i), adf::plio_128_bits,
                                                  "data/out" + std::to_string(i) + ".txt");
            adf::connect<adf::stream>(fft_in[i].out[0], lane[i].in);
            adf::connect<adf::stream>(lane[i].out, fft_out[i].in[0]);
        }
    }
};

EfieldGraph efield;

#if defined(__AIESIM__) || defined(__X86SIM__)
int main() {
    efield.init();
    efield.run(1);
    efield.wait();
    efield.end();
    return 0;
}
#endif
