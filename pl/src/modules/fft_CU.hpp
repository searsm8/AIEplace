#ifndef PL_FFT_CU_HPP
#define PL_FFT_CU_HPP

// fft_CU -- a streaming N-point complex float FFT in PL, N = 2^LOG2N, LOG2N = 8..12 at compile time. Written for the
// Alveo U55C (no AI Engines), where the field solve's FFT must run in DSPs. Meow.
//
// Same convention as the VCK's AIE FFT lane (EXPLAINER_45_aie_fft_interface_20261119.md, pl/test/efield_aie_standin.hpp):
//   X[k] = sum_n x[n] exp(-j 2 pi n k / N)      forward, unnormalized, input and output both in natural order.
// So efield_CU's pre/post can feed it unchanged; only the beat packing differs (one sample a cycle here, two a beat
// on a VCK lane). Frames stream back to back: num_frames * N samples in, num_frames * N out. Meow.
//
// Architecture: radix-2^2 decimation in frequency, single path, LOG2N butterfly stages then one bit-reverse reorder,
// every process II=1 (one complex sample a cycle) in a DATAFLOW chain.
//   Stage s (s = 0 .. LOG2N-1) has span D = N / 2^(s+1). Its input comes in blocks of 2D: a[0..D) then b[0..D).
//   It emits, D samples late, a+b for every k, then a-b for every k (radix-2 DIF butterfly, sums first).
//   Stages pair up (s even, s odd), M = 4D of the odd one. With k < M/4 the position in a quarter and q the quarter:
//     after the even stage: the diff half's second quarter is multiplied by -j  (re, im) -> (im, -re), free
//     after the odd stage:  quarter q is multiplied by W_M^(e k), e = {0, 2, 1, 3}[q]   (a complex multiplier)
//   This is radix-2 DIF with each W_M^k = W_M^(k mod M/4) * (-j)^(k div M/4) split across the pair, so only every
//   second stage needs a real multiplier. An odd LOG2N leaves the last stage (D = 1) alone: plain butterfly.
//   The stages emit X in bit-reversed order; bitrev_reorder puts it in natural order.
//
// Delay buffers: a stage stores a[k] and b[k] as they arrive and computes a-b when it emits it, D samples later
// (a textbook SDF stage stores a-b instead). Storing raw inputs keeps every write off the adder's output, so no
// loop-carried path runs through a float adder and the loop holds II=1 even for D = 1, 2, 4. It costs 2D words a
// stage instead of D: 2(N-1) complex words for the chain. Meow.

#include "modules/fft/fft_twiddles.hpp"

#include <hls_stream.h>

namespace plalgo {
namespace fft {

struct cfloat { float re, im; };

constexpr int LOG2N_MIN = 8, LOG2N_MAX = 12;

template <int BITS>
static int bit_reverse(int value) {
#pragma HLS inline
    int reversed = 0;
    for (int bit = 0; bit < BITS; bit++) {
#pragma HLS unroll
        reversed |= ((value >> bit) & 1) << (BITS - 1 - bit);
    }
    return reversed;
}

// One butterfly stage, span D = 2^(LOG2N-1-S), plus the radix-2^2 rotation that follows it. Iteration i takes input
// sample i (while there is one) and emits output sample i - D (once there is one): D extra iterations drain the last
// frame. Meow.
template <int LOG2N, int S>
static void fft_stage(hls::stream<cfloat>& in, hls::stream<cfloat>& out, int num_frames) {
    constexpr int LOG2D = LOG2N - 1 - S;
    constexpr int D = 1 << LOG2D;
    constexpr bool PAIR_FIRST = (S % 2 == 0) && (S + 1 < LOG2N);   // -j on its output; else a lone last stage
    constexpr bool PAIR_SECOND = (S % 2 == 1) && (D > 1);          // W_M twiddle on its output; trivial when M = 4
    // Clamped only so the type exists for stages that never read it (M = 4, or an even stage's M = 2^(LOG2N+1)). Meow.
    constexpr int LOG2M = LOG2D + 2;
    typedef TwiddleRom<(LOG2M < TWIDDLE_LOG2M_MIN ? TWIDDLE_LOG2M_MIN : LOG2M > TWIDDLE_LOG2M_MAX ? TWIDDLE_LOG2M_MAX : LOG2M)> Rom;

    // a[k] and b[k] of the block being emitted. LUTRAM or BRAM by D: HLS picks. Meow.
    static cfloat a_delay_RAM[D];
    static cfloat b_delay_RAM[D];

    const int num_inputs = num_frames << LOG2N;
    // One sample in and one out a cycle; the delay buffers are written only with raw input, so II=1 holds (header). Meow.
    stage_samples:
    for (int i = 0; i < num_inputs + D; i++) {
#pragma HLS pipeline II=1
#pragma HLS loop_tripcount min=4096 max=4198400
        const bool have_input = i < num_inputs;
        const bool b_phase = (i & D) != 0;
        const int k = i & (D - 1);
        const cfloat x = have_input ? in.read() : cfloat{0.0f, 0.0f};

        const cfloat a = a_delay_RAM[k];
        const cfloat b = b_phase ? x : b_delay_RAM[k];
        // b phase: emit a+b of the current block. a phase: emit a-b of the previous block (2 fadd, sign folded in). Meow.
        cfloat y;
        y.re = b_phase ? a.re + b.re : a.re - b.re;
        y.im = b_phase ? a.im + b.im : a.im - b.im;
        if (b_phase) b_delay_RAM[k] = x;
        else if (have_input) a_delay_RAM[k] = x;

        if (i >= D) {
            const int o = i - D;   // index of y in the output stream
            if (PAIR_FIRST) {
                const bool diff_second_quarter = (o & D) && (o & (D >> 1));
                if (diff_second_quarter) y = cfloat{y.im, -y.re};
            }
            if (PAIR_SECOND) {
                const int quarter = (o >> LOG2D) & 3;
                const int exponent = (quarter == 1) ? 2 : (quarter == 2) ? 1 : quarter;
                const int index = exponent * (o & (D - 1));
                const float w_re = Rom::re(index), w_im = Rom::im(index);
                // Complex multiply by W_M^index: 4 fmul + 2 fadd. Meow.
                y = cfloat{y.re * w_re - y.im * w_im, y.re * w_im + y.im * w_re};
            }
            out.write(y);
        }
    }
}

// Bit-reversed -> natural order, in ONE N-word buffer: each cycle reads a word and writes the new sample in its
// place. Even frames address it in natural order and odd frames bit-reversed, so frame f's reads walk exactly the
// order frame f-1 wrote in (the textbook ping-pong needs 2N words). N extra iterations drain the last frame. Meow.
template <int LOG2N>
static void bitrev_reorder(hls::stream<cfloat>& in, hls::stream<cfloat>& out, int num_frames) {
    constexpr int N = 1 << LOG2N;
    static cfloat reorder_RAM[N];   // N complex words: BRAM at N >= 1024. Meow.

    reorder_samples:
    for (int t = 0; t < (num_frames + 1) << LOG2N; t++) {
#pragma HLS pipeline II=1
#pragma HLS loop_tripcount min=8192 max=4198400
#pragma HLS dependence variable=reorder_RAM type=inter false
        const int frame = t >> LOG2N, j = t & (N - 1);
        const int address = (frame & 1) ? bit_reverse<LOG2N>(j) : j;
        if (frame >= 1) out.write(reorder_RAM[address]);
        if (frame < num_frames) reorder_RAM[address] = in.read();
    }
}

// The stage chain as a compile-time recursion over the stages still to go, inlined so the DATAFLOW region sees a flat
// list of processes. Meow.
template <int LOG2N, int STAGES_LEFT>
struct StageChain {
    static void run(hls::stream<cfloat>& in, hls::stream<cfloat>& out, int num_frames) {
#pragma HLS inline
        hls::stream<cfloat> between("between_stages");
        fft_stage<LOG2N, LOG2N - STAGES_LEFT>(in, between, num_frames);
        StageChain<LOG2N, STAGES_LEFT - 1>::run(between, out, num_frames);
    }
};
template <int LOG2N>
struct StageChain<LOG2N, 1> {
    static void run(hls::stream<cfloat>& in, hls::stream<cfloat>& out, int num_frames) {
#pragma HLS inline
        fft_stage<LOG2N, LOG2N - 1>(in, out, num_frames);
    }
};

// num_frames frames of N = 2^LOG2N samples in, their FFTs out, both natural order. Latency about 2N cycles plus the
// pipeline depth; throughput one sample a cycle across frames. Meow.
template <int LOG2N>
void fft_CU(hls::stream<cfloat>& in, hls::stream<cfloat>& out, int num_frames) {
    static_assert(LOG2N >= LOG2N_MIN && LOG2N <= LOG2N_MAX, "fft_CU is built and verified for N = 2^8 .. 2^12");
#pragma HLS dataflow
    hls::stream<cfloat> bit_reversed("bit_reversed");
    StageChain<LOG2N, LOG2N>::run(in, bit_reversed, num_frames);
    bitrev_reorder<LOG2N>(bit_reversed, out, num_frames);
}

} // namespace fft
} // namespace plalgo

#endif
