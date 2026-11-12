#ifndef PL_SYNTH_HPWL_FIXED_WA_GAMMA_TOP_HPP
#define PL_SYNTH_HPWL_FIXED_WA_GAMMA_TOP_HPP

// wa_gamma_top -- one chunk through the gamma-frame beat loop (wa_gamma_hw.hpp), the shape of
// wa_fixed_top.hpp's wa_fixed_chunk: load tables and positions, beat loop, drain, stream-fed. Differs in
// the 32-bit positions and offsets and the reciprocal seed table it loads. Meow.

#include "wa_fixed_top.hpp"
#include "modules/hpwl_gradient/wa_gamma_hw.hpp"

namespace hpwlfx {

struct PosBeatG { ap_int<GPOS_BITS> v[LANES]; };

// table_in carries, in order: offset_table_size offsets (32-bit Q.P), lut_size (lo, delta) pairs, the
// NUM_GROUP_ENDS group ends, then 2^RECIP_TABLE_BITS seed cells (y0 from bit 0, cell_y0 from bit 32). Meow.
template <class Cfg>
static void wa_gamma_chunk(hls::stream<pinrec::RecordBeat>& records, hls::stream<PosBeatG>& pos_in,
                           hls::stream<ap_uint<72>>& table_in, hls::stream<GradBeatQ<Cfg>>& grad_out,
                           int num_slot_beats, int movable_slot_beats, int offset_table_size, int num_beats,
                           int first_fixed_slot, int offset_bits, GammaScalars sc, int64_t& hpwl_sum_q) {
    using pos_t = ap_int<GPOS_BITS>;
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
    // One seed table copy per reciprocal (8 nets x 2 sides per beat). Meow.
    ONCHIP_ARRAY RecipSeedQ<Cfg> seed_ROM[2 * MAX_NETS_PER_BEAT][1 << RECIP_TABLE_BITS];
#pragma HLS ARRAY_PARTITION variable=seed_ROM complete dim=1
    int group_end_REG[pinrec::NUM_GROUP_ENDS];
#pragma HLS ARRAY_PARTITION variable=group_end_REG complete dim=0

load_offsets:
    for (int i = 0; i < offset_table_size; i++) {
#pragma HLS PIPELINE II=1
        const pos_t value = pos_t(table_in.read());
        for (int lane = 0; lane < LANES; lane++) offset_BRAM[lane][i] = value;
    }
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
load_seeds:
    for (int c = 0; c < (1 << RECIP_TABLE_BITS); c++) {
#pragma HLS PIPELINE II=1
        const ap_uint<72> word = table_in.read();
        RecipSeedQ<Cfg> seed;
        seed.y0 = word(Cfg::F - 1, 0);
        seed.cell_y0 = word(SEED_CELL_Y0_LSB + Cfg::F + RECIP_TABLE_BITS - 1, SEED_CELL_Y0_LSB);
        for (int copy = 0; copy < 2 * MAX_NETS_PER_BEAT; copy++) seed_ROM[copy][c] = seed;
    }
load_pos_zero_grad:
    for (int b = 0; b < num_slot_beats; b++) {
#pragma HLS PIPELINE II=1
        const PosBeatG beat = pos_in.read();
        for (int j = 0; j < LANES; j++) {
            const int bank = (b & 1) ? j + LANES : j;
            pos_URAM[bank][b >> 1] = beat.v[j];
            if (b < movable_slot_beats) grad_URAM[bank][b >> 1] = 0;
        }
    }
    beat_loop_gamma<Cfg>(records, num_beats, group_end_REG, pos_URAM, offset_BRAM, offset_bits, lut_BRAM, seed_ROM, sc,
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

#endif // PL_SYNTH_HPWL_FIXED_WA_GAMMA_TOP_HPP
