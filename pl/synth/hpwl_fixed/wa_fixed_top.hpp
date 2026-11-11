#ifndef PL_SYNTH_HPWL_FIXED_WA_FIXED_TOP_HPP
#define PL_SYNTH_HPWL_FIXED_WA_FIXED_TOP_HPP

// wa_fixed_top -- one chunk through the fixed beat loop, as hpwl_gradient_CU's compute_pass body does
// it (load tables and positions, beat loop, drain), but fed and drained by streams so the synthesis
// top holds the beat loop's arithmetic and the on-chip arrays and nothing else: no DDR ports, no
// refresh/fold (the harness does those on the host, exactly). float_top.cpp is the same shape around
// the CU's own float stages. Meow.

#include "wa_fixed_hw.hpp"

namespace hpwlfx {

struct PosBeatQ { pos_t v[LANES]; };
template <class Cfg> struct GradBeatQ { ap_int<Cfg::GRAD_BITS> v[LANES]; };

// table_in carries, in order: offset_table_size offsets (27-bit Q.P), lut_size (lo, delta) pairs
// (lo in bits 0..V, delta from bit 40), then NUM_GROUP_ENDS group ends. Meow.
constexpr int LUT_DELTA_LSB = 40;

template <class Cfg>
static void wa_fixed_chunk(hls::stream<pinrec::RecordBeat>& records, hls::stream<PosBeatQ>& pos_in,
                           hls::stream<ap_uint<72>>& table_in, hls::stream<GradBeatQ<Cfg>>& grad_out,
                           int num_slot_beats, int movable_slot_beats, int offset_table_size, int num_beats,
                           int first_fixed_slot, int offset_bits, FixedScalars sc, int64_t& hpwl_sum_q) {
    ONCHIP_ARRAY pos_t pos_URAM[pinrec::BANKS][ROWS_PER_BANK];
#pragma HLS ARRAY_PARTITION variable=pos_URAM complete dim=1
#pragma HLS BIND_STORAGE variable=pos_URAM type=ram_2p impl=uram
    ONCHIP_ARRAY ap_int<Cfg::GRAD_BITS> grad_URAM[pinrec::BANKS][ROWS_PER_BANK];
#pragma HLS ARRAY_PARTITION variable=grad_URAM complete dim=1
#pragma HLS BIND_STORAGE variable=grad_URAM type=ram_2p impl=uram
    ONCHIP_ARRAY pos_t offset_BRAM[LANES][OFFSET_TABLE_MAX];
#pragma HLS ARRAY_PARTITION variable=offset_BRAM complete dim=1
    ONCHIP_ARRAY LutPairQ<Cfg> lut_BRAM[EXP_LOOKUPS][GRAD_LUT_MAX];
#pragma HLS ARRAY_PARTITION variable=lut_BRAM complete dim=1
    int group_end_REG[pinrec::NUM_GROUP_ENDS];
#pragma HLS ARRAY_PARTITION variable=group_end_REG complete dim=0

    // Pin-offset table, one copy per lane (record_gather.hpp's load_offset_table). Meow.
load_offsets:
    for (int i = 0; i < offset_table_size; i++) {
#pragma HLS PIPELINE II=1
        const pos_t value = pos_t(table_in.read());
        for (int lane = 0; lane < LANES; lane++) offset_BRAM[lane][i] = value;
    }
    // exp table as (lo, delta) pairs, one copy per lookup (wa_sums.hpp's load_exp_lut). Meow.
load_lut:
    for (int i = 0; i < sc.lut_size; i++) {
#pragma HLS PIPELINE II=1
        const ap_uint<72> word = table_in.read();
        LutPairQ<Cfg> pair;
        pair.lo = word(Cfg::V, 0);
        pair.delta = word(LUT_DELTA_LSB + Cfg::V - 5, LUT_DELTA_LSB);
        for (int copy = 0; copy < EXP_LOOKUPS; copy++) lut_BRAM[copy][i] = pair;
    }
load_group_ends:
    for (int k = 0; k < pinrec::NUM_GROUP_ENDS; k++) {
#pragma HLS PIPELINE II=1
        group_end_REG[k] = (int)table_in.read();
    }
    // Positions in, gradient zeroed: one slot beat (16 slots, half a row) per cycle (slot_arrays.hpp). Meow.
load_pos_zero_grad:
    for (int b = 0; b < num_slot_beats; b++) {
#pragma HLS PIPELINE II=1
        const PosBeatQ beat = pos_in.read();
        for (int j = 0; j < LANES; j++) {
            const int bank = (b & 1) ? j + LANES : j;
            pos_URAM[bank][b >> 1] = beat.v[j];
            if (b < movable_slot_beats) grad_URAM[bank][b >> 1] = 0;
        }
    }
    beat_loop_fixed<Cfg>(records, num_beats, group_end_REG, pos_URAM, offset_BRAM, offset_bits, lut_BRAM, sc,
                         grad_URAM, first_fixed_slot, hpwl_sum_q);
drain_grad:
    for (int b = 0; b < movable_slot_beats; b++) {
#pragma HLS PIPELINE II=1
        GradBeatQ<Cfg> beat;
        for (int j = 0; j < LANES; j++) beat.v[j] = (b & 1) ? grad_URAM[j + LANES][b >> 1] : grad_URAM[j][b >> 1];
        grad_out.write(beat);
    }
}

} // namespace hpwlfx

#endif // PL_SYNTH_HPWL_FIXED_WA_FIXED_TOP_HPP
