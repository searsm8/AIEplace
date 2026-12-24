#ifndef PL_HPWL_GRADIENT_FIXED_PASSES_HPP
#define PL_HPWL_GRADIENT_FIXED_PASSES_HPP

// fixed_passes -- hpwl_gradient_CU's on-chip tables and slot passes in the R24 build (PL_WA_FIXED, #45): the
// two format converters at the CU's edges, the table loads, and load / refresh / fold / drain in integers.
// The beat loop's arithmetic is wa_gamma_hw.hpp's. Where each format boundary sits and why:
// REPORT_45_cu_r24_20261112.md section 1. In short:
//   in    positions (float, written by the update CUs) -> floor(v 2^P), here; everything static (offsets,
//         macro-pin offsets, fixed-pin slots, the exp table) arrives already in fixed from the host
//   out   gradient Q.24 -> float, round to nearest even, per slot; HPWL stays int64
// The structure is the float passes' (slot_arrays.hpp, slot_passes.hpp), with their timing lessons kept:
// the position load is a DATAFLOW of a DDR reader and a read_nb writer, and adder outputs pass a register
// before the URAM write ports. Meow.

#include "format/wa_fixed_scalars.hpp"
#include "modules/hpwl_gradient/slot_passes.hpp"
#include "modules/hpwl_gradient/wa_gamma_hw.hpp"

namespace plalgo {

// R24n36: R24 with every slot word saturated at 36 bits (the model's node_bits = 36). At 48 bits (R24 unbounded)
// a 32K-row bank could not pack two words per 72-bit URAM row: 330 URAM + 592 RAMB36 routed (build B, 2026-11-13);
// at 36 it packs as float's 32-bit words do. PL_SLOT_BITS=32 (R24n32): the U55C's, wa_fixed_scalars.hpp. Meow.
using R24Cfg      = hpwlfx::GammaCfg<24, PL_SLOT_BITS>;
using pos_q_t     = ap_int<hpwlfx::GPOS_BITS>;   // a pin or node position, Q.P
// pos_URAM and grad_URAM words. pos_URAM holds Q.P positions sign-extended, and the fold's running sums
// once the beat loop is done (as the float CU reuses it), so it takes the gradient's width. Meow.
using slot_word_t = ap_int<R24Cfg::GRAD_BITS>;
static_assert(R24Cfg::GRAD_BITS >= hpwlfx::GPOS_BITS, "pos_URAM's word must hold a position");
constexpr int RECIP_CELLS = 1 << hpwlfx::RECIP_TABLE_BITS;
constexpr int RECIP_COPIES = 2 * pinrec::MAX_NETS_PER_BEAT;   // one per reciprocal: 8 nets x 2 sides per beat

static inline uint32_t float_word(float value) {
#pragma HLS INLINE
    union { float f; uint32_t u; } bits;
    bits.f = value;
    return bits.u;
}
static inline float word_float(uint32_t word) {
#pragma HLS INLINE
    union { float f; uint32_t u; } bits;
    bits.u = word;
    return bits.f;
}

// floor(value 2^P), the model's to_fixed: the significand shifted by (exponent + P), and an arithmetic right
// shift floors a negative value too. A position whose Q.P needs more than 32 bits stops the model's run
// (its headroom check), so the left shift is at most 7. A slot that no record reads may hold anything:
// macro-pin slots are NaN in DDR until refresh overwrites them, so the width check skips non-finite words. Meow.
static inline pos_q_t float_to_fixed(uint32_t word, int pos_frac) {
#pragma HLS INLINE
    const int biased = (word >> 23) & 0xFF;
    const ap_int<25> magnitude = ap_int<25>((biased ? 0x800000u : 0u) | (word & 0x7FFFFFu));
    const ap_int<25> significand = (word >> 31) ? ap_int<25>(-magnitude) : magnitude;
    const int shift = (biased ? biased : 1) - 150 + pos_frac;   // value 2^P = significand 2^shift
    HPWLFX_WIDTH(biased == 0xFF || shift < 8);
    if (shift >= 0) return pos_q_t(ap_int<hpwlfx::GPOS_BITS>(significand) << ap_uint<3>(shift));
    const ap_uint<5> right = -shift > 31 ? 31 : -shift;
#if PL_WA_FIXED_MUTANT == 1   // mutant: round to nearest instead of floor; the fixed gate must catch it. Meow.
    return pos_q_t((ap_int<hpwlfx::GPOS_BITS + 1>(significand) + (ap_int<hpwlfx::GPOS_BITS + 1>(1) << (right - 1))) >> right);
#else
    return pos_q_t(significand >> right);
#endif
}

// (float)(g 2^-24) rounded to nearest, ties to even: the model's (float)ldexp((double)g, -24). The magnitude
// is normalized (its leading one to bit 47), the top 24 bits are the significand and the rest rounds it.
// Every |g| >= 2^-24 is a normal float, so no subnormal case. Meow.
static inline float fixed_to_float(slot_word_t g) {
#pragma HLS INLINE
    constexpr int GW = R24Cfg::GRAD_BITS;
    const bool negative = g < 0;
    const ap_uint<GW> magnitude = negative ? ap_uint<GW>(-g) : ap_uint<GW>(g);
    if (magnitude == 0) return 0.0f;
    int msb = 0;
    for (int b = 0; b < GW; b++)
        if (magnitude[b]) msb = b;
    const ap_uint<GW> normalized = magnitude << (GW - 1 - msb);
    const ap_uint<24> kept = normalized >> (GW - 24);
    const ap_uint<GW - 24> rest = normalized;
    const ap_uint<GW - 24> half = ap_uint<GW - 24>(1) << (GW - 25);
#if PL_WA_FIXED_MUTANT == 2   // mutant: truncate instead of rounding. Meow.
    const bool round_up = false;
#else
    const bool round_up = rest > half || (rest == half && kept[0]);
#endif
    ap_uint<25> significand = ap_uint<25>(kept) + round_up;
    int biased = msb - R24Cfg::W + 127;   // the leading one's weight is 2^(msb - 24)
    if (significand[24]) { significand >>= 1; biased++; }
    const uint32_t word = (uint32_t(negative) << 31) | (uint32_t(biased) << 23) | (uint32_t(significand) & 0x7FFFFFu);
    return word_float(word);
}

// The Newton reciprocal's seed table, the model's recip = newton at recip_table_bits 10 and F = 28: y0 =
// floor(2^F / mid), mid the cell's centre, and cell * y0 (stage C multiplies only the bits below the cell).
// A compile-time constant: (1 / mid) * 2^F is the model's ldexp(1 / mid, F) exactly. Meow.
struct RecipSeedTable {
    uint32_t y0[RECIP_CELLS];
    uint64_t cell_y0[RECIP_CELLS];
    constexpr RecipSeedTable() : y0(), cell_y0() {
        for (int cell = 0; cell < RECIP_CELLS; cell++) {
            const double mid = 1.0 + (cell + 0.5) / (double)RECIP_CELLS;
            const uint32_t seed = (uint32_t)((1.0 / mid) * (double)(1 << R24Cfg::F));
            y0[cell] = seed;
            cell_y0[cell] = (uint64_t)cell * seed;
        }
    }
};
static constexpr RecipSeedTable RECIP_SEEDS{};

// One copy per concurrent reciprocal. Meow.
static void load_recip_seeds(hpwlfx::RecipSeedQ<R24Cfg> seed_ROM[RECIP_COPIES][RECIP_CELLS]) {
    // Copy the constant seed table into its 16 copies. Meow.
load_seeds:
    for (int cell = 0; cell < RECIP_CELLS; cell++) {
#pragma HLS PIPELINE II=1
        hpwlfx::RecipSeedQ<R24Cfg> seed;
        seed.y0 = RECIP_SEEDS.y0[cell];
        seed.cell_y0 = RECIP_SEEDS.cell_y0[cell];
        for (int copy = 0; copy < RECIP_COPIES; copy++) seed_ROM[copy][cell] = seed;
    }
}

// The host's exp table lo[i] = round(exp(-0.05 i) 2^24) -> (lo, lo[i] - lo[i+1]) pairs, one copy per lookup,
// as load_exp_lut pairs the float table. Meow.
static void load_exp_lut_fixed(const int32_t* exp_lut_DDR, int lut_size, hpwlfx::LutPairQ<R24Cfg> lut_BRAM[EXP_LOOKUPS][GRAD_LUT_MAX]) {
#ifndef __SYNTHESIS__
    if (lut_size > GRAD_LUT_MAX) { std::fprintf(stderr, "load_exp_lut_fixed: lut_size %d > GRAD_LUT_MAX %d\n", lut_size, GRAD_LUT_MAX); std::abort(); }
#endif
    ap_uint<R24Cfg::V + 1> prev = 0;
    // Copy the exp table DDR -> BRAM, each entry with its step to the next: one read per lookup. Meow.
load_lut_fixed:
    for (int i = 0; i < lut_size; i++) {
#pragma HLS PIPELINE II=1
        const ap_uint<R24Cfg::V + 1> lo = exp_lut_DDR[i];
        if (i > 0) {
            hpwlfx::LutPairQ<R24Cfg> pair;
            pair.lo = prev;
            pair.delta = prev - lo;
            for (int copy = 0; copy < EXP_LOOKUPS; copy++) lut_BRAM[copy][i - 1] = pair;
        }
        prev = lo;
    }
    hpwlfx::LutPairQ<R24Cfg> last;   // never read past the table: lut_index clamps there and a = 0. Meow.
    last.lo = prev;
    last.delta = 0;
    for (int copy = 0; copy < EXP_LOOKUPS; copy++) lut_BRAM[copy][lut_size - 1] = last;
}

// The host's Q.P pin offsets, one copy per lane. Meow.
static void load_offset_table_fixed(const int32_t* offset_table_DDR, int offset_table_size, pos_q_t offset_BRAM[pinrec::LANES][OFFSET_TABLE_MAX]) {
    // Copy the pin-offset table DDR -> BRAM, once per lane. Meow.
load_offsets_fixed:
    for (int i = 0; i < offset_table_size; i++) {
#pragma HLS PIPELINE II=1
        const pos_q_t value = offset_table_DDR[i];
        for (int lane = 0; lane < pinrec::LANES; lane++) offset_BRAM[lane][i] = value;
    }
}

// FIFO -> pos_URAM, converting: movable and borrowed slots arrive as floats; the fixed-pin slots (from
// first_fixed_slot, beat-aligned) are the host's Q.P words, written as they are. read_nb, as write_pos_slots. Meow.
static void write_pos_slots_fixed(hls::stream<pinrec::SlotBeat>& beats, int num_slot_beats, int movable_slot_beats, int pos_frac,
                                  slot_word_t pos_URAM[pinrec::BANKS][ROWS_PER_BANK]) {
    int b = 0;
write_pos_slots_fixed:
    while (b < num_slot_beats) {
#pragma HLS PIPELINE II=1
        pinrec::SlotBeat beat;
        if (beats.read_nb(beat)) {
            const bool fixed_pins = b >= movable_slot_beats;
            for (int j = 0; j < pinrec::LANES; j++) {
                const uint32_t word = float_word(beat.v[j]);
                const slot_word_t value = fixed_pins ? pos_q_t(ap_int<32>(word)) : float_to_fixed(word, pos_frac);
                if (b & 1) pos_URAM[j + pinrec::LANES][b >> 1] = value;
                else       pos_URAM[j][b >> 1] = value;
            }
            b++;
        }
    }
}

// zero_grad_slots in integers: a whole row per cycle, row and enable registered before the URAMs. Meow.
static void zero_grad_slots_fixed(int movable_slot_beats, slot_word_t grad_URAM[pinrec::BANKS][ROWS_PER_BANK]) {
#if PL_SLOT_BITS == 32
    // Two slot rows share one 64-bit URAM word: clear whole words, or each write becomes a read-modify-write (II = 2).
    // This may also clear rows past the last movable slot; the scatter, fold and drain never use those. Meow.
zero_grad_words_fixed:
    for (int word = 0; word < (movable_slot_beats + 3) / 4; word++) {
#pragma HLS PIPELINE II=1
        const int word_reg = pipe_reg(word);
        for (int bank = 0; bank < pinrec::BANKS; bank++) {
            grad_URAM[bank][2 * word_reg] = 0;
            grad_URAM[bank][2 * word_reg + 1] = 0;
        }
    }
#else
zero_grad_slots_fixed:
    for (int row = 0; row < (movable_slot_beats + 1) / 2; row++) {
#pragma HLS PIPELINE II=1
        const int  row_reg       = pipe_reg(row);
        const bool upper_movable = pipe_reg(2 * row + 1 < movable_slot_beats);
        for (int j = 0; j < pinrec::LANES; j++) {
            grad_URAM[j][row_reg] = 0;
            if (upper_movable) grad_URAM[j + pinrec::LANES][row_reg] = 0;
        }
    }
#endif
}

// load_pos_zero_grad with the position converter: reader, converting writer and zeroer as a DATAFLOW. Meow.
static void load_pos_zero_grad_fixed(const pinrec::SlotBeat* pos_DDR, int num_slot_beats, int movable_slot_beats, int pos_frac,
                                     slot_word_t pos_URAM[pinrec::BANKS][ROWS_PER_BANK],
                                     slot_word_t grad_URAM[pinrec::BANKS][ROWS_PER_BANK]) {
#pragma HLS DATAFLOW
    hls::stream<pinrec::SlotBeat> slot_beats;
#pragma HLS STREAM variable=slot_beats depth=4
    read_slot_beats(pos_DDR, num_slot_beats, slot_beats);
    write_pos_slots_fixed(slot_beats, num_slot_beats, movable_slot_beats, pos_frac, pos_URAM);
    zero_grad_slots_fixed(movable_slot_beats, grad_URAM);
}

// refresh_macro_pins in integers: pin = floor(macro 2^P) + floor(offset 2^P), the model's order (lane_parts),
// the offsets already Q.P from the host. Meow.
static void refresh_macro_pins_fixed(const pinrec::MacroBeat* macro_beats_DDR, const pinrec::SlotBeat* macro_offsets_DDR,
                                     int num_macro_beats, slot_word_t pos_URAM[pinrec::BANKS][ROWS_PER_BANK]) {
    // Set each macro pin's position to its macro's position plus the pin's offset: up to 16 pins of one macro per beat. Meow.
refresh_macros_fixed:   // reads macro slots, writes macro-pin slots: disjoint, so no carried dependence
    for (int t = 0; t < num_macro_beats; t++) {
#pragma HLS PIPELINE II=1
#pragma HLS DEPENDENCE variable=pos_URAM inter false
        const pinrec::MacroBeat beat = macro_beats_DDR[t];
        const pinrec::SlotBeat  lane_offset = macro_offsets_DDR[t];
        if (beat.macro_slot == pinrec::MACRO_BEAT_SKIP) continue;
        const pos_q_t macro_pos = pos_q_t(pos_URAM[beat.macro_slot % pinrec::BANKS][beat.macro_slot / pinrec::BANKS]);
        slot_word_t pin_pos[pinrec::LANES];
#pragma HLS ARRAY_PARTITION variable=pin_pos complete
        for (int lane = 0; lane < pinrec::LANES; lane++) {
            const pos_q_t lane_pos = macro_pos + pos_q_t(ap_int<32>(float_word(lane_offset.v[lane])));
            pin_pos[lane] = pipe_reg(slot_word_t(lane_pos));   // adder -> register -> URAM, as the float refresh. Meow.
        }
        for (int bank = 0; bank < pinrec::BANKS; bank++) {
            const int lane = bank % pinrec::LANES;
            const bool upper = (beat.pin_row[lane] & pinrec::MACRO_ROW_UPPER) != 0;
            if ((beat.lane_valid >> lane & 1) && upper == (bank >= pinrec::LANES))
                pos_URAM[bank][beat.pin_row[lane] & pinrec::MACRO_ROW_MASK] = pin_pos[lane];
        }
    }
}

// fold_macro_pins in integers: exact, so the tree's order is free and equals the model's scatter_fold. The
// running sum stays in acc_URAM (the caller's pos_URAM) under MACRO_FOLD_DISTANCE, as the float fold. Meow.
static void fold_macro_pins_fixed(const pinrec::MacroBeat* macro_beats_DDR, int num_macro_beats,
                                  slot_word_t grad_URAM[pinrec::BANKS][ROWS_PER_BANK],
                                  slot_word_t acc_URAM[pinrec::BANKS][ROWS_PER_BANK]) {
    // Sum each macro's pin gradients into the macro's gradient: the macro moves as one body. Meow.
fold_macros_fixed:
    for (int t = 0; t < num_macro_beats; t++) {
#pragma HLS PIPELINE II=1
#pragma HLS DEPENDENCE variable=grad_URAM inter false
#pragma HLS DEPENDENCE variable=acc_URAM type=inter direction=RAW distance=pinrec::MACRO_FOLD_DISTANCE dependent=true
        const pinrec::MacroBeat beat = macro_beats_DDR[t];
        if (beat.macro_slot == pinrec::MACRO_BEAT_SKIP) continue;
        slot_word_t bank_grad[pinrec::BANKS];
#pragma HLS ARRAY_PARTITION variable=bank_grad complete
        for (int bank = 0; bank < pinrec::BANKS; bank++)
            bank_grad[bank] = grad_URAM[bank][beat.pin_row[bank % pinrec::LANES] & pinrec::MACRO_ROW_MASK];
        // The 16 pins summed 4 bits wider than a slot word, so the tree never wraps; the sum then saturates into
        // the word, as every slot-array write does (the model's node_bits). Meow.
        using tree_t = ap_int<R24Cfg::GRAD_BITS + 4>;
        tree_t level[pinrec::LANES];
#pragma HLS ARRAY_PARTITION variable=level complete
        for (int lane = 0; lane < pinrec::LANES; lane++) {
            const bool upper = (beat.pin_row[lane] & pinrec::MACRO_ROW_UPPER) != 0;
            level[lane] = !(beat.lane_valid >> lane & 1) ? tree_t(0) : tree_t(bank_grad[upper ? lane + pinrec::LANES : lane]);
        }
        for (int width = pinrec::LANES / 2; width >= 1; width /= 2)
            for (int i = 0; i < width; i++) level[i] = level[2 * i] + level[2 * i + 1];
        const int macro_bank = beat.macro_slot % pinrec::BANKS, macro_row = beat.macro_slot / pinrec::BANKS;
        const slot_word_t beat_sum = hpwlfx::saturate_add<R24Cfg::GRAD_BITS>(level[0], ap_int<1>(0));
        const slot_word_t acc_plus_beat = hpwlfx::saturate_add<R24Cfg::GRAD_BITS>(acc_URAM[macro_bank][macro_row], level[0]);
        const slot_word_t sum = pipe_reg((beat.flags & pinrec::MACRO_BEAT_FIRST) ? beat_sum : acc_plus_beat);
        if (beat.flags & pinrec::MACRO_BEAT_LAST) grad_URAM[macro_bank][macro_row] = sum;
        else                                       acc_URAM[macro_bank][macro_row] = sum;
    }
}

// grad_URAM (Q.24) -> float -> DDR, one beat per cycle: the output converter. Meow.
static void drain_grad_fixed(const slot_word_t grad_URAM[pinrec::BANKS][ROWS_PER_BANK], int num_slot_beats, pinrec::SlotBeat* grad_DDR) {
drain_slots_fixed:
    for (int b = 0; b < num_slot_beats; b++) {
#pragma HLS PIPELINE II=1
        pinrec::SlotBeat beat;
        for (int j = 0; j < pinrec::LANES; j++)
            beat.v[j] = fixed_to_float((b & 1) ? grad_URAM[j + pinrec::LANES][b >> 1] : grad_URAM[j][b >> 1]);
        grad_DDR[b] = beat;
    }
}

} // namespace plalgo

#endif // PL_HPWL_GRADIENT_FIXED_PASSES_HPP
