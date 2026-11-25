#ifndef PL_EFIELD_CU_HPP
#define PL_EFIELD_CU_HPP

// efield_CU -- the electric field (Ex, Ey) from the bin density rho: sw_flat's Placer::field_solve
// (host/sw_flat/placer/density.cpp), with each 1024-point FFT done by the AI Engine and everything else here.
// The AIE contract (beat packing, lanes, frame order) is EXPLAINER_45_aie_fft_interface_20261119.md. Meow.
//
// Six passes over 1024 x 1024 float matrices; one pass = a 1D transform of every row, written transposed:
//   pass 1  rho        DCT    -> S         
//   pass 2  S          DCT    -> A   (A = a_uv, the 2D DCT, unscaled)
//   pass 3  scale_x(A) IDCT   -> S         
//   pass 4  S          IDXST  -> Ex
//   pass 5  scale_y(A) IDXST  -> S         
//   pass 6  S          IDCT   -> Ey
// scale_x(A)[u][v] = (A * forward_scale * w_u) / (w_u^2 + w_v^2), scale_y with w_v, 0 at u = v = 0: field_solve's
// compute_eField_DCT, applied as passes 3 and 5 LOAD the rows of A, so A is written once and never scaled in DDR.
// forward_scale = 1/N^2 is dct_normalize's 1/N on each forward DCT: a power of two, so moving it from the
// transforms to here changes no rounding. The divide by denom is a DSP reciprocal (reciprocal_dsp), within about an
// ulp of the golden divide, not bit-exact (Mark, 2026-11-25).
// Meow.
//
// The four matrices share one DDR buffer, field_DDR (16 MB), at fixed regions: RHO (in, bin_density_CU's rho_DDR
// layout: [col][row], 16 rows a beat), SCRATCH, EX and EY (out). Every matrix this kernel writes is in 32 x 32 tiles
// (format/field_tiles.hpp), the layout density_force_CU reads: the transposed write is then whole-tile bursts. A sits
// in EY from pass 2 to pass 5; pass 6 overwrites it. The kernel reads through field_rd0/1 and writes through
// field_wr0/1: four m_axi ports on the same buffer, so one pass datapath serves all six passes with only offsets
// changing. Two each way because one port sustains ~12 GB/s and the datapath moves 19.2 GB/s each way at 300 MHz.
// Meow.
//
// One pass, per band of BAND = 32 rows (32 bands), six processes in two halves (send_pass, recv_pass) (the legacy dct_transpose_pass,
// vck5000/bring_up/dct_fft_aie, kept where it was verified: fused corner-turn, twiddle ROM, 8 lanes beat-interleaved):
//   read_band_from_DDR  x2: DDR -> beats_lo/hi_FIFO, one 1,024-beat burst per read port, half a beat a cycle each
//   load_and_send       beats -> rows_BRAM, 16 floats a cycle, scaled or not; and, one band behind,
//                       rows_BRAM -> 8 AIE lanes, the pre-processing, one beat per lane a cycle      2,048 cycles
//   recv_band_from_AIE  8 AIE lanes -> band_URAM, the post-processing, one beat per lane a cycle     2,048 cycles
//   write_band_to_DDR   band_URAM -> DDR transposed, one 16-float beat a cycle, tiles alternating ports  2,048 cycles
// What changed from the legacy pass: send and recv are separate processes (legacy sent 8 frames and only then read
// them back, so the AIE idled half the time); the row buffer holds a band, not one batch of 8 rows; the ROMs are
// generated constants (efield/efield_tables.hpp), not cosf/sinf cores; the forward DCT's 1/N moved into the spectral
// scaling; the spectral scaling is new (legacy had it as a separate MODE_SPECTRAL pass over DDR); the transposed write
// is one 512-bit beat a cycle instead of 32 scalar floats; DDR is pinrec::SlotBeat like bin_density_CU / density_force_CU.
// Meow.
//
// A band's trip through DDR, AIE and back. "Line" = the 1024 floats one FFT transforms; a band = 32 lines = 128 KB.
//   step 1  layout    every matrix this kernel writes is 32 x 32 tiles (fieldtile::beat_of); a band is its 32 tiles,
//                     2,048 consecutive beats. RHO, written by bin_density_CU, is column order: also 2,048 a band.
//   step 2  read      read_band_from_DDR: each half of the band in ONE 1,024-beat burst, one half per read port.
//   step 3  unpack    load_and_send: beats -> rows_BRAM, taking the two halves in turn, line r to AIE lane r % 8 as its
//                     frame r / 8. Only the index arithmetic knows whether the beats came in column order or tiles.
//   step 4  to AIE    load_and_send, one band later: PL pre-processing, 4 frames to each of 8 lanes, one beat per lane a cycle.
//   step 5  FFT       the AIE graph, outside this file; send_pass and recv_pass meet only through it.
//   step 6  from AIE  recv_band_from_AIE: PL post-processing, the band's 32 transformed lines into band_URAM.
//   step 7  transpose write_band_to_DDR: the band cut into 32 blocks of 32 points; block t is read ACROSS the 32 lines
//                     (point oc of every line), 16 floats a beat, so it comes out transposed. No transpose buffer.
//   step 8  write     each transposed block is tile (t, tr) of the destination: 64 consecutive beats, ONE burst,
//                     even t on write port 0, odd t on port 1.
//                     In column order the same data was 2-beat pieces 4 KB apart: 14.4 ms vs 3.19 ms per solve.
//   step 9  next pass reads destination band t at step 2 as one burst again; after passes 4 and 6, density_force_CU's
//                     load_field reads EX and EY tile by tile.
// Meow.

#include "format/field_tiles.hpp"
#include "format/pin_record.hpp"
#include "modules/efield/efield_tables.hpp"

#include <ap_axi_sdata.h>
#include <hls_burst_maxi.h>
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
constexpr int POINT_BANKS     = pinrec::LANES / 2;            // 8 sub-banks per parity: 16 slots = one DDR beat
constexpr int LANE_FRAME_WORDS = FRAMES_PER_LANE * WORDS_PER_ROW;  // 256 words per bank per lane
constexpr int MATRIX_BEATS    = GRID * GRID / pinrec::LANES;  // 65,536 beats = 4 MB
constexpr int NUM_PASSES      = 6;
constexpr int BAND_BEATS      = BAND * WORDS_PER_ROW;         // 2,048: a band, in either layout
static_assert(BAND == fieldtile::TILE, "a transposed band must be whole tiles, or write_band_to_DDR loses its bursts");

enum Region    { RHO = 0, SCRATCH = 1, EX = 2, EY = 3, NUM_REGIONS = 4 };   // matrices in field_DDR
enum Transform { TF_DCT = 0, TF_IDCT = 1, TF_IDXST = 2 };
enum Scale     { SCALE_NONE = 0, SCALE_X = 1, SCALE_Y = 2 };

#ifdef EFIELD_PLAIN_BEAT
// Co-simulation with an in-kernel loopback (pl/synth/efield_CU/loop_top.cpp): HLS allows qdma_axis only on top-level
// ports, so there the beat is a plain struct with the same fields. Meow.
struct FftBeat { ap_uint<128> data; ap_uint<16> keep; ap_uint<1> last; };
#else
typedef qdma_axis<128, 0, 0, 0> FftBeat;   // one PLIO beat: | re[2b] | im[2b] | re[2b+1] | im[2b+1] |, bits 31:0 first
#endif


#ifndef __SYNTHESIS__
// The offline harness's AIE. g++ runs a band's dataflow processes one after another, so before recv_band_from_AIE reads
// the band's frames, this transforms what load_and_send left on the to-AIE streams. Absent from synthesis. Meow.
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

// rows_BRAM holds each lane's frames already in FRAME order (the transform's reorder done by load): frame point p of
// frame f sits in parity bank p % 2, sub-bank (p / 2) % 8, word f * 64 + p / 16. Send then reads points 2b and 2b + 1:
// one even bank and one odd bank, so every bank is one write (load) and one read (send), 32 bits wide. (The first
// version kept row order in 64-bit pair banks read twice per cycle: true dual port, 2 RAMB36 per bank at 25 % depth,
// 778 RAMB18 in Vivado synth.) Meow.
//
// Which element j of a 16-float DDR beat (row word `word`) lands in bank slot k = p % 16, and at which point p:
//   TF_IDCT   p = 16 word + j                      (row order)
//   TF_IDXST  p = (N - 16 word - j) mod N          (IDXST_fft's reversal r[n] = x[N - n])
//   TF_DCT    even j: p = 8 word + j/2; odd j: p = N - 1 - 8 word - (j-1)/2   (Makhoul: v[i] = x[2i], v[N-1-i] = x[2i+1])
// In all three the beat's 16 points are 16 distinct slots, so k is a constant per write and j a 16:1 mux. Meow.
static inline void frame_slot(int k, int word, int transform, int& j, int& point) {
#pragma HLS INLINE
    const int half = word & 1;   // DCT: a beat's even elements fill slots 8*half .. +7
    if (transform == TF_IDCT)       { j = k;               point = 16 * word + k; }
    else if (transform == TF_IDXST) { j = (16 - k) & 15;   point = (GRID - 16 * word - j) & (GRID - 1); }
    else if ((k >> 3) == half)      { const int m = k & 7; j = 2 * m;     point = 8 * word + m; }
    else { const int m = (15 - 8 * half - k) & 15;          j = 2 * m + 1; point = GRID - 1 - 8 * word - m; }
}

// ---- read_band_from_DDR ----
// Half `half` of band rows tr*32 .. +31 of the source matrix: 1,024 consecutive DDR beats, in column order (RHO) or
// tiles (the rest) alike. Two of these run per band, one per read port: one port sustains ~12.3 GB/s, short of the
// 19.2 GB/s a beat a cycle needs at 300 MHz (REPORT_45_field_compare, "DDR traffic alone"). Each half is contiguous,
// so HLS still infers one burst per port with its requests issued ahead. Its own process so the read is
// unconditional; a DDR read inside unpack_band's branches would lose the burst (HLS 214-232). Meow.
static void read_band_from_DDR(const pinrec::SlotBeat* field_rd, int src_beat, int tr, int half,
                               hls::stream<pinrec::SlotBeat>& beats) {
    const int band_beats = tr < NUM_BANDS ? BAND_BEATS / 2 : 0;   // the pass's last band step only sends. Meow.
read_beats:
    for (int i = 0; i < band_beats; i++) {
#pragma HLS PIPELINE II=1
#pragma HLS LOOP_TRIPCOUNT max=1024
        // Step 2: half a band, one burst on this port. Meow.
        beats.write(field_rd[src_beat + tr * BAND_BEATS + half * (BAND_BEATS / 2) + i]);
    }
}

// 1/d for a positive normal float d, on DSPs: HLS's float divider is LUT-only (~1.55 K LUT each), and 16 of them a
// cycle would be ~25 K LUT. The seed is the integer trick 0x7EF311C3 - bits(d) (~4 correct bits, no table to copy 16
// times); each Newton step y <- y (2 - d y) doubles the correct bits, so three reach float's 24. Within about an ulp of
// a true divide, not bit-exact: Mark accepted that 2026-11-25 (#45). d = 0 (u = v = 0) gives garbage the caller masks.
// Meow.
static inline float reciprocal_dsp(float d) {
#pragma HLS INLINE
    float y = bits_float(0x7EF311C3u - float_bits(d));
    y = y * (2.0f - d * y);
    y = y * (2.0f - d * y);
    y = y * (2.0f - d * y);
    return y;
}

// ---- load_and_send ----
// rows_BRAM ping-pongs between loading band tr and sending band tr - 1, the half picked by band parity as the top
// address bit. HLS's own ping-pong (rows_BRAM as a channel between two processes) builds each half as a separate
// 256 x 32-bit memory, each alone in a BRAM18 at under half full: 256 BRAM18 (Vivado OOC 5a0f79a). Both halves in one
// 512-deep bank fill it: 128. So load and send are one process, one band apart, and a pass takes NUM_BANDS + 1 bands
// (the first only loads, the last only sends). Meow.
constexpr int ROWS_BANK_WORDS = 2 * LANE_FRAME_WORDS;
static_assert(FRAMES_PER_LANE * BEATS_PER_FRAME == BAND_BEATS, "load and send must take the same steps a band");

// Load: the band's beats into rows_BRAM: row r goes to lane r % 8 as that lane's frame r / 8, each element to its
// frame point (frame_slot). Passes 3 and 5 scale each element on the way in (row u, column v of A), all 16 a cycle
// with reciprocal_dsp, so every pass is one beat a cycle (8 LUT dividers at two cycles a beat made those bands 4,096
// cycles). A tiled source (every pass but the first) gives the band's rows two beats at a time, tile by tile. Beats
// alternate between the two halves' streams, beat k being band beat i: each half then needs only half a beat a cycle
// from its port, and every beat still lands by its own index, so the order changes nothing in rows_BRAM. Meow.
static inline void load_beat(hls::stream<pinrec::SlotBeat>& beats_lo, hls::stream<pinrec::SlotBeat>& beats_hi, int k,
                             int tr, bool src_tiled, int transform, int scale, float forward_scale, int base,
                             float rows_BRAM[LANES][2][POINT_BANKS][ROWS_BANK_WORDS]) {
#pragma HLS INLINE
    float value[pinrec::LANES];
#pragma HLS ARRAY_PARTITION variable=value complete
    const bool from_hi = k & 1;
    const int i = (from_hi ? BAND_BEATS / 2 : 0) + (k >> 1);
    // Step 3: which line (r) and which 16 of its points (word) beat i holds. In tiles, beat i is line
    // (i % 64) / 2 of tile i / 64. Meow.
    const int tile_beat = i % fieldtile::TILE_BEATS;
    const int r    = src_tiled ? tile_beat / 2 : i / WORDS_PER_ROW;
    const int word = src_tiled ? 2 * (i / fieldtile::TILE_BEATS) + tile_beat % 2 : i % WORDS_PER_ROW;
    const int u = tr * BAND + r;
    const pinrec::SlotBeat in = from_hi ? beats_hi.read() : beats_lo.read();
    if (scale == SCALE_NONE)
        for (int j = 0; j < pinrec::LANES; j++) value[j] = in.v[j];
    else
        for (int j = 0; j < pinrec::LANES; j++) {
            const int v = word * pinrec::LANES + j;
            // field_solve: w = 2 pi k / N rounded to float, denom = w_u*w_u + w_v*w_v, E = a_uv * w / denom. Meow.
            const float w_scaled = (scale == SCALE_X) ? omega_ROM[u] : omega_ROM[v];
            const float denom = omega_sq_ROM[u] + omega_sq_ROM[v];
            const float scaled = ((in.v[j] * forward_scale) * w_scaled) * reciprocal_dsp(denom);
            value[j] = (u == 0 && v == 0) ? 0.0f : scaled;
        }
    // Step 3: line r becomes lane r % 8's frame r / 8. Meow.
    const int lane = r % LANES, frame_word = base + (r / LANES) * WORDS_PER_ROW;
    for (int slot = 0; slot < 2 * POINT_BANKS; slot++) {
        int j, point;
        frame_slot(slot, word, transform, j, point);
        rows_BRAM[lane][slot & 1][slot >> 1][frame_word + (point >> 4)] = value[j];
    }
}

// One beat of one lane's frame, the PL pre-processing of frame points n = 2b, 2b + 1 (already in frame order):
//   TF_DCT    x[shuffle(n)], imag 0
//   TF_IDCT   c_n x[n] (cos - i sin)(pi n / 2N), c_0 = 1/2: the conjugate of IDCT_fft's input, so the forward FFT
//             gives the conjugate of its inverse FFT, whose real part is all recv keeps
//   TF_IDXST  the same on the reversed row r[0] = x[0], r[n] = x[N - n] (IDXST_fft)
// Meow.
static inline FftBeat send_beat(const float lane_rows[2][POINT_BANKS][ROWS_BANK_WORDS], int base, int frame, int b,
                                int transform, float cos0, float sin0, float cos1, float sin1) {
#pragma HLS INLINE
    const int word = base + frame * WORDS_PER_ROW + (b >> 3);
    const float x0 = lane_rows[0][b & 7][word], x1 = lane_rows[1][b & 7][word];
    float re0, im0, re1, im1;
    if (transform == TF_DCT) {
        re0 = x0; im0 = 0.0f; re1 = x1; im1 = 0.0f;
    } else {
        const float c0 = (b == 0) ? 0.5f * x0 : x0;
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

// Band step tr of a pass: load band tr (tr < NUM_BANDS) while sending band tr - 1 (tr > 0), each lane's 4 frames
// beat-interleaved across the 8 lanes, one beat to every lane per cycle. The twiddles of the beat's two points are
// looked up once and shared by the lanes. rows_BRAM is this process's own state across calls, not a channel. Meow.
static void load_and_send(hls::stream<pinrec::SlotBeat>& beats_lo, hls::stream<pinrec::SlotBeat>& beats_hi, int tr,
                          bool src_tiled, int transform, int scale, float forward_scale,
                          hls::stream<FftBeat>& to0, hls::stream<FftBeat>& to1, hls::stream<FftBeat>& to2,
                          hls::stream<FftBeat>& to3, hls::stream<FftBeat>& to4, hls::stream<FftBeat>& to5,
                          hls::stream<FftBeat>& to6, hls::stream<FftBeat>& to7) {
    // rows_BRAM: 8 lanes x 16 slot banks of 512 x 32 bits, one write (load) and one read (send) each: simple dual
    // port, one BRAM18 a bank. Meow.
    static float rows_BRAM[LANES][2][POINT_BANKS][ROWS_BANK_WORDS];
#pragma HLS ARRAY_PARTITION variable=rows_BRAM complete dim=1
#pragma HLS ARRAY_PARTITION variable=rows_BRAM complete dim=2
#pragma HLS ARRAY_PARTITION variable=rows_BRAM complete dim=3
#pragma HLS BIND_STORAGE variable=rows_BRAM type=ram_s2p impl=bram
    // 16 lanes read omega / omega_sq at v = 16 word + j: 16 cyclic banks of 64 entries, each one v read plus at most the
    // one u read a cycle (two ports). In BRAM each bank took a whole BRAM18 (+40 BRAM18, Vivado OOC 6ba4bc0); unsplit
    // LUT ROM was ~12 K LUT. Meow.
#pragma HLS ARRAY_PARTITION variable=omega_ROM cyclic factor=16
#pragma HLS ARRAY_PARTITION variable=omega_sq_ROM cyclic factor=16
#pragma HLS BIND_STORAGE variable=omega_ROM type=rom_2p impl=lutram
#pragma HLS BIND_STORAGE variable=omega_sq_ROM type=rom_2p impl=lutram
    // Twiddles at 2b and 2b + 1: two banks (even, odd) of 512, one read each a cycle, in LUT ROM. In BRAM they took 4
    // BRAM18 per process (Vivado OOC 5a0f79a). Meow.
#pragma HLS ARRAY_PARTITION variable=twiddle_cos_ROM cyclic factor=2
#pragma HLS ARRAY_PARTITION variable=twiddle_sin_ROM cyclic factor=2
#pragma HLS BIND_STORAGE variable=twiddle_cos_ROM type=rom_1p impl=lutram
#pragma HLS BIND_STORAGE variable=twiddle_sin_ROM type=rom_1p impl=lutram
    const bool load = tr < NUM_BANDS, send = tr > 0;
    const int load_base = (tr & 1) * LANE_FRAME_WORDS, send_base = ((tr + 1) & 1) * LANE_FRAME_WORDS;
band_steps:
    for (int k = 0; k < BAND_BEATS; k++) {
#pragma HLS PIPELINE II=1
        // Load writes one half and send reads the other, so no access here waits on another. Meow.
#pragma HLS DEPENDENCE variable=rows_BRAM inter false
#pragma HLS DEPENDENCE variable=rows_BRAM intra false
        // II=1: a beat in (16 bank writes), and 8 lanes x 2 frame-point reads and 8 x 4 multiplies out. Meow.
        if (load) load_beat(beats_lo, beats_hi, k, tr, src_tiled, transform, scale, forward_scale, load_base, rows_BRAM);
        if (send) {
            // Step 4: one beat to every lane. Meow.
            const int frame = k / BEATS_PER_FRAME, b = k % BEATS_PER_FRAME;
            const float cos0 = twiddle_cos_ROM[2 * b], sin0 = twiddle_sin_ROM[2 * b];
            const float cos1 = twiddle_cos_ROM[2 * b + 1], sin1 = twiddle_sin_ROM[2 * b + 1];
            to0.write(send_beat(rows_BRAM[0], send_base, frame, b, transform, cos0, sin0, cos1, sin1));
            to1.write(send_beat(rows_BRAM[1], send_base, frame, b, transform, cos0, sin0, cos1, sin1));
            to2.write(send_beat(rows_BRAM[2], send_base, frame, b, transform, cos0, sin0, cos1, sin1));
            to3.write(send_beat(rows_BRAM[3], send_base, frame, b, transform, cos0, sin0, cos1, sin1));
            to4.write(send_beat(rows_BRAM[4], send_base, frame, b, transform, cos0, sin0, cos1, sin1));
            to5.write(send_beat(rows_BRAM[5], send_base, frame, b, transform, cos0, sin0, cos1, sin1));
            to6.write(send_beat(rows_BRAM[6], send_base, frame, b, transform, cos0, sin0, cos1, sin1));
            to7.write(send_beat(rows_BRAM[7], send_base, frame, b, transform, cos0, sin0, cos1, sin1));
        }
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

// ---- recv_band_from_AIE ----
static void recv_band_from_AIE(int transform, float band_URAM[LANES][FRAMES_PER_LANE][GRID],
                      hls::stream<FftBeat>& from0, hls::stream<FftBeat>& from1, hls::stream<FftBeat>& from2,
                      hls::stream<FftBeat>& from3, hls::stream<FftBeat>& from4, hls::stream<FftBeat>& from5,
                      hls::stream<FftBeat>& from6, hls::stream<FftBeat>& from7) {
#ifndef __SYNTHESIS__
    if (aie_standin) aie_standin();
#endif
    // Twiddles at 2b and 2b + 1: two banks (even, odd) of 512, one read each a cycle, in LUT ROM. In BRAM they took 4
    // BRAM18 per process (Vivado OOC 5a0f79a). Meow.
#pragma HLS ARRAY_PARTITION variable=twiddle_cos_ROM cyclic factor=2
#pragma HLS ARRAY_PARTITION variable=twiddle_sin_ROM cyclic factor=2
#pragma HLS BIND_STORAGE variable=twiddle_cos_ROM type=rom_1p impl=lutram
#pragma HLS BIND_STORAGE variable=twiddle_sin_ROM type=rom_1p impl=lutram
recv_beats:
    for (int i = 0; i < FRAMES_PER_LANE * BEATS_PER_FRAME; i++) {
#pragma HLS PIPELINE II=1
#pragma HLS DEPENDENCE variable=band_URAM inter false   // writes only, each to a distinct element of the band
        // II=1: one beat from every lane, 2 band writes per lane (both ports of the lane's bank). Meow.
        // Step 6: the transformed lines land in band_URAM. Meow.
        const int frame = i / BEATS_PER_FRAME, b = i % BEATS_PER_FRAME;
        const float cos0 = twiddle_cos_ROM[2 * b], sin0 = twiddle_sin_ROM[2 * b];
        const float cos1 = twiddle_cos_ROM[2 * b + 1], sin1 = twiddle_sin_ROM[2 * b + 1];
        recv_beat(from0, frame, b, transform, cos0, sin0, cos1, sin1, band_URAM[0]);
        recv_beat(from1, frame, b, transform, cos0, sin0, cos1, sin1, band_URAM[1]);
        recv_beat(from2, frame, b, transform, cos0, sin0, cos1, sin1, band_URAM[2]);
        recv_beat(from3, frame, b, transform, cos0, sin0, cos1, sin1, band_URAM[3]);
        recv_beat(from4, frame, b, transform, cos0, sin0, cos1, sin1, band_URAM[4]);
        recv_beat(from5, frame, b, transform, cos0, sin0, cos1, sin1, band_URAM[5]);
        recv_beat(from6, frame, b, transform, cos0, sin0, cos1, sin1, band_URAM[6]);
        recv_beat(from7, frame, b, transform, cos0, sin0, cos1, sin1, band_URAM[7]);
    }
}

// ---- write_band_to_DDR ----
// The corner turn: output row oc gets the band's column oc, 32 floats = two beats, at columns tr*32 .. +31. Band row
// r is lane r % 8's frame r / 8. In tiles, output rows 32t .. 32t + 31 of this band are tile (t, tr): 64 consecutive
// beats, one burst. Even tiles go out on field_wr0, odd on field_wr1: the process still makes a beat a cycle, and each
// port drains half of them, under the ~12.5 GB/s one port sustains.
// One II=1 loop over the band's 2,048 beats, requests and responses by hand (hls::burst_maxi): a plain pointer needs a
// loop per tile for its burst, and each such loop paid ~37 cycles of entry and write-response wait, 3,329 cycles a band
// (REPORT_45_field_compare). Here a tile's response is collected RESPONSE_LAG_TILES tiles later, when it has normally
// arrived, and the last ones once at the band's end. Meow.
constexpr int RESPONSE_LAG_TILES = 8;   // even, so tile t and t - lag share a port; 4 in flight a port, under its 32
static_assert(RESPONSE_LAG_TILES % 2 == 0, "a tile's response must be collected on its own port");

static void write_band_to_DDR(const float band_URAM[LANES][FRAMES_PER_LANE][GRID],
                              hls::burst_maxi<pinrec::SlotBeat> field_wr0, hls::burst_maxi<pinrec::SlotBeat> field_wr1,
                              int dst_beat, int tr) {
write_beats:
    for (int k = 0; k < BAND_BEATS; k++) {
#pragma HLS PIPELINE II=1
        // II=1: 16 band reads (two per lane bank) -> one 512-bit beat, written to one of the two ports. Meow.
        const int t = k / fieldtile::TILE_BEATS, i = k % fieldtile::TILE_BEATS;
        const bool odd_tile = t & 1;
        // Step 8: tile (t, tr) is destination band t's slot tr: one 64-beat request, then its beats in order. Meow.
        if (i == 0) {
            const size_t tile_beat = dst_beat + t * BAND_BEATS + tr * fieldtile::TILE_BEATS;
            if (odd_tile) field_wr1.write_request(tile_beat, fieldtile::TILE_BEATS);
            else          field_wr0.write_request(tile_beat, fieldtile::TILE_BEATS);
        }
        // Step 7: the transpose is this read order. Point oc of lines 0..15 (half 0) or 16..31 (half 1). Meow.
        const int oc = t * fieldtile::TILE + i / 2, half = i % 2;
        pinrec::SlotBeat out;
        for (int j = 0; j < pinrec::LANES; j++) {
            const int r = half * pinrec::LANES + j;
            out.v[j] = band_URAM[r % LANES][r / LANES][oc];
        }
        if (odd_tile) field_wr1.write(out);
        else          field_wr0.write(out);
        if (i == fieldtile::TILE_BEATS - 1 && t >= RESPONSE_LAG_TILES) {
            if (odd_tile) field_wr1.write_response();
            else          field_wr0.write_response();
        }
    }
drain_responses:
    for (int n = 0; n < RESPONSE_LAG_TILES / 2; n++) {
        field_wr0.write_response();
        field_wr1.write_response();
    }
}

// The AIE-facing half of a pass: per band step, read -> load_and_send, a DATAFLOW so band tr + 1's reads start while
// step tr runs. NUM_BANDS + 1 steps: load_and_send sends each band one step after loading it. Meow.
static void send_pass(const pinrec::SlotBeat* field_rd0, const pinrec::SlotBeat* field_rd1, int src_beat, bool src_tiled,
                      int transform, int scale,
                      float forward_scale,
                      hls::stream<FftBeat>& to0, hls::stream<FftBeat>& to1, hls::stream<FftBeat>& to2,
                      hls::stream<FftBeat>& to3, hls::stream<FftBeat>& to4, hls::stream<FftBeat>& to5,
                      hls::stream<FftBeat>& to6, hls::stream<FftBeat>& to7) {
send_bands:
    for (int tr = 0; tr <= NUM_BANDS; tr++) {
#pragma HLS DATAFLOW
        hls::stream<pinrec::SlotBeat> beats_lo_FIFO("beats_lo_FIFO"), beats_hi_FIFO("beats_hi_FIFO");
#pragma HLS STREAM variable=beats_lo_FIFO depth=4
#pragma HLS STREAM variable=beats_hi_FIFO depth=4
        read_band_from_DDR(field_rd0, src_beat, tr, 0, beats_lo_FIFO);
        read_band_from_DDR(field_rd1, src_beat, tr, 1, beats_hi_FIFO);
        load_and_send(beats_lo_FIFO, beats_hi_FIFO, tr, src_tiled, transform, scale, forward_scale,
                      to0, to1, to2, to3, to4, to5, to6, to7);
    }
}

// The DDR-facing half: per band, recv -> write, a DATAFLOW so band tr + 1 is received while band tr is written
// (band_URAM ping-pongs). band_URAM: 8 lane banks (recv writes two per lane, write reads two per lane). Meow.
static void recv_pass(hls::burst_maxi<pinrec::SlotBeat> field_wr0, hls::burst_maxi<pinrec::SlotBeat> field_wr1,
                      int dst_beat, int transform,
                      hls::stream<FftBeat>& from0, hls::stream<FftBeat>& from1, hls::stream<FftBeat>& from2,
                      hls::stream<FftBeat>& from3, hls::stream<FftBeat>& from4, hls::stream<FftBeat>& from5,
                      hls::stream<FftBeat>& from6, hls::stream<FftBeat>& from7) {
recv_bands:
    for (int tr = 0; tr < NUM_BANDS; tr++) {
#pragma HLS DATAFLOW
        float band_URAM[LANES][FRAMES_PER_LANE][GRID];
#pragma HLS ARRAY_PARTITION variable=band_URAM complete dim=1
        // URAM: each lane bank is 4,096 floats, one 4K-deep URAM per ping-pong half (16 in all). In BRAM it took 128
        // BRAM18 (Vivado OOC 5a0f79a). Meow.
#pragma HLS BIND_STORAGE variable=band_URAM type=ram_t2p impl=uram
        recv_band_from_AIE(transform, band_URAM, from0, from1, from2, from3, from4, from5, from6, from7);
        write_band_to_DDR(band_URAM, field_wr0, field_wr1, dst_beat, tr);
    }
}

// One pass: every row of the source region transformed, written transposed to the destination region. send_pass and
// recv_pass are separate processes, each over all 32 bands, coupled only through the AIE, as Geert's mm2s / s2mm.
// One DATAFLOW per band holding both send and recv deadlocked on the card and in co-simulation (cosim_loop.tcl): send
// of band 0 never started while recv waited on the AIE. Meow.
static void efield_pass(const pinrec::SlotBeat* field_rd0, const pinrec::SlotBeat* field_rd1,
                        hls::burst_maxi<pinrec::SlotBeat> field_wr0,
                        hls::burst_maxi<pinrec::SlotBeat> field_wr1, int src_beat, bool src_tiled,
                        int dst_beat, int transform, int scale, float forward_scale,
                        hls::stream<FftBeat>& to0, hls::stream<FftBeat>& to1, hls::stream<FftBeat>& to2,
                        hls::stream<FftBeat>& to3, hls::stream<FftBeat>& to4, hls::stream<FftBeat>& to5,
                        hls::stream<FftBeat>& to6, hls::stream<FftBeat>& to7,
                        hls::stream<FftBeat>& from0, hls::stream<FftBeat>& from1, hls::stream<FftBeat>& from2,
                        hls::stream<FftBeat>& from3, hls::stream<FftBeat>& from4, hls::stream<FftBeat>& from5,
                        hls::stream<FftBeat>& from6, hls::stream<FftBeat>& from7) {
#pragma HLS INLINE off
#pragma HLS DATAFLOW
    // Step 5: the AIE FFT sits between these two, on to_i -> from_i. Meow.
    send_pass(field_rd0, field_rd1, src_beat, src_tiled, transform, scale, forward_scale,
              to0, to1, to2, to3, to4, to5, to6, to7);
    recv_pass(field_wr0, field_wr1, dst_beat, transform, from0, from1, from2, from3, from4, from5, from6, from7);
}

} // namespace efield

// The field solve. field_rd0/1 and field_wr0/1 all point at field_DDR (4 x MATRIX_BEATS beats: RHO, SCRATCH, EX,
// EY); rho in, Ex and Ey out. Two ports each way because one port carries ~12 GB/s and a beat a cycle is 19.2.
// forward_scale = 1/N^2 when dct_normalize (sw_flat's default), else 1. The AIE FFT lanes are to_i / from_i. Meow.
static void efield_CU(const pinrec::SlotBeat* field_rd0, const pinrec::SlotBeat* field_rd1,
                      hls::burst_maxi<pinrec::SlotBeat> field_wr0, hls::burst_maxi<pinrec::SlotBeat> field_wr1,
                      float forward_scale,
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
        efield::efield_pass(field_rd0, field_rd1, field_wr0, field_wr1, spec.src * efield::MATRIX_BEATS, spec.src != efield::RHO,
                            spec.dst * efield::MATRIX_BEATS,
                            spec.transform, spec.scale, forward_scale,
                            to0, to1, to2, to3, to4, to5, to6, to7, from0, from1, from2, from3, from4, from5, from6, from7);
    }
}

} // namespace plalgo

#endif // PL_EFIELD_CU_HPP
