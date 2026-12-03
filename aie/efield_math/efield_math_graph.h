#ifndef AIE_EFIELD_MATH_GRAPH_H
#define AIE_EFIELD_MATH_GRAPH_H

// efield_math_graph.h -- the AIE side of efield_aie_CU (#45): LANES lanes, each one line a frame through
//   spectral_scale x 4 -> dct_pre -> FFT -> dct_post      (kernels.h; frame format pl/src/format/field_frame.hpp)
// The FFT is efield_card's lane (Geert's, card-verified): DSPLib fft_ifft_dit_1ch, forward, unnormalized, 1024-point
// cfloat, cascade 3. The scaling is four tiles in series, a quarter line each (spectral_scale.cc says why). A lane is
// 9 tiles in a 3 x 3 area; 8 lanes fill columns 0-11, rows 0-5. PLIOs are 64-bit (two floats a beat), one in and one
// out a lane, as many as efield_card's 128-bit ones. The graph free-runs from load on
// the card (XRT 2.18 refuses graph control); in simulation main() runs it FRAMES frames.
//
// Build-time switches (-D):
//   EFIELD_MATH_LANES=n   lanes (default 8)
//   EFIELD_MATH_NO_FFT    dct_pre feeds dct_post directly: the kernel check (test/kernel_check.cpp) then has an
//                         exact golden, since no FFT rounding sits between
//   FRAMES=n              frames per lane per simulation run (default 128 = one pass)
// Meow.

#include <adf.h>
#include "kernels.h"
#include "format/field_frame.hpp"
#ifndef EFIELD_MATH_NO_FFT
#include "fft_ifft_dit_1ch_graph.hpp"
#endif

#include <string>

#ifndef EFIELD_MATH_LANES
#define EFIELD_MATH_LANES 8
#endif
#ifndef FRAMES
#define FRAMES 128
#endif

constexpr int FRAME_BYTES    = fieldframe::FRAME_WORDS * 4;
constexpr int SPECTRUM_BYTES = fieldframe::POINTS * 8;   // cfloat
constexpr int LINE_BYTES     = fieldframe::POINTS * 4;
constexpr int FFT_CASCADE    = 3;
// The lanes and their PLIOs stay in columns 0-11; the WA gradient graph (aie/wa_group) takes 12-49. Meow.
constexpr int FIELD_LAST_COLUMN = 11;

class FieldMathLane : public adf::graph {
public:
    adf::port<input> in;
    adf::port<output> out;
    adf::kernel scale[SCALE_PARTS], pre, post;
#ifndef EFIELD_MATH_NO_FFT
    xf::dsp::aie::fft::dit_1ch::fft_ifft_dit_1ch_graph<cfloat, cfloat, fieldframe::POINTS, 1, 0, FFT_CASCADE, 0> fft;
#endif

    FieldMathLane() {
        scale[0] = adf::kernel::create(spectral_scale<0>);
        scale[1] = adf::kernel::create(spectral_scale<1>);
        scale[2] = adf::kernel::create(spectral_scale<2>);
        scale[3] = adf::kernel::create(spectral_scale<3>);
        static_assert(SCALE_PARTS == 4, "one create a part");
        pre = adf::kernel::create(dct_pre);
        post = adf::kernel::create(dct_post);
        for (adf::kernel& k : scale) adf::source(k) = "spectral_scale.cc";
        adf::source(pre) = "dct_pre.cc";
        adf::source(post) = "dct_post.cc";
        for (adf::kernel& k : scale) adf::runtime<ratio>(k) = 0.9;
        adf::runtime<ratio>(pre) = 0.9;
        adf::runtime<ratio>(post) = 0.9;

        adf::connect<adf::window<FRAME_BYTES>>(in, scale[0].in[0]);
        for (int part = 1; part < SCALE_PARTS; part++)
            adf::connect<adf::window<FRAME_BYTES>>(scale[part - 1].out[0], scale[part].in[0]);
        adf::connect<adf::window<FRAME_BYTES>>(scale[SCALE_PARTS - 1].out[0], pre.in[0]);
#ifdef EFIELD_MATH_NO_FFT
        adf::connect<adf::window<SPECTRUM_BYTES>>(pre.out[0], post.in[0]);
#else
        adf::kernel* fft_kernels = fft.getKernels();
        for (int i = 0; i < FFT_CASCADE; i++) adf::runtime<ratio>(fft_kernels[i]) = 1.0;
        adf::connect<adf::window<SPECTRUM_BYTES>>(pre.out[0], fft.in[0]);
        adf::connect<adf::window<SPECTRUM_BYTES>>(fft.out[0], post.in[0]);
#endif
        // One mode word a frame. dct_pre runs ahead of dct_post by the frames inside the FFT; the FIFO lets it. Meow.
        adf::connect<adf::stream> mode_net(pre.out[1], post.in[1]);
        adf::fifo_depth(mode_net) = 32;
        adf::connect<adf::window<LINE_BYTES>>(post.out[0], out);
    }

    void place(int col, int row) {
        adf::location<adf::graph>(*this) = adf::area_group({{adf::aie_tile, col, row, col + 2, row + 2},
                                                            {adf::shim_tile, 0, 0, FIELD_LAST_COLUMN, 0}});
    }
};

class EfieldMathGraph : public adf::graph {
public:
    adf::input_plio field_in[EFIELD_MATH_LANES];
    adf::output_plio field_out[EFIELD_MATH_LANES];
    FieldMathLane lane[EFIELD_MATH_LANES];

    EfieldMathGraph() {
        for (int i = 0; i < EFIELD_MATH_LANES; i++) {
            lane[i].place((i / 2) * 3, (i % 2) * 3);
            field_in[i] = adf::input_plio::create("field_in" + std::to_string(i), adf::plio_64_bits,
                                                  "data/in" + std::to_string(i) + ".txt");
            field_out[i] = adf::output_plio::create("field_out" + std::to_string(i), adf::plio_64_bits,
                                                    "data/out" + std::to_string(i) + ".txt");
            adf::connect<>(field_in[i].out[0], lane[i].in);
            adf::connect<>(lane[i].out, field_out[i].in[0]);
        }
    }
};

#endif // AIE_EFIELD_MATH_GRAPH_H
