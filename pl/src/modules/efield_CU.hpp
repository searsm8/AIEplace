#ifndef PL_EFIELD_CU_HPP
#define PL_EFIELD_CU_HPP

// efield_CU -- the electric field (Ex, Ey) from the bin density rho: sw_flat's Placer::field_solve
// (host/sw_flat/placer/density.cpp), with each 1024-point FFT done by the AI Engine and everything else here.
// The AIE contract (beat packing, lanes, frame order) is EXPLAINER_45_aie_fft_interface_20261119.md. Meow.
//
// Six passes over 1024 x 1024 float matrices; one pass = a 1D transform of every row, written transposed:
//   pass 1  rho        DCT    -> S          pass 2  S          DCT    -> A   (A = a_uv, the 2D DCT, unscaled)
//   pass 3  scale_x(A) IDCT   -> S          pass 4  S          IDXST  -> Ex
//   pass 5  scale_y(A) IDXST  -> S          pass 6  S          IDCT   -> Ey
// scale_x(A)[u][v] = (A * forward_scale * w_u) / (w_u^2 + w_v^2), scale_y with w_v, 0 at u = v = 0: field_solve's
// compute_eField_DCT, applied as passes 3 and 5 LOAD the rows of A, so A is written once and never scaled in DDR.
// forward_scale = 1/N^2 is dct_normalize's 1/N on each forward DCT: a power of two, so moving it from the
// transforms to here changes no rounding, and the scaling then rounds exactly as the golden's.
// Meow.
//
// The four matrices share one DDR buffer, field_DDR (16 MB), at fixed regions: RHO (in, bin_density_CU's rho_DDR
// layout: [col][row], 16 rows a beat), SCRATCH, EX and EY (out, density_force_CU's field layout). A sits in EY from
// pass 2 to pass 5; pass 6 overwrites it. The kernel reads through field_rd and writes through field_wr: two m_axi
// ports on the same buffer, so one pass datapath serves all six passes with only offsets changing. Meow.
//
// One pass, per band of BAND = 32 rows (32 bands), a DATAFLOW of four processes (the legacy dct_transpose_pass,
// vck5000/bring_up/dct_fft_aie, kept where it was verified: fused corner-turn, twiddle ROM, 8 lanes beat-interleaved):
//   load_band   DDR -> rows_BRAM, 16 floats a cycle, scaling on passes 3 and 5           2,048 cycles
//   send_band   rows_BRAM -> 8 AIE lanes, the pre-processing, one beat per lane a cycle   2,048 cycles
//   recv_band   8 AIE lanes -> band_BRAM, the post-processing, one beat per lane a cycle  2,048 cycles
//   write_band  band_BRAM -> DDR transposed, one 16-float beat a cycle                    2,048 cycles
// What changed from the legacy pass: send and recv are separate processes (legacy sent 8 frames and only then read
// them back, so the AIE idled half the time); the row buffer holds a band, not one batch of 8 rows; the ROMs are
// generated constants (efield/efield_tables.hpp), not cosf/sinf cores; the forward DCT's 1/N moved into the spectral
// scaling; the spectral scaling is new (legacy had it as a separate MODE_SPECTRAL pass over DDR); the transposed write
// is one 512-bit beat a cycle instead of 32 scalar floats; DDR is pinrec::SlotBeat like bin_density_CU / density_force_CU.
// Meow.

#include "format/pin_record.hpp"
#include "modules/efield/efield_tables.hpp"

#include <ap_axi_sdata.h>
#include <ap_int.h>
#include <hls_stream.h>
#include <cstdint>

namespace plalgo {
namespace efield {

constexpr int GRID            = EFIELD_GRID;                  // 1024 bins a side, every design (Mark, 2026-11-19)
constexpr int LANES           = 8;                            // AIE FFT lanes
constexpr int BAND            = 32;                           // rows per corner-turn band
constexpr int NUM_BANDS       = GRID / BAND;                  // 32
constexpr int FRAMES_PER_LANE = BAND / LANES;                 // 4 frames per lane per band
constexpr int BEATS_PER_FRAME = GRID / 2;                     // 512 beats of 2 cfloat
constexpr int WORDS_PER_ROW   = GRID / pinrec::LANES;         // 64 DDR beats of 16 floats
constexpr int PAIR_BANKS      = pinrec::LANES / 2;            // 8: a DDR beat is 8 float pairs, one per bank
constexpr int LANE_ROW_WORDS  = FRAMES_PER_LANE * WORDS_PER_ROW;   // 256 words per pair bank per lane
constexpr int MATRIX_BEATS    = GRID * GRID / pinrec::LANES;  // 65,536 beats = 4 MB
constexpr int NUM_PASSES      = 6;

enum Region    { RHO = 0, SCRATCH = 1, EX = 2, EY = 3, NUM_REGIONS = 4 };   // matrices in field_DDR
enum Transform { TF_DCT = 0, TF_IDCT = 1, TF_IDXST = 2 };
enum Scale     { SCALE_NONE = 0, SCALE_X = 1, SCALE_Y = 2 };

typedef qdma_axis<128, 0, 0, 0> FftBeat;   // one PLIO beat: | re[2b] | im[2b] | re[2b+1] | im[2b+1] |, bits 31:0 first

struct FloatPair { float lo, hi; };   // elements 2p and 2p + 1 of a row

#ifndef __SYNTHESIS__
// The offline harness's AIE. g++ runs a band's dataflow processes one after another, so before recv_band reads
// the band's frames, this transforms what send_band left on the to-AIE streams. Absent from synthesis. Meow.
static void (*aie_standin)() = nullptr;
#endif

struct PassSpec { int src, dst, transform, scale; };

// The six passes (see the header). A is parked in EY between passes 2 and 5. Meow.
static PassSpec pass_spec(int pass) {
    switch (pass) {
    case 0:  return {RHO,     SCRATCH, TF_DCT,   SCALE_NONE};
    case 1:  return {SCRATCH, EY,      TF_DCT,   SCALE_NONE};
    case 2:  return {EY,      SCRATCH, TF_IDCT,  SCALE_X};
    case 3:  return {SCRATCH, EX,      TF_IDXST, SCALE_NONE};
    case 4:  return {EY,      SCRATCH, TF_IDXST, SCALE_Y};
    default: return {SCRATCH, EY,      TF_IDCT,  SCALE_NONE};
    }
}

static inline uint32_t float_bits(float value) { union { float f; uint32_t u; } c; c.f = value; return c.u; }
static inline float bits_float(uint32_t bits) { union { uint32_t u; float f; } c; c.u = bits; return c.f; }

// Makhoul's even/odd shuffle (DCT_fft's reorder, inverted): frame point n <- row element shuffle_index(n). Its own
// inverse maps an IDCT/IDXST output point j to its row position. Meow.
static inline int shuffle_index(int n) { return (n < GRID / 2) ? 2 * n : 2 * GRID - 1 - 2 * n; }

// ---- load_band -----------------------------------------------------------------------------------------------
// Band rows tr*32 .. +31 of the source matrix, one 16-float beat per cycle, into rows_BRAM: row r goes to lane
// r % 8 as that lane's frame r / 8, float pair p of the row to pair bank p % 8. Passes 3 and 5 scale each element
// on the way in (row u, column v of A). Meow.
static void load_band(const pinrec::SlotBeat* field_rd, int src_beat, int tr, int scale, float forward_scale,
                      FloatPair rows_BRAM[LANES][PAIR_BANKS][LANE_ROW_WORDS]) {
load_beats:
    for (int i = 0; i < BAND * WORDS_PER_ROW; i++) {
#pragma HLS PIPELINE II=1
        // II=1: one DDR beat in, 8 pair-bank writes out (one per bank). The 16 scaling lanes are 16 dividers. Meow.
        const int r = i / WORDS_PER_ROW, word = i % WORDS_PER_ROW;
        const int u = tr * BAND + r;
        const pinrec::SlotBeat in = field_rd[src_beat + u * WORDS_PER_ROW + word];
        float value[pinrec::LANES];
#pragma HLS ARRAY_PARTITION variable=value complete
        for (int j = 0; j < pinrec::LANES; j++) {
            const int v = word * pinrec::LANES + j;
            // field_solve: w = 2 pi k / N rounded to float, denom = w_u*w_u + w_v*w_v, E = a_uv * w / denom. Meow.
            const float w_scaled = (scale == SCALE_X) ? omega_ROM[u] : omega_ROM[v];
            const float denom = omega_sq_ROM[u] + omega_sq_ROM[v];
            const float scaled = (in.v[j] * forward_scale) * w_scaled / denom;
            value[j] = (scale == SCALE_NONE) ? in.v[j] : (u == 0 && v == 0) ? 0.0f : scaled;
        }
        for (int s = 0; s < PAIR_BANKS; s++)
            rows_BRAM[r % LANES][s][(r / LANES) * WORDS_PER_ROW + word] = FloatPair{value[2 * s], value[2 * s + 1]};
    }
}

// Element idx of a lane's frame-th row. Meow.
static inline float row_element(const FloatPair lane_rows[PAIR_BANKS][LANE_ROW_WORDS], int frame, int idx) {
    const int pair = idx / 2;
    const FloatPair p = lane_rows[pair % PAIR_BANKS][frame * WORDS_PER_ROW + pair / PAIR_BANKS];
    return (idx & 1) ? p.hi : p.lo;
}

// One beat of one lane's frame, the PL pre-processing (frame point n = 2b, 2b + 1):
//   TF_DCT    x[shuffle(n)], imag 0
//   TF_IDCT   c_n x[n] (cos - i sin)(pi n / 2N), c_0 = 1/2: the conjugate of IDCT_fft's input, so the forward FFT
//             gives the conjugate of its inverse FFT, whose real part is all recv keeps
//   TF_IDXST  the same on the reversed row r[0] = x[0], r[n] = x[N - n] (IDXST_fft)
// Meow.
static inline FftBeat send_beat(const FloatPair lane_rows[PAIR_BANKS][LANE_ROW_WORDS], int frame, int b, int transform,
                                float cos0, float sin0, float cos1, float sin1) {
#pragma HLS INLINE
    const int n0 = 2 * b, n1 = 2 * b + 1;
    int src0, src1;
    if (transform == TF_DCT)       { src0 = shuffle_index(n0); src1 = shuffle_index(n1); }
    else if (transform == TF_IDCT) { src0 = n0;                src1 = n1; }
    else                           { src0 = (n0 == 0) ? 0 : GRID - n0; src1 = GRID - n1; }
    const float x0 = row_element(lane_rows, frame, src0), x1 = row_element(lane_rows, frame, src1);
    float re0, im0, re1, im1;
    if (transform == TF_DCT) {
        re0 = x0; im0 = 0.0f; re1 = x1; im1 = 0.0f;
    } else {
        const float c0 = (n0 == 0) ? 0.5f * x0 : x0;
        re0 = c0 * cos0; im0 = -(c0 * sin0);
        re1 = x1 * cos1; im1 = -(x1 * sin1);
    }
    FftBeat beat;
    beat.data.range(31, 0)   = float_bits(re0);
    beat.data.range(63, 32)  = float_bits(im0);
    beat.data.range(95, 64)  = float_bits(re1);
    beat.data.range(127, 96) = float_bits(im1);
    beat.keep = -1;
    beat.last = 0;   // frames by count, no TLAST: as the legacy kernel ran on the card (EXPLAINER Q1). Meow.
    return beat;
}

// ---- send_band -----------------------------------------------------------------------------------------------
// Each lane's 4 frames of the band, beat-interleaved across the 8 lanes: one beat to every lane per cycle. The
// twiddles of the beat's two points are looked up once and shared by the lanes. Meow.
static void send_band(const FloatPair rows_BRAM[LANES][PAIR_BANKS][LANE_ROW_WORDS], int transform,
                      hls::stream<FftBeat>& to0, hls::stream<FftBeat>& to1, hls::stream<FftBeat>& to2,
                      hls::stream<FftBeat>& to3, hls::stream<FftBeat>& to4, hls::stream<FftBeat>& to5,
                      hls::stream<FftBeat>& to6, hls::stream<FftBeat>& to7) {
send_beats:
    for (int i = 0; i < FRAMES_PER_LANE * BEATS_PER_FRAME; i++) {
#pragma HLS PIPELINE II=1
        // II=1: 8 lanes x 2 row-element reads (both ports of a pair bank) and 8 x 4 multiplies a cycle. Meow.
        const int frame = i / BEATS_PER_FRAME, b = i % BEATS_PER_FRAME;
        const float cos0 = twiddle_cos_ROM[2 * b], sin0 = twiddle_sin_ROM[2 * b];
        const float cos1 = twiddle_cos_ROM[2 * b + 1], sin1 = twiddle_sin_ROM[2 * b + 1];
        to0.write(send_beat(rows_BRAM[0], frame, b, transform, cos0, sin0, cos1, sin1));
        to1.write(send_beat(rows_BRAM[1], frame, b, transform, cos0, sin0, cos1, sin1));
        to2.write(send_beat(rows_BRAM[2], frame, b, transform, cos0, sin0, cos1, sin1));
        to3.write(send_beat(rows_BRAM[3], frame, b, transform, cos0, sin0, cos1, sin1));
        to4.write(send_beat(rows_BRAM[4], frame, b, transform, cos0, sin0, cos1, sin1));
        to5.write(send_beat(rows_BRAM[5], frame, b, transform, cos0, sin0, cos1, sin1));
        to6.write(send_beat(rows_BRAM[6], frame, b, transform, cos0, sin0, cos1, sin1));
        to7.write(send_beat(rows_BRAM[7], frame, b, transform, cos0, sin0, cos1, sin1));
    }
}

// One returned beat (FFT outputs k = 2b, 2b + 1) of one lane, the PL post-processing, into the lane's band rows:
//   TF_DCT    out[k] = Re(F_k e^{-i pi k / 2N}) = re cos + im sin             (DCT_fft's twiddle; 1/N in the scaling)
//   TF_IDCT   out[shuffle(k)] = Re(F_k)                                       (IDCT_fft's unshuffle)
//   TF_IDXST  as TF_IDCT, then odd output positions negated                   (IDXST_fft's sign flip)
// Meow.
static inline void recv_beat(hls::stream<FftBeat>& from, int frame, int b, int transform,
                             float cos0, float sin0, float cos1, float sin1, float lane_band[FRAMES_PER_LANE][GRID]) {
#pragma HLS INLINE
    const FftBeat beat = from.read();
    const float re0 = bits_float(beat.data.range(31, 0)),  im0 = bits_float(beat.data.range(63, 32));
    const float re1 = bits_float(beat.data.range(95, 64)), im1 = bits_float(beat.data.range(127, 96));
    const int k0 = 2 * b, k1 = 2 * b + 1;
    // Exactly two stores whatever the transform: the lane's bank has two ports, and a store per branch would be four. Meow.
    const bool dct = (transform == TF_DCT), flip = (transform == TF_IDXST);
    const int dst0 = dct ? k0 : shuffle_index(k0), dst1 = dct ? k1 : shuffle_index(k1);
    const float dct0 = re0 * cos0 + im0 * sin0, dct1 = re1 * cos1 + im1 * sin1;
    lane_band[frame][dst0] = dct ? dct0 : (flip && (dst0 & 1)) ? -re0 : re0;
    lane_band[frame][dst1] = dct ? dct1 : (flip && (dst1 & 1)) ? -re1 : re1;
}

// ---- recv_band -----------------------------------------------------------------------------------------------
static void recv_band(int transform, float band_BRAM[LANES][FRAMES_PER_LANE][GRID],
                      hls::stream<FftBeat>& from0, hls::stream<FftBeat>& from1, hls::stream<FftBeat>& from2,
                      hls::stream<FftBeat>& from3, hls::stream<FftBeat>& from4, hls::stream<FftBeat>& from5,
                      hls::stream<FftBeat>& from6, hls::stream<FftBeat>& from7) {
#ifndef __SYNTHESIS__
    if (aie_standin) aie_standin();
#endif
recv_beats:
    for (int i = 0; i < FRAMES_PER_LANE * BEATS_PER_FRAME; i++) {
#pragma HLS PIPELINE II=1
#pragma HLS DEPENDENCE variable=band_BRAM inter false   // writes only, each to a distinct element of the band
        // II=1: one beat from every lane, 2 band writes per lane (both ports of the lane's bank). Meow.
        const int frame = i / BEATS_PER_FRAME, b = i % BEATS_PER_FRAME;
        const float cos0 = twiddle_cos_ROM[2 * b], sin0 = twiddle_sin_ROM[2 * b];
        const float cos1 = twiddle_cos_ROM[2 * b + 1], sin1 = twiddle_sin_ROM[2 * b + 1];
        recv_beat(from0, frame, b, transform, cos0, sin0, cos1, sin1, band_BRAM[0]);
        recv_beat(from1, frame, b, transform, cos0, sin0, cos1, sin1, band_BRAM[1]);
        recv_beat(from2, frame, b, transform, cos0, sin0, cos1, sin1, band_BRAM[2]);
        recv_beat(from3, frame, b, transform, cos0, sin0, cos1, sin1, band_BRAM[3]);
        recv_beat(from4, frame, b, transform, cos0, sin0, cos1, sin1, band_BRAM[4]);
        recv_beat(from5, frame, b, transform, cos0, sin0, cos1, sin1, band_BRAM[5]);
        recv_beat(from6, frame, b, transform, cos0, sin0, cos1, sin1, band_BRAM[6]);
        recv_beat(from7, frame, b, transform, cos0, sin0, cos1, sin1, band_BRAM[7]);
    }
}

// ---- write_band ----------------------------------------------------------------------------------------------
// The corner turn: output row oc gets the band's column oc, 32 floats = two beats, at columns tr*32 .. +31. Band row
// r is lane r % 8's frame r / 8. Meow.
static void write_band(const float band_BRAM[LANES][FRAMES_PER_LANE][GRID], pinrec::SlotBeat* field_wr, int dst_beat,
                       int tr) {
write_beats:
    for (int i = 0; i < 2 * GRID; i++) {
#pragma HLS PIPELINE II=1
        // II=1: 16 band reads (two per lane bank) -> one 512-bit beat. Meow.
        const int oc = i / 2, half = i % 2;
        pinrec::SlotBeat out;
        for (int j = 0; j < pinrec::LANES; j++) {
            const int r = half * pinrec::LANES + j;
            out.v[j] = band_BRAM[r % LANES][r / LANES][oc];
        }
        field_wr[dst_beat + oc * WORDS_PER_ROW + tr * (BAND / pinrec::LANES) + half] = out;
    }
}

// One pass: every row of the source region transformed, written transposed to the destination region. Meow.
static void efield_pass(const pinrec::SlotBeat* field_rd, pinrec::SlotBeat* field_wr, int src_beat, int dst_beat,
                        int transform, int scale, float forward_scale,
                        hls::stream<FftBeat>& to0, hls::stream<FftBeat>& to1, hls::stream<FftBeat>& to2,
                        hls::stream<FftBeat>& to3, hls::stream<FftBeat>& to4, hls::stream<FftBeat>& to5,
                        hls::stream<FftBeat>& to6, hls::stream<FftBeat>& to7,
                        hls::stream<FftBeat>& from0, hls::stream<FftBeat>& from1, hls::stream<FftBeat>& from2,
                        hls::stream<FftBeat>& from3, hls::stream<FftBeat>& from4, hls::stream<FftBeat>& from5,
                        hls::stream<FftBeat>& from6, hls::stream<FftBeat>& from7) {
#pragma HLS INLINE off
bands:
    for (int tr = 0; tr < NUM_BANDS; tr++) {
#pragma HLS DATAFLOW
        // Both buffers are per-band locals, so HLS ping-pongs them: band tr + 1 loads and sends while band tr is
        // received and written. rows_BRAM: 8 lanes x 8 pair banks (load writes one pair to each bank per cycle,
        // send reads two per lane). band_BRAM: 8 lane banks (recv writes two per lane, write reads two per lane). Meow.
        FloatPair rows_BRAM[LANES][PAIR_BANKS][LANE_ROW_WORDS];
#pragma HLS ARRAY_PARTITION variable=rows_BRAM complete dim=1
#pragma HLS ARRAY_PARTITION variable=rows_BRAM complete dim=2
#pragma HLS AGGREGATE variable=rows_BRAM
#pragma HLS BIND_STORAGE variable=rows_BRAM type=ram_t2p impl=bram
        float band_BRAM[LANES][FRAMES_PER_LANE][GRID];
#pragma HLS ARRAY_PARTITION variable=band_BRAM complete dim=1
#pragma HLS BIND_STORAGE variable=band_BRAM type=ram_t2p impl=bram
        load_band(field_rd, src_beat, tr, scale, forward_scale, rows_BRAM);
        send_band(rows_BRAM, transform, to0, to1, to2, to3, to4, to5, to6, to7);
        recv_band(transform, band_BRAM, from0, from1, from2, from3, from4, from5, from6, from7);
        write_band(band_BRAM, field_wr, dst_beat, tr);
    }
}

} // namespace efield

// The field solve. field_rd and field_wr both point at field_DDR (4 x MATRIX_BEATS beats: RHO, SCRATCH, EX, EY);
// rho in, Ex and Ey out. forward_scale = 1/N^2 when dct_normalize (sw_flat's default), else 1. The AIE FFT lanes are
// to_i / from_i. Meow.
static void efield_CU(const pinrec::SlotBeat* field_rd, pinrec::SlotBeat* field_wr, float forward_scale,
                      hls::stream<efield::FftBeat>& to0, hls::stream<efield::FftBeat>& to1,
                      hls::stream<efield::FftBeat>& to2, hls::stream<efield::FftBeat>& to3,
                      hls::stream<efield::FftBeat>& to4, hls::stream<efield::FftBeat>& to5,
                      hls::stream<efield::FftBeat>& to6, hls::stream<efield::FftBeat>& to7,
                      hls::stream<efield::FftBeat>& from0, hls::stream<efield::FftBeat>& from1,
                      hls::stream<efield::FftBeat>& from2, hls::stream<efield::FftBeat>& from3,
                      hls::stream<efield::FftBeat>& from4, hls::stream<efield::FftBeat>& from5,
                      hls::stream<efield::FftBeat>& from6, hls::stream<efield::FftBeat>& from7) {
passes:
    for (int pass = 0; pass < efield::NUM_PASSES; pass++) {
        const efield::PassSpec spec = efield::pass_spec(pass);
        efield::efield_pass(field_rd, field_wr, spec.src * efield::MATRIX_BEATS, spec.dst * efield::MATRIX_BEATS,
                            spec.transform, spec.scale, forward_scale,
                            to0, to1, to2, to3, to4, to5, to6, to7, from0, from1, from2, from3, from4, from5, from6, from7);
    }
}

} // namespace plalgo

#endif // PL_EFIELD_CU_HPP
