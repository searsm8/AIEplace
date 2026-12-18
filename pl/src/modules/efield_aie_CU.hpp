#ifndef PL_EFIELD_AIE_CU_HPP
#define PL_EFIELD_AIE_CU_HPP

// efield_aie_CU -- the electric field (Ex, Ey) from the bin density rho, as efield_CU (modules/efield_CU.hpp), with
// all of its float math moved to the AI Engine (aie/efield_math): the spectral scaling, the DCT/IDCT/IDXST reorders,
// twiddles and sign flip now run on the AIE lane around the FFT. What stays here only moves data:
//   read_band_from_DDR  x2   DDR -> beats FIFOs                                   (efield_CU's, unchanged)
//   route_beats              beats -> the owner lane's beat buffer only, each beat tagged with its bank word
//   split_beats         x8   beat buffer -> the lane link: each beat as 4 pieces of 4 floats, a piece a cycle
//   lane_load_and_send  x8   lane link -> the lane's rows_BRAM in row order; one band behind, rows_BRAM -> its AIE lane,
//                            a line a frame (pl/src/format/field_frame.hpp: 512 beats of two floats, then a header beat)
// The lane links (2026-12-18, #45): route_beats used to copy every 538-bit beat to all 8 lanes' FIFOs, spread along the
// AIE shim, and each lane kept one in 8: placer congestion level 6 in the full design (full_card_6). Now the 538-bit
// wires stay between route_beats, its buffers and the splitters; a lane's link is one piece wide (~139 bits) and half
// busy (256 beats a band step of 2,052 cycles). It keeps up only because a tiled source hands the lanes 4 beats in
// turn; rho was column order (128 beats in a row to one lane) until bin_density_CU drained it in tiles. Meow.
//   recv_band_from_AIE       8 lanes -> band_URAM, each line already in row order
//   write_band_to_DDR        band_URAM -> DDR transposed, in 32 x 32 tiles            (efield_CU's, unchanged)
// Same six passes, same field_DDR regions, same kernel arguments and the same 16 AXI streams as efield_CU; the
// streams are 64-bit (real floats), not 128-bit (cfloat). Meow.

#include "format/field_frame.hpp"
#include "modules/efield_CU.hpp"

namespace plalgo {
namespace efield_aie {

using efield::GRID;
using efield::LANES;
using efield::BAND;
using efield::NUM_BANDS;
using efield::FRAMES_PER_LANE;
using efield::WORDS_PER_ROW;
using efield::POINT_BANKS;
using efield::LANE_FRAME_WORDS;
using efield::BAND_BEATS;
using efield::NUM_PASSES;
using efield::MATRIX_BEATS;

constexpr int DATA_BEATS_PER_FRAME = GRID / 2;                                 // 512 beats of two floats
constexpr int SEND_BEATS_PER_FRAME = DATA_BEATS_PER_FRAME + fieldframe::HEADER_WORDS / 2;   // + the header beat
constexpr int SEND_STEPS           = FRAMES_PER_LANE * SEND_BEATS_PER_FRAME;   // 2,052 a band step
constexpr int ROWS_BANK_WORDS      = 2 * LANE_FRAME_WORDS;
static_assert(fieldframe::POINTS == GRID, "a frame is one line");
static_assert(fieldframe::HEADER_WORDS == 2, "the header is one 64-bit beat");

#ifdef EFIELD_PLAIN_BEAT
struct FieldBeat { ap_uint<64> data; ap_uint<8> keep; ap_uint<1> last; };
#else
typedef qdma_axis<64, 0, 0, 0> FieldBeat;   // one PLIO beat: two words, word 0 in bits 31:0
#endif

#ifndef __SYNTHESIS__
// The offline harness's AIE, as efield::aie_standin: called at the top of recv_band_from_AIE. Meow.
static void (*aie_standin)() = nullptr;
#endif

static inline FieldBeat field_beat(uint32_t word0, uint32_t word1) {
#pragma HLS INLINE
    FieldBeat beat;
    beat.data.range(31, 0)  = word0;
    beat.data.range(63, 32) = word1;
    beat.keep = -1;
    beat.last = 0;   // frames by count, no TLAST, as efield_CU. Meow.
    return beat;
}

// A DDR beat (16 points of one line) in its owner lane's beat buffer, with the word it goes to in that lane's banks.
// Meow.
struct LaneBeat {
    pinrec::SlotBeat beat;
    ap_uint<9> addr;
};

// One piece on a lane link: floats 4 piece .. 4 piece + 3 of a beat, which go to sub-banks 2 piece and 2 piece + 1 of
// both parities at word addr. ~139 bits, a quarter of the beat. Meow.
constexpr int PIECE_FLOATS    = 4;
constexpr int BEAT_PIECES     = pinrec::LANES / PIECE_FLOATS;     // 4
constexpr int LANE_LOAD_BEATS = BAND_BEATS / LANES;               // 256: a lane's 4 lines of the band
constexpr int LANE_PIECES     = LANE_LOAD_BEATS * BEAT_PIECES;    // 1,024 a band step, under its 2,052 cycles
struct LanePiece {
    float v[PIECE_FLOATS];
    ap_uint<9> addr;
    ap_uint<2> piece;
};

// Band step tr's load (tr < NUM_BANDS): each DDR beat of band tr to its owner lane's beat buffer, line r to lane r % 8.
// Point p = 16 word + j sits in parity bank j % 2, sub-bank j / 2, word frame_word + word, so send reads points 2b,
// 2b + 1 from one even and one odd bank. efield_CU's load_beat without the scaling and the reorder (both on the AIE):
// slot j is element j. The source is tiled (rho too), so beats 4m .. 4m + 3 all belong to lane m % 8. Meow.
static void route_beats(hls::stream<pinrec::SlotBeat>& beats_lo, hls::stream<pinrec::SlotBeat>& beats_hi, int tr,
                        hls::stream<LaneBeat> beat_FIFO[LANES]) {
    const int load_beats = tr < NUM_BANDS ? BAND_BEATS : 0;
    const int load_base = (tr & 1) * LANE_FRAME_WORDS;
route_band:
    for (int k = 0; k < load_beats; k++) {
#pragma HLS PIPELINE II=1
#pragma HLS LOOP_TRIPCOUNT max=2048
        // II=1: one beat in, one write to the owner's buffer (the buffers sit beside this process). Meow.
        const bool from_hi = k & 1;
        const int i = (from_hi ? BAND_BEATS / 2 : 0) + (k >> 1);
        const int tile_beat = i % fieldtile::TILE_BEATS;
        const int r    = tile_beat / 2;
        const int word = 2 * (i / fieldtile::TILE_BEATS) + tile_beat % 2;
        LaneBeat token;
        token.beat = from_hi ? beats_hi.read() : beats_lo.read();
        token.addr = load_base + (r / LANES) * WORDS_PER_ROW + word;
        const int owner = r % LANES;
        for (int lane = 0; lane < LANES; lane++)
            if (lane == owner) beat_FIFO[lane].write(token);
    }
}

// One lane's link: its 256 beats of band step tr, each sent as 4 pieces, one a cycle. Placed with route_beats; only the
// piece crosses to the lane. Meow.
static void split_beats(hls::stream<LaneBeat>& beat_FIFO, int tr, hls::stream<LanePiece>& piece_FIFO) {
    const int pieces = tr < NUM_BANDS ? LANE_PIECES : 0;
    LaneBeat held;
split_band:
    for (int n = 0; n < pieces; n++) {
#pragma HLS PIPELINE II=1
#pragma HLS LOOP_TRIPCOUNT max=1024
        // II=1: a beat read every 4th cycle, a piece out every cycle. Meow.
        const int piece = n % BEAT_PIECES;
        if (piece == 0) held = beat_FIFO.read();
        LanePiece out;
        for (int f = 0; f < PIECE_FLOATS; f++) out.v[f] = held.beat.v[PIECE_FLOATS * piece + f];
        out.addr = held.addr;
        out.piece = piece;
        piece_FIFO.write(out);
    }
}

// A piece into the lane's banks: float f is element j = 4 piece + f, bank (j % 2, j / 2). Constant bank indices, each
// bank written only when its piece comes: one write port a bank. Meow.
static inline void store_piece(const LanePiece& in, float rows_BRAM[2][POINT_BANKS][ROWS_BANK_WORDS]) {
#pragma HLS INLINE
    for (int j = 0; j < pinrec::LANES; j++)
        if (j / PIECE_FLOATS == in.piece) rows_BRAM[j & 1][j >> 1][in.addr] = in.v[j % PIECE_FLOATS];
}

// Band step tr for one lane: load its rows of band tr (tr < NUM_BANDS) while sending its frames of band tr - 1
// (tr > 0), as efield_CU's load_and_send. A frame is 512 data beats then the header beat, so a step is 2,052 cycles.
// The pieces arrive when route_beats reaches this lane's lines, so the loop takes one whenever there is one, and any
// still in flight after the last send are taken in load_tail; each carries its own address, so the arrival time never
// changes rows_BRAM. One process a lane, so each lane's control reaches only its own 16 banks: one process for all 128
// missed timing beside the WA mover on wire alone (aie_card_1: 1,568 failing endpoints, 159 after the split). Meow.
template <int LANE>
static void lane_load_and_send(hls::stream<LanePiece>& piece_FIFO, int tr, int transform, int scale,
                               float forward_scale, hls::stream<FieldBeat>& to_lane) {
    // rows_BRAM: 16 banks of 512 x 32 bits, one write (load) and one read (send) each. Meow.
    static float rows_BRAM[2][POINT_BANKS][ROWS_BANK_WORDS];
#pragma HLS ARRAY_PARTITION variable=rows_BRAM complete dim=1
#pragma HLS ARRAY_PARTITION variable=rows_BRAM complete dim=2
#pragma HLS BIND_STORAGE variable=rows_BRAM type=ram_s2p impl=bram
    const bool send = tr > 0;
    const int load_pieces = tr < NUM_BANDS ? LANE_PIECES : 0;
    const int send_base = ((tr + 1) & 1) * LANE_FRAME_WORDS;
    const uint32_t scale_bits = efield::float_bits(forward_scale);
    int frame = 0, b = 0, loaded = 0;
band_steps:
    for (int k = 0; k < SEND_STEPS; k++) {
#pragma HLS PIPELINE II=1
#pragma HLS DEPENDENCE variable=rows_BRAM inter false
#pragma HLS DEPENDENCE variable=rows_BRAM intra false
        // II=1: at most one piece in (4 bank writes) and a 64-bit beat out (2 bank reads). Meow.
        LanePiece piece;
        if (loaded < load_pieces && piece_FIFO.read_nb(piece)) {
            store_piece(piece, rows_BRAM);
            loaded++;
        }
        if (send) {
            // Band row 8 frame + LANE of band tr - 1 is row u of the source matrix. Meow.
            const int u = (tr - 1) * BAND + frame * LANES + LANE;
            const int word = send_base + frame * WORDS_PER_ROW + (b >> 3);
            to_lane.write((b == DATA_BEATS_PER_FRAME)
                ? field_beat(fieldframe::mode_word(transform, scale, u), scale_bits)
                : field_beat(efield::float_bits(rows_BRAM[0][b & 7][word]),
                             efield::float_bits(rows_BRAM[1][b & 7][word])));
        }
        if (b == DATA_BEATS_PER_FRAME) { b = 0; frame++; }
        else b++;
    }
load_tail:
    for (; loaded < load_pieces; loaded++) {
#pragma HLS PIPELINE II=1
#pragma HLS LOOP_TRIPCOUNT max=1024
#pragma HLS DEPENDENCE variable=rows_BRAM inter false
        store_piece(piece_FIFO.read(), rows_BRAM);
    }
}

// ---- recv_band_from_AIE ----
// The band's 32 lines from the 8 lanes, already in row order: beat b holds points 2b and 2b + 1. Meow.
static void recv_band_from_AIE(float band_URAM[LANES][FRAMES_PER_LANE][GRID],
                               hls::stream<FieldBeat>& from0, hls::stream<FieldBeat>& from1,
                               hls::stream<FieldBeat>& from2, hls::stream<FieldBeat>& from3,
                               hls::stream<FieldBeat>& from4, hls::stream<FieldBeat>& from5,
                               hls::stream<FieldBeat>& from6, hls::stream<FieldBeat>& from7) {
#ifndef __SYNTHESIS__
    if (aie_standin) aie_standin();
#endif
recv_beats:
    for (int i = 0; i < FRAMES_PER_LANE * DATA_BEATS_PER_FRAME; i++) {
#pragma HLS PIPELINE II=1
#pragma HLS DEPENDENCE variable=band_URAM inter false   // writes only, each to a distinct element of the band
        // II=1: one beat from every lane, 2 band writes per lane (both ports of the lane's bank). Meow.
        const int frame = i / DATA_BEATS_PER_FRAME, b = i % DATA_BEATS_PER_FRAME;
        FieldBeat beat[LANES];
        beat[0] = from0.read(); beat[1] = from1.read(); beat[2] = from2.read(); beat[3] = from3.read();
        beat[4] = from4.read(); beat[5] = from5.read(); beat[6] = from6.read(); beat[7] = from7.read();
        for (int lane = 0; lane < LANES; lane++) {
            band_URAM[lane][frame][2 * b]     = efield::bits_float(beat[lane].data.range(31, 0));
            band_URAM[lane][frame][2 * b + 1] = efield::bits_float(beat[lane].data.range(63, 32));
        }
    }
}

// The AIE-facing half of a pass, as efield_CU's send_pass. Meow.
static void send_pass(const pinrec::SlotBeat* field_rd0, const pinrec::SlotBeat* field_rd1, int src_beat,
                      int transform, int scale, float forward_scale,
                      hls::stream<FieldBeat>& to0, hls::stream<FieldBeat>& to1, hls::stream<FieldBeat>& to2,
                      hls::stream<FieldBeat>& to3, hls::stream<FieldBeat>& to4, hls::stream<FieldBeat>& to5,
                      hls::stream<FieldBeat>& to6, hls::stream<FieldBeat>& to7) {
send_bands:
    for (int tr = 0; tr <= NUM_BANDS; tr++) {
#pragma HLS DATAFLOW
        hls::stream<pinrec::SlotBeat> beats_lo_FIFO("beats_lo_FIFO"), beats_hi_FIFO("beats_hi_FIFO");
#pragma HLS STREAM variable=beats_lo_FIFO depth=4
#pragma HLS STREAM variable=beats_hi_FIFO depth=4
        efield::read_band_from_DDR(field_rd0, src_beat, tr, 0, beats_lo_FIFO);
        efield::read_band_from_DDR(field_rd1, src_beat, tr, 1, beats_hi_FIFO);
        // beat_FIFO: 4 deep, a lane's whole turn of 4 beats, so route_beats never waits on a splitter. piece_FIFO:
        // the lane link. Meow.
        hls::stream<LaneBeat> beat_FIFO[LANES];
#pragma HLS STREAM variable=beat_FIFO depth=4
        hls::stream<LanePiece> piece_FIFO[LANES];
#pragma HLS STREAM variable=piece_FIFO depth=4
        route_beats(beats_lo_FIFO, beats_hi_FIFO, tr, beat_FIFO);
        split_beats(beat_FIFO[0], tr, piece_FIFO[0]);
        split_beats(beat_FIFO[1], tr, piece_FIFO[1]);
        split_beats(beat_FIFO[2], tr, piece_FIFO[2]);
        split_beats(beat_FIFO[3], tr, piece_FIFO[3]);
        split_beats(beat_FIFO[4], tr, piece_FIFO[4]);
        split_beats(beat_FIFO[5], tr, piece_FIFO[5]);
        split_beats(beat_FIFO[6], tr, piece_FIFO[6]);
        split_beats(beat_FIFO[7], tr, piece_FIFO[7]);
        lane_load_and_send<0>(piece_FIFO[0], tr, transform, scale, forward_scale, to0);
        lane_load_and_send<1>(piece_FIFO[1], tr, transform, scale, forward_scale, to1);
        lane_load_and_send<2>(piece_FIFO[2], tr, transform, scale, forward_scale, to2);
        lane_load_and_send<3>(piece_FIFO[3], tr, transform, scale, forward_scale, to3);
        lane_load_and_send<4>(piece_FIFO[4], tr, transform, scale, forward_scale, to4);
        lane_load_and_send<5>(piece_FIFO[5], tr, transform, scale, forward_scale, to5);
        lane_load_and_send<6>(piece_FIFO[6], tr, transform, scale, forward_scale, to6);
        lane_load_and_send<7>(piece_FIFO[7], tr, transform, scale, forward_scale, to7);
    }
}

// The DDR-facing half, as efield_CU's recv_pass. Meow.
static void recv_pass(hls::burst_maxi<pinrec::SlotBeat> field_wr0, hls::burst_maxi<pinrec::SlotBeat> field_wr1,
                      int dst_beat,
                      hls::stream<FieldBeat>& from0, hls::stream<FieldBeat>& from1, hls::stream<FieldBeat>& from2,
                      hls::stream<FieldBeat>& from3, hls::stream<FieldBeat>& from4, hls::stream<FieldBeat>& from5,
                      hls::stream<FieldBeat>& from6, hls::stream<FieldBeat>& from7) {
recv_bands:
    for (int tr = 0; tr < NUM_BANDS; tr++) {
#pragma HLS DATAFLOW
        float band_URAM[LANES][FRAMES_PER_LANE][GRID];
#pragma HLS ARRAY_PARTITION variable=band_URAM complete dim=1
#pragma HLS BIND_STORAGE variable=band_URAM type=ram_t2p impl=uram
        recv_band_from_AIE(band_URAM, from0, from1, from2, from3, from4, from5, from6, from7);
        efield::write_band_to_DDR(band_URAM, field_wr0, field_wr1, dst_beat, tr);
    }
}

static void efield_pass(const pinrec::SlotBeat* field_rd0, const pinrec::SlotBeat* field_rd1,
                        hls::burst_maxi<pinrec::SlotBeat> field_wr0, hls::burst_maxi<pinrec::SlotBeat> field_wr1,
                        int src_beat, int dst_beat, int transform, int scale, float forward_scale,
                        hls::stream<FieldBeat>& to0, hls::stream<FieldBeat>& to1, hls::stream<FieldBeat>& to2,
                        hls::stream<FieldBeat>& to3, hls::stream<FieldBeat>& to4, hls::stream<FieldBeat>& to5,
                        hls::stream<FieldBeat>& to6, hls::stream<FieldBeat>& to7,
                        hls::stream<FieldBeat>& from0, hls::stream<FieldBeat>& from1, hls::stream<FieldBeat>& from2,
                        hls::stream<FieldBeat>& from3, hls::stream<FieldBeat>& from4, hls::stream<FieldBeat>& from5,
                        hls::stream<FieldBeat>& from6, hls::stream<FieldBeat>& from7) {
#pragma HLS INLINE off
#pragma HLS DATAFLOW
    send_pass(field_rd0, field_rd1, src_beat, transform, scale, forward_scale,
              to0, to1, to2, to3, to4, to5, to6, to7);
    recv_pass(field_wr0, field_wr1, dst_beat, from0, from1, from2, from3, from4, from5, from6, from7);
}

} // namespace efield_aie

// The field solve with the AIE doing the math; arguments as efield_CU. forward_scale travels in each frame's
// header to the AIE's spectral_scale. Meow.
static void efield_aie_CU(const pinrec::SlotBeat* field_rd0, const pinrec::SlotBeat* field_rd1,
                          hls::burst_maxi<pinrec::SlotBeat> field_wr0, hls::burst_maxi<pinrec::SlotBeat> field_wr1,
                          float forward_scale,
                          hls::stream<efield_aie::FieldBeat>& to0, hls::stream<efield_aie::FieldBeat>& to1,
                          hls::stream<efield_aie::FieldBeat>& to2, hls::stream<efield_aie::FieldBeat>& to3,
                          hls::stream<efield_aie::FieldBeat>& to4, hls::stream<efield_aie::FieldBeat>& to5,
                          hls::stream<efield_aie::FieldBeat>& to6, hls::stream<efield_aie::FieldBeat>& to7,
                          hls::stream<efield_aie::FieldBeat>& from0, hls::stream<efield_aie::FieldBeat>& from1,
                          hls::stream<efield_aie::FieldBeat>& from2, hls::stream<efield_aie::FieldBeat>& from3,
                          hls::stream<efield_aie::FieldBeat>& from4, hls::stream<efield_aie::FieldBeat>& from5,
                          hls::stream<efield_aie::FieldBeat>& from6, hls::stream<efield_aie::FieldBeat>& from7) {
passes:
    for (int pass = 0; pass < efield::NUM_PASSES; pass++) {
        const efield::PassSpec spec = efield::pass_spec(pass);
        efield_aie::efield_pass(field_rd0, field_rd1, field_wr0, field_wr1, spec.src * efield::MATRIX_BEATS,
                                spec.dst * efield::MATRIX_BEATS, spec.transform, spec.scale,
                                forward_scale, to0, to1, to2, to3, to4, to5, to6, to7,
                                from0, from1, from2, from3, from4, from5, from6, from7);
    }
}

} // namespace plalgo

#endif // PL_EFIELD_AIE_CU_HPP
