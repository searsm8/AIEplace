#ifndef PL_DENSITY_FORCE_CU_HPP
#define PL_DENSITY_FORCE_CU_HPP

// density_force_CU -- the force gather (#48): one axis's lambda-weighted electrostatic force on every OWNED
// and FILLER slot, streamed in COMBINE's segment walk (each chunk's owned beats, then the filler tail, 16
// lanes per beat) into iteration_update_CU's UPDATE_COMBINE for that axis. The adjoint of bin_density_CU:
// each cell reads up to 16 bins of E and writes one value, so no writes collide.
//
// THE SUM is sw_flat Placer::separable_force ([sw_flat] force_sum = "separable"), in its order, so a chain
// of multiplies and adds gives its bits:
//     F = 0;  for col: { s = 0;  for row: s += oh[row] * E[col][row];  F += ow[col] * s; }
//     force = (lambda * weight) * F
// Every window is padded to 4 x 4 with ow = oh = 0 and E = 0 outside it. The padding is exact: a chain that
// starts at +0 never holds -0 (in round-to-nearest, x + y is -0 only if both are), so adding a +-0 product
// leaves its bits unchanged. A footprint too wide for the window (the slow slots, densrec::fits_window) is
// summed per bank-aligned 4 x 4 tile, each from zero, tile column then tile row, and the tiles added in that
// order. PLAN_48_density_force_20261106.md.
//
// FIELD STORAGE is bin_density_CU's 64-bank layout (bank 8*(col%8) + row%8, address_of), each word a
// rho_word holding the float's bits, so this can run on bin_density_CU's own URAM between iterations' deposits.
// Any window of <= 4 x 4 bins, and any aligned 4 x 4 tile, hits 16 different banks.
//
// LANES: GATHER_LANES = 2 cells per cycle. Each lane reads every bank once per cycle at its own address (a
// constant bank index, so HLS sees exactly two reads per true-dual-port bank), and two windows never need
// more than two ports of a bank: no scheduler, no stall. More lanes need a port arbiter: the read-conflict
// model (host/sw_flat/model/gather_read_model.cpp) gives 3.4-3.7 cells/cycle at 4 lanes in order,
// REPORT_48_density_force_read_conflicts_20261106.md.
//
//   load_field    field_URAM <- field_DDR (this axis's E, col-major), one beat per cycle
//   slow_forces   the wide footprints' forces, tile by tile, into slow_BRAM (ascending slot)
//   walk          per segment, per owned beat: 8 cycles of 2 lanes, the slow ones merged from slow_BRAM;
//                 one force beat per 8 cycles to force_out
// Lanes that are neither a fast cell nor a slow slot (row padding) emit 0. Meow.

#include "modules/bin_density_CU.hpp"

namespace plalgo {

constexpr int GATHER_LANES = 2;                               // cells per cycle (see LANES above)
constexpr int GATHER_STEPS = pinrec::LANES / GATHER_LANES;    // 8 cycles per 16-slot beat
constexpr int SLOW_MAX     = 8192;                            // slow slots; measured <= 4933 on the 44 designs (mms)
constexpr int SLOW_TILES_MAX = 1 << 16;                       // tripcount hint only
static_assert(GATHER_LANES * GATHER_STEPS == pinrec::LANES, "a beat must split evenly over the lanes");

struct SlowForce { uint32_t slot; float force; };

static float word_to_float(rho_word word) {
#pragma HLS INLINE
    union { uint32_t u; float f; } bits;
    bits.u = (uint32_t)word;
    return bits.f;
}
static rho_word float_to_word(float value) {
#pragma HLS INLINE
    union { uint32_t u; float f; } bits;
    bits.f = value;
    return (rho_word)bits.u;
}

// One 4 x 4 window of the separable chain, its corner at (col0, row0); only bins inside the footprint's
// [col_lo, col_hi] x [row_lo, row_hi] count. Returns F before the (lambda * weight) multiply. Meow.
static float window_sum(const Window& w, int col0, int row0, float bin_w, float bin_h,
                        const rho_word field_URAM[NUM_BANKS][BANK_WORDS]) {
#pragma HLS INLINE
    // (1) One read per bank, at the bin of this window that bank owns (the deposit's fill, inverted). A bank
    //     the window does not reach reads address 0, unused, so the address never leaves the bank. Meow.
    float bank_value[NUM_BANKS];
#pragma HLS ARRAY_PARTITION variable=bank_value complete
read_banks:
    for (int b = 0; b < NUM_BANKS; b++) {
#pragma HLS UNROLL
        const int dc = (b / BANK_SIDE - col0) & (BANK_SIDE - 1);
        const int dr = (b % BANK_SIDE - row0) & (BANK_SIDE - 1);
        const bool reached = dc < WINDOW && dr < WINDOW;
        bank_value[b] = word_to_float(field_URAM[b][reached ? address_of(col0 + dc, row0 + dr) : 0]);
    }

    // (2) Per window position: the overlap lengths, clipped at 0 as the golden's (ow > 0 ? ow : 0), and the
    //     field, from its bank (a 64:1 select by the window's corner); 0 outside the footprint. Meow.
    float ow[WINDOW], oh[WINDOW], field[WINDOW][WINDOW];
#pragma HLS ARRAY_PARTITION variable=ow complete
#pragma HLS ARRAY_PARTITION variable=oh complete
#pragma HLS ARRAY_PARTITION variable=field complete dim=0
overlaps:
    for (int j = 0; j < WINDOW; j++) {
#pragma HLS UNROLL
        const int col = col0 + j, row = row0 + j;
        const float ox = overlap_x(w, col, bin_w), oy = overlap_y(w, row, bin_h);
        ow[j] = col >= w.col_lo && col <= w.col_hi && ox > 0.0f ? ox : 0.0f;
        oh[j] = row >= w.row_lo && row <= w.row_hi && oy > 0.0f ? oy : 0.0f;
    }
select_field:
    for (int dc = 0; dc < WINDOW; dc++)
        for (int dr = 0; dr < WINDOW; dr++) {
#pragma HLS UNROLL
            const int col = col0 + dc, row = row0 + dr;
            const bool inside = col >= w.col_lo && col <= w.col_hi && row >= w.row_lo && row <= w.row_hi;
            field[dc][dr] = inside ? bank_value[bank_of(col, row)] : 0.0f;
        }

    // (3) The chain, in separable_force's order: per column a 4-deep multiply-add chain down the rows, then
    //     the column into F. Serial on purpose (bit-exactness, Mark 2026-11-06): 20 multiply-adds deep. Meow.
    float total = 0.0f;
chain_cols:
    for (int dc = 0; dc < WINDOW; dc++) {
#pragma HLS UNROLL
        float column = 0.0f;
    chain_rows:
        for (int dr = 0; dr < WINDOW; dr++) {
#pragma HLS UNROLL
            column += oh[dr] * field[dc][dr];
        }
        total += ow[dc] * column;
    }
    return total;
}

// rho_URAM's load_base walk, carrying float bits: beat `beat` is rows 16k..16k+15 of column col, lanes 0..7
// to address 2k and 8..15 to 2k+1 of bank column col % 8. Two writes per bank per cycle. Meow.
static void load_field(const pinrec::SlotBeat* field_DDR, int grid_bins, rho_word field_URAM[NUM_BANKS][BANK_WORDS]) {
    const int grid_beats = grid_bins * grid_bins / pinrec::LANES;
    const int beats_per_col = grid_bins / pinrec::LANES;
load_field_beats:
    for (int beat = 0, col = 0, k = 0; beat < grid_beats; beat++) {
#pragma HLS LOOP_TRIPCOUNT max=densrec::GRID_MAX*densrec::GRID_MAX/16
#pragma HLS PIPELINE II=1
        const pinrec::SlotBeat in = field_DDR[beat];
        const int addr = (col / BANK_SIDE) * BANK_PITCH + 2 * k;
        for (int bank_col = 0; bank_col < BANK_SIDE; bank_col++)
            for (int bank_row = 0; bank_row < BANK_SIDE; bank_row++)
                if (bank_col == col % BANK_SIDE) {
                    field_URAM[BANK_SIDE * bank_col + bank_row][addr]     = float_to_word(in.v[bank_row]);
                    field_URAM[BANK_SIDE * bank_col + bank_row][addr + 1] = float_to_word(in.v[BANK_SIDE + bank_row]);
                }
        if (++k == beats_per_col) { k = 0; col++; }
    }
}

// The wide footprints, one tile per iteration: few slots, so the loop-carried tile add (II = its latency)
// costs little. Positions by slot number, as deposit_slow fetches them. Meow.
static void slow_forces(const pinrec::SlotBeat* pos_x_DDR, const pinrec::SlotBeat* pos_y_DDR,
                        const densrec::SlowSlot* slow_slots_DDR, int num_slow, const densrec::Footprint* footprints_DDR,
                        int grid_bins, float bin_w, float bin_h, float inv_bin_w, float inv_bin_h, float lambda,
                        const rho_word field_URAM[NUM_BANKS][BANK_WORDS], SlowForce slow_BRAM[SLOW_MAX]) {
slow_slots:
    for (int i = 0; i < num_slow; i++) {
#pragma HLS LOOP_TRIPCOUNT max=SLOW_MAX
        // (1) The slot's position and footprint; its window, unclipped to any tile.
        // (2) Tile column, then tile row (separable_force's order); each tile's chain from zero, added in.
        // (3) The (lambda * weight) multiply, once, as for a fast cell. Meow.
        const densrec::SlowSlot slow = slow_slots_DDR[i];
        const float x = pos_x_DDR[slow.slot / pinrec::LANES].v[slow.slot % pinrec::LANES];
        const float y = pos_y_DDR[slow.slot / pinrec::LANES].v[slow.slot % pinrec::LANES];
        const densrec::Footprint fp = footprints_DDR[slow.footprint];
        const Window w = footprint_window(x, y, fp, grid_bins, inv_bin_w, inv_bin_h);
        const int tile_col_lo = w.col_lo / WINDOW, tile_cols = w.col_hi / WINDOW - tile_col_lo + 1;
        const int tile_row_lo = w.row_lo / WINDOW, tile_rows = w.row_hi / WINDOW - tile_row_lo + 1;
        float total = 0.0f;
    slow_tiles:
        for (int t = 0, tile_col = tile_col_lo, tile_row = tile_row_lo; t < tile_cols * tile_rows; t++) {
#pragma HLS LOOP_TRIPCOUNT max=SLOW_TILES_MAX
#pragma HLS PIPELINE
            total += window_sum(w, WINDOW * tile_col, WINDOW * tile_row, bin_w, bin_h, field_URAM);
            if (++tile_row == tile_row_lo + tile_rows) { tile_row = tile_row_lo; tile_col++; }
        }
        slow_BRAM[i] = SlowForce{slow.slot, (lambda * fp.weight) * total};
    }
}

// COMBINE's walk (iteration_update_CU segment_of): chunk k's owned beats [slot_beat_offset,
// + first_borrowed_slot / 16), then the filler tail. Two lanes per cycle, a beat every GATHER_STEPS. Meow.
static void walk(const pinrec::SlotBeat* pos_x_DDR, const pinrec::SlotBeat* pos_y_DDR,
                 const densrec::FootprintBeat* footprint_idx_DDR, int num_chunks, const pinrec::ChunkDesc* chunks_DDR,
                 int filler_beat_offset, int num_filler_beats, const densrec::Footprint table_BRAM[densrec::FOOTPRINT_TABLE_MAX],
                 const SlowForce slow_BRAM[SLOW_MAX], int num_slow, int grid_bins, float bin_w, float bin_h,
                 float inv_bin_w, float inv_bin_h, float lambda, const rho_word field_URAM[NUM_BANKS][BANK_WORDS],
                 hls::stream<pinrec::SlotBeat>& force_out) {
    int next_slow = 0;
walk_segments:
    for (int seg = 0; seg <= num_chunks; seg++) {
        int base, num_beats;
        if (seg == num_chunks) { base = filler_beat_offset; num_beats = num_filler_beats; }
        else {
            const pinrec::ChunkDesc desc = chunks_DDR[seg];
            base = desc.slot_beat_offset;
            num_beats = desc.first_borrowed_slot / pinrec::LANES;
        }
        pinrec::SlotBeat x_beat, y_beat, out;
        densrec::FootprintBeat idx_beat;
    walk_steps:
        for (int s = 0; s < GATHER_STEPS * num_beats; s++) {
#pragma HLS LOOP_TRIPCOUNT max=GATHER_STEPS*SLOT_BEATS_MAX
#pragma HLS PIPELINE II=1
            // (1) A new beat of positions and footprint indices every GATHER_STEPS cycles; step picks the
            //     two lanes of it this cycle takes.
            // (2) Per lane: a fast cell's window chain (reads all 64 banks once, so two lanes = two ports);
            //     a slow slot's force from slow_BRAM, whose next entry is this slot when it is one (the
            //     list is ascending, as the walk is); anything else 0.
            // (3) The beat leaves on its last step. Meow.
            const int step = s % GATHER_STEPS, beat = base + s / GATHER_STEPS;
            if (step == 0) { x_beat = pos_x_DDR[beat]; y_beat = pos_y_DDR[beat]; idx_beat = footprint_idx_DDR[beat]; }
            const SlowForce slow_candidate[GATHER_LANES] = {slow_BRAM[next_slow < SLOW_MAX ? next_slow : 0],
                                                            slow_BRAM[next_slow + 1 < SLOW_MAX ? next_slow + 1 : 0]};
            int taken = 0;
        walk_lanes:
            for (int k = 0; k < GATHER_LANES; k++) {
#pragma HLS UNROLL
                const int lane = GATHER_LANES * step + k;
                const uint32_t slot = (uint32_t)(beat * pinrec::LANES + lane);
                const uint32_t idx = idx_beat.idx[lane];
                const bool fast = idx != densrec::NO_DEPOSIT;
                const densrec::Footprint fp = table_BRAM[fast ? idx : 0];
                const Window w = footprint_window(x_beat.v[lane], y_beat.v[lane], fp, grid_bins, inv_bin_w, inv_bin_h);
                const float cell = (lambda * fp.weight) * window_sum(w, w.col_lo, w.row_lo, bin_w, bin_h, field_URAM);
                const SlowForce candidate = slow_candidate[taken];
                const bool slow = !fast && next_slow + taken < num_slow && candidate.slot == slot;
                out.v[lane] = fast ? cell : (slow ? candidate.force : 0.0f);
                taken += slow;
            }
            next_slow += taken;
            if (step == GATHER_STEPS - 1) force_out.write(out);
        }
    }
}

static void density_force_CU(
        const pinrec::SlotBeat*        pos_x_DDR,          // [num_slot_beats] slot-major probe x, die frame: the deposit's
        const pinrec::SlotBeat*        pos_y_DDR,
        const densrec::FootprintBeat*  footprint_idx_DDR,  // per slot: table index, or NO_DEPOSIT (slow or nothing)
        const densrec::SlowSlot*       slow_slots_DDR,     // [num_slow] the wide footprints, ascending slot
        int                            num_slow,           // <= SLOW_MAX
        const densrec::Footprint*      footprints_DDR,     // [num_footprints] weight UNSCALED (not the deposit's fixed_scale)
        int                            num_footprints,
        const pinrec::SlotBeat*        field_DDR,          // [bins*bins/16] this axis's E, col-major (bin = col * bins + row)
        int                            grid_bins,
        float                          bin_w,
        float                          bin_h,
        float                          inv_bin_w,
        float                          inv_bin_h,
        float                          lambda,             // density_weight
        int                            num_chunks,
        const pinrec::ChunkDesc*       chunks_DDR,         // [num_chunks] COMBINE's: slot_beat_offset, first_borrowed_slot
        int                            filler_beat_offset,
        int                            num_filler_beats,
        hls::stream<pinrec::SlotBeat>& force_out) {        // one beat per owned / filler beat, COMBINE's order
    // ram_t2p: the two gather lanes take one port each; load_field writes two words per bank per cycle. Meow.
    ONCHIP_ARRAY rho_word field_URAM[NUM_BANKS][BANK_WORDS];
#pragma HLS ARRAY_PARTITION variable=field_URAM complete dim=1
#pragma HLS BIND_STORAGE variable=field_URAM type=ram_t2p impl=uram latency=3
    ONCHIP_ARRAY SlowForce slow_BRAM[SLOW_MAX];
#pragma HLS BIND_STORAGE variable=slow_BRAM type=ram_2p impl=bram
    densrec::Footprint table_BRAM[densrec::FOOTPRINT_TABLE_MAX];   // dual port: one read per lane per cycle

load_table:
    for (int i = 0; i < num_footprints; i++) {
#pragma HLS LOOP_TRIPCOUNT max=densrec::FOOTPRINT_TABLE_MAX
#pragma HLS PIPELINE II=1
        table_BRAM[i] = footprints_DDR[i];
    }
    load_field(field_DDR, grid_bins, field_URAM);
    slow_forces(pos_x_DDR, pos_y_DDR, slow_slots_DDR, num_slow, footprints_DDR, grid_bins, bin_w, bin_h, inv_bin_w, inv_bin_h,
                lambda, field_URAM, slow_BRAM);
    walk(pos_x_DDR, pos_y_DDR, footprint_idx_DDR, num_chunks, chunks_DDR, filler_beat_offset, num_filler_beats, table_BRAM,
         slow_BRAM, num_slow, grid_bins, bin_w, bin_h, inv_bin_w, inv_bin_h, lambda, field_URAM, force_out);
}

} // namespace plalgo

#endif // PL_DENSITY_FORCE_CU_HPP
