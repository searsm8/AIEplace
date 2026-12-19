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
// leaves its bits unchanged -- which is also why a term whose ow or oh is not > 0 may be skipped. A footprint
// too wide for the window (the slow slots, densrec::fits_window) is summed per bank-aligned 4 x 4 tile, each
// from zero, tile column then tile row, and the tiles added in that order. PLAN_48_density_force_20261106.md.
//
// FIELD IN DDR is efield_CU's 32 x 32 tiles (format/field_tiles.hpp); grid_bins must be a multiple of 32.
// FIELD STORAGE is bin_density_CU's 64-bank layout (bank 8*(col%8) + row%8, address_of), each word a
// rho_word holding the float's bits, so it runs on bin_density_CU's own URAM between deposits.
//
// BANK COLUMNS (#48 step 4, 2026-11-14): as the deposit's units, every read stays in the bank column (col % 8)
// that holds it. A window column lives in one bank column, so the inner sum s of each window column is formed
// beside its 8 banks; only those sums cross to the lane that adds them in. The 2-lane gather it replaces read
// all 64 banks per lane through 64:1 selects. The region, one quad (a cell per lane) per cycle:
//   slow_feeder     the slow slots' forces (slow_forces, before the region) to per-lane streams, ascending
//   gather_prepare  COMBINE's walk; per lane its window, ow, oh, lambda * weight, or a slow / zero value
//   gather_column   x 8, one per bank column: its 8 field banks, per lane the column sum; 1 cycle a quad, 2 on a conflict
//   gather_finish   per lane F = sum ow * s in column order, times lambda * weight; one beat per 4 quads
// HANDOFF_48_bin_density_routed_20261112.md "Step 4". The 8 column processes (#45, 2026-11-30) replace one pipeline
// over all 64 banks, whose stall and exit had to reach every bank column at once (placer_pl try 8: the gather led
// the worst congestion window); each now runs on its own control beside its banks, as the deposit's drain. Meow.

#include "format/field_tiles.hpp"
#include "modules/bin_density_CU.hpp"

namespace plalgo {

constexpr int GATHER_LANES = 4;                               // cells per quad
constexpr int GATHER_STEPS = pinrec::LANES / GATHER_LANES;    // 4 quads per 16-slot beat
constexpr int SLOW_MAX     = 8192;                            // slow slots; measured <= 4933 on the 44 designs (mms)
constexpr int SLOW_TILES_MAX = 1 << 16;                       // tripcount hint only
constexpr int FIELD_PORTS  = 2;                               // a URAM bank is true dual port
constexpr int GATHER_FINISH_DEPTH = 64;                       // > the columns' latency in quads, so prepare never waits on finish
static_assert(GATHER_LANES * GATHER_STEPS == pinrec::LANES, "a beat must split evenly over the lanes");
static_assert(GATHER_LANES == 2 * FIELD_PORTS, "a conflicting quad is two halves of two lanes");

struct SlowForce { uint32_t slot; float force; };
constexpr uint32_t SLOW_SENTINEL = 0xFFFFFFFFu;               // ends a lane's slow stream: matches no slot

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
// [col_lo, col_hi] x [row_lo, row_hi] count. Returns F before the (lambda * weight) multiply. The reference form:
// the co-sim bench and the harnesses use it; the device uses tile_sum and the column units. Meow.
static float window_sum(const Window& w, int col0, int row0, float bin_w, float bin_h,
                        const rho_word field_URAM[NUM_BANKS][BANK_WORDS]) {
    float total = 0.0f;
    for (int dc = 0; dc < WINDOW; dc++) {
        const int col = col0 + dc;
        const float ox = overlap_x(w, col, bin_w);
        const float ow = col >= w.col_lo && col <= w.col_hi && ox > 0.0f ? ox : 0.0f;
        float column = 0.0f;
        for (int dr = 0; dr < WINDOW; dr++) {
            const int row = row0 + dr;
            const float oy = overlap_y(w, row, bin_h);
            const float oh = row >= w.row_lo && row <= w.row_hi && oy > 0.0f ? oy : 0.0f;
            const bool inside = col >= w.col_lo && col <= w.col_hi && row >= w.row_lo && row <= w.row_hi;
            column += oh * (inside ? word_to_float(field_URAM[bank_of(col, row)][address_of(col, row)]) : 0.0f);
        }
        total += ow * column;
    }
    return total;
}

// window_sum for a bank-aligned tile, corner (4 tile_col, 4 tile_row), its field read from field_DDR (efield_CU's
// tiles): the tile's 4 rows sit in one beat of each of its 4 columns, lanes row0 % 16 .. + 3. These are the floats
// load_field copies into the banks, so the bits are the same. Reading DDR, not the banks, keeps slow_forces off the 64
// banks: in full_card_7 it read all 128 URAMs from X2..X4 Y3 and led two level-6 windows. Meow.
static float tile_sum(const Window& w, int tile_col, int tile_row, int grid_bins, float bin_w, float bin_h,
                      const pinrec::SlotBeat* field_DDR) {
#pragma HLS INLINE
    const int col0 = WINDOW * tile_col, row0 = WINDOW * tile_row;
    float field[WINDOW][WINDOW];
#pragma HLS ARRAY_PARTITION variable=field complete dim=0
tile_read:
    for (int dc = 0; dc < WINDOW; dc++) {
#pragma HLS UNROLL
        const int col = col0 + dc;
        const pinrec::SlotBeat beat = field_DDR[fieldtile::beat_of(col, row0 / pinrec::LANES, grid_bins)];
        // The tile's lanes are 4q..4q+3, q = tile_row % 4: a 4:1 pick on constant lanes keeps the beat in registers (a
        // variable lane made HLS store it in a RAM, II 12). Meow.
        const int quarter = tile_row % (pinrec::LANES / WINDOW);
        for (int dr = 0; dr < WINDOW; dr++) {
            const int row = row0 + dr;
            float value = 0.0f;
            for (int q = 0; q < pinrec::LANES / WINDOW; q++)
                if (q == quarter) value = beat.v[WINDOW * q + dr];
            const bool inside = col >= w.col_lo && col <= w.col_hi && row >= w.row_lo && row <= w.row_hi;
            field[dc][dr] = inside ? value : 0.0f;
        }
    }
    float total = 0.0f;
tile_chain:
    for (int dc = 0; dc < WINDOW; dc++) {
#pragma HLS UNROLL
        const int col = col0 + dc;
        const float ox = overlap_x(w, col, bin_w);
        const float ow = col >= w.col_lo && col <= w.col_hi && ox > 0.0f ? ox : 0.0f;
        float column = 0.0f;
        for (int dr = 0; dr < WINDOW; dr++) {
#pragma HLS UNROLL
            const int row = row0 + dr;
            const float oy = overlap_y(w, row, bin_h);
            const float oh = row >= w.row_lo && row <= w.row_hi && oy > 0.0f ? oy : 0.0f;
            column += oh * field[dc][dr];
        }
        total += ow * column;
    }
    return total;
}

// rho_URAM's load_base walk, carrying float bits, over efield_CU's tiled layout (format/field_tiles.hpp): each beat
// is rows 16k..16k+15 of column col, lanes 0..7 to address 2k and 8..15 to 2k+1 of bank column col % 8. The
// beats are read in DDR order, one burst; counters walk (column band, row tile, beat in tile) to find col and k.
// Two writes per bank per cycle. Meow.
static void load_field(const pinrec::SlotBeat* field_DDR, int grid_bins, rho_word field_URAM[NUM_BANKS][BANK_WORDS]) {
    const int grid_beats = grid_bins * grid_bins / pinrec::LANES;
    const int row_tiles = grid_bins / fieldtile::TILE;
load_field_beats:
    for (int beat = 0, band = 0, tile = 0, i = 0; beat < grid_beats; beat++) {
#pragma HLS LOOP_TRIPCOUNT max=densrec::GRID_MAX*densrec::GRID_MAX/16
#pragma HLS PIPELINE II=1
        // efield_CU.hpp step 9: the whole field in DDR order, one burst; the counters say which tile beat this is. Meow.
        const pinrec::SlotBeat in = field_DDR[beat];
        const int col = band * fieldtile::TILE + i / 2, k = 2 * tile + i % 2;
        const int addr = (col / BANK_SIDE) * BANK_PITCH + 2 * k;
        for (int bank_col = 0; bank_col < BANK_SIDE; bank_col++)
            for (int bank_row = 0; bank_row < BANK_SIDE; bank_row++)
                if (bank_col == col % BANK_SIDE) {
                    field_URAM[BANK_SIDE * bank_col + bank_row][addr]     = float_to_word(in.v[bank_row]);
                    field_URAM[BANK_SIDE * bank_col + bank_row][addr + 1] = float_to_word(in.v[BANK_SIDE + bank_row]);
                }
        if (++i == fieldtile::TILE_BEATS) {
            i = 0;
            if (++tile == row_tiles) { tile = 0; band++; }
        }
    }
}

static_assert(GATHER_LANES == 4, "one slow list per lane: slow0..3_URAM");

// The wide footprints, one tile per iteration: few slots, so the loop-carried tile add (II = its latency)
// costs little. Positions by slot number, as deposit's reader fetches them. Each force goes to its lane's list,
// in ascending slot order, as the walk meets them. Meow.
static void slow_forces(const pinrec::SlotBeat* pos_x_DDR, const pinrec::SlotBeat* pos_y_DDR,
                        const densrec::SlowSlot* slow_slots_DDR, int num_slow, const densrec::Footprint* footprints_DDR,
                        int grid_bins, float bin_w, float bin_h, float inv_bin_w, float inv_bin_h, float lambda,
                        const pinrec::SlotBeat* field_DDR, SlowForce slow0_URAM[SLOW_MAX],
                        SlowForce slow1_URAM[SLOW_MAX], SlowForce slow2_URAM[SLOW_MAX], SlowForce slow3_URAM[SLOW_MAX],
                        int num_lane_slow[GATHER_LANES]) {
    int lane_count[GATHER_LANES] = {0, 0, 0, 0};
#pragma HLS ARRAY_PARTITION variable=lane_count complete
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
            total += tile_sum(w, tile_col, tile_row, grid_bins, bin_w, bin_h, field_DDR);
            if (++tile_row == tile_row_lo + tile_rows) { tile_row = tile_row_lo; tile_col++; }
        }
        const SlowForce entry{slow.slot, (lambda * fp.weight) * total};
        const int lane = (slow.slot % pinrec::LANES) / GATHER_STEPS;
        if (lane == 0) slow0_URAM[lane_count[0]] = entry;
        if (lane == 1) slow1_URAM[lane_count[1]] = entry;
        if (lane == 2) slow2_URAM[lane_count[2]] = entry;
        if (lane == 3) slow3_URAM[lane_count[3]] = entry;
        for (int l = 0; l < GATHER_LANES; l++) lane_count[l] += l == lane;
    }
    for (int l = 0; l < GATHER_LANES; l++) num_lane_slow[l] = lane_count[l];
}

// One lane's cell as the column units take it: the window corner, the row factors, and which window columns and
// rows count (ow > 0, oh > 0). GatherFinish is what the lane itself keeps for the column sums' return. Meow.
struct GatherLane   { float oh[WINDOW]; uint16_t col_lo, row_lo; uint8_t col_mask, row_mask; };
struct GatherQuad   { GatherLane lane[GATHER_LANES]; bool conflict, end; };
struct GatherFinish { float ow[WINDOW]; float weight_lambda, value; uint16_t col_lo; bool fast; };
struct GatherFinishQuad { GatherFinish lane[GATHER_LANES]; };
// One pass of one bank column: per lane its column sum; `served` the lanes this pass read (all 4, or one half of a
// conflicting quad); `quad_done` the quad's last pass. Every column carries the same flags. Meow.
struct ColumnSum    { float s[GATHER_LANES]; uint8_t served; bool quad_done, end; };

// Does lane cell `c` read bank (bank_col, bank_row)? The deposit unit's test, for a read. Meow.
static bool reads_bank(const GatherLane& c, int bank_col, int bank_row) {
#pragma HLS INLINE
    const int dc = (bank_col - c.col_lo) & (BANK_SIDE - 1);
    const int dr = (bank_row - c.row_lo) & (BANK_SIDE - 1);
    return dc < WINDOW && ((c.col_mask >> dc) & 1) && dr < WINDOW && ((c.row_mask >> dr) & 1);
}

// One lane's slow list in ascending slot order, ended by a sentinel. A lane compares its slot with one candidate
// it holds, so the walk never waits on a BRAM read (the 2-lane CU's critical path). One feeder process PER LANE:
// a single feeder for all four, in slot order, hung the gather on the card (adaptec1, bigblue4) and deadlocks the
// RTL co-sim (gather_cosim_tb): one lane's FIFO fills with slots the walk has not reached while the walk waits on
// another lane's next entry, or on an empty lane's sentinel, which a single feeder writes last. C simulation's
// FIFOs never fill, so only the card or RTL co-sim can show it. Meow.
static void slow_feeder(const SlowForce lane_URAM[SLOW_MAX], int num_lane_slow, hls::stream<SlowForce>& slow_out) {
feed_slow:
    for (int i = 0; i < num_lane_slow; i++) {
#pragma HLS LOOP_TRIPCOUNT max=SLOW_MAX
#pragma HLS PIPELINE II=1
        slow_out.write(lane_URAM[i]);
    }
    slow_out.write(SlowForce{SLOW_SENTINEL, 0.0f});
}

constexpr int GATHER_CHUNKS_MAX = 32;   // the host refuses more (3 on bigblue4)

// What a walk does with its slots: the deposit's producers form cells for the bank-column units, the gather's lanes
// form windows for the column sums. Not MODE_*: density_CU_top's names for its `mode`. Meow.
constexpr int WALK_DEPOSIT = 0;
constexpr int WALK_GATHER  = 1;
static_assert(PRODUCERS == GATHER_LANES && SLOTS_PER_DEAL == GATHER_STEPS,
              "producer p and gather lane l take the same slots: 4p..4p+3 of each beat, one per cycle");

// One lane's slot as the gather joiner takes it. Meow.
struct LaneGather { GatherLane cell; GatherFinish finish; bool end; };

// The walk's reader, for both walks: the edges and the footprint table (weights times fixed_scale for the deposit,
// lambda for the gather), then the beats, then (deposit) the wide footprints as macro tiles, then `end`. The deposit's
// beats are [first_beat, last_beat); the gather's are COMBINE's walk (iteration_update_CU segment_of): chunk k's owned
// beats [slot_beat_offset, + first_borrowed_slot / 16), then the filler tail. Meow.
static void walk_reader(int walk, const pinrec::SlotBeat* pos_x_DDR, const pinrec::SlotBeat* pos_y_DDR,
                        const densrec::FootprintBeat* footprint_idx_DDR, int first_beat, int last_beat,
                        const densrec::SlowSlot* slow_slots_DDR, int first_slow, int last_slow,
                        const densrec::Footprint* footprints_DDR, int num_footprints, float weight_scale, int num_chunks,
                        const pinrec::ChunkDesc* chunks_DDR, int filler_beat_offset, int num_filler_beats, int grid_bins,
                        float bin_w, float bin_h, float inv_bin_w, float inv_bin_h,
                        hls::stream<BinEdges> edges_out[PRODUCERS], hls::stream<densrec::Footprint> table_out[PRODUCERS],
                        hls::stream<SlotPair> slots_out[PRODUCERS]) {
    densrec::Footprint shape_BRAM[densrec::FOOTPRINT_TABLE_MAX];
    deal_edges_table(footprints_DDR, num_footprints, weight_scale, grid_bins, bin_w, bin_h, edges_out, table_out, shape_BRAM);
    const int num_segments = walk == WALK_GATHER ? num_chunks + 1 : 1;
walk_segments:
    for (int seg = 0; seg < num_segments; seg++) {
#pragma HLS LOOP_TRIPCOUNT max=GATHER_CHUNKS_MAX+1
        int base, num_beats;
        if (walk != WALK_GATHER)    { base = first_beat; num_beats = last_beat - first_beat; }
        else if (seg == num_chunks) { base = filler_beat_offset; num_beats = num_filler_beats; }
        else {
            const pinrec::ChunkDesc desc = chunks_DDR[seg];
            base = desc.slot_beat_offset;
            num_beats = desc.first_borrowed_slot / pinrec::LANES;
        }
    walk_beats:
        for (int b = 0; b < num_beats; b++) {
#pragma HLS LOOP_TRIPCOUNT max=SLOT_BEATS_MAX
#pragma HLS PIPELINE II=1
            deal_beat(pos_x_DDR, pos_y_DDR, footprint_idx_DDR, base + b, slots_out);
        }
    }
    if (walk != WALK_GATHER)
        deal_wide(pos_x_DDR, pos_y_DDR, slow_slots_DDR, first_slow, last_slow, shape_BRAM, grid_bins, inv_bin_w, inv_bin_h,
                  slots_out);
    deal_end(slots_out);
}

// Lane LANE of either walk: its bin edges and footprint table, then one slot per cycle until the reader's `end`.
// Deposit: produce's cell, to the lane's chain of bank-column units. Gather: the slot's window, row factors and
// masks for the columns, and for the finish its ow, lambda * weight, and its slow force if this slot is the lane's
// next slow slot (else 0). Every call ends the cell chain; a gather also ends its joiner stream. Each lane reads its
// slow candidate once up front in both walks: its feeder always writes at least the sentinel. Meow.
template <int LANE>
static void density_lane(int walk, hls::stream<BinEdges>& edges_in, hls::stream<densrec::Footprint>& table_in,
                         int num_footprints, hls::stream<SlotPair>& slots_in, hls::stream<SlowForce>& slow_in, int grid_bins,
                         float inv_bin_w, float inv_bin_h, hls::stream<PreparedCell>& to_units,
                         hls::stream<LaneGather>& to_join) {
    EdgePair col_edges_BRAM[EDGE_BANKS][EDGE_DEPTH], row_edges_BRAM[EDGE_BANKS][EDGE_DEPTH];
#pragma HLS ARRAY_PARTITION variable=col_edges_BRAM complete dim=1
#pragma HLS ARRAY_PARTITION variable=row_edges_BRAM complete dim=1
#pragma HLS BIND_STORAGE variable=col_edges_BRAM type=ram_1p impl=bram
#pragma HLS BIND_STORAGE variable=row_edges_BRAM type=ram_1p impl=bram
    densrec::Footprint table_BRAM[densrec::FOOTPRINT_TABLE_MAX];
    load_lane_tables(edges_in, table_in, num_footprints, grid_bins, col_edges_BRAM, row_edges_BRAM, table_BRAM);
    SlowForce candidate = slow_in.read();
    // A gather sends no cells, so it ends the chain FIRST: each bank_column drains (until every unit's `last`) before
    // its gather passes, and ending after the walk deadlocks the RTL once the quad FIFOs fill (C simulation runs the
    // processes in turn and cannot see it). Meow.
    if (walk == WALK_GATHER) to_units.write(cells_end());
    SlotPair pair;
lane_slots:
    for (int s = 0; ; s++) {
#pragma HLS LOOP_TRIPCOUNT max=SLOTS_PER_DEAL*SLOT_BEATS_MAX
#pragma HLS PIPELINE II=1
        // (1) A new pair every SLOTS_PER_DEAL cycles; k picks this cycle's slot of it.
        // (2) Footprint, window, overlap lengths (shared by both walks).
        // (3) Deposit: the cell, if any of it is left. Gather: the lane's window and finish, every slot. Meow.
        const int k = s % SLOTS_PER_DEAL;
        if (k == 0) pair = slots_in.read();
        if (pair.end) break;
        densrec::Footprint fp;
        bool live;
        Window w;
        float ow[WINDOW], oh[WINDOW];
#pragma HLS ARRAY_PARTITION variable=ow complete
#pragma HLS ARRAY_PARTITION variable=oh complete
        slot_overlaps(pair, k, table_BRAM, col_edges_BRAM, row_edges_BRAM, grid_bins, inv_bin_w, inv_bin_h, fp, live, w, ow, oh);
        if (walk != WALK_GATHER) {
            const PreparedCell cell = prepared_cell(w, ow, oh, fp.weight, live);
            if (cell.col_mask != 0 && cell.row_mask != 0) to_units.write(cell);
        } else {
            const uint32_t slot = pair.beat * pinrec::LANES + SLOTS_PER_DEAL * LANE + k;
            LaneGather g;
            g.end = false;
            g.cell.col_lo = w.col_lo; g.cell.row_lo = w.row_lo; g.cell.col_mask = 0; g.cell.row_mask = 0;
            for (int j = 0; j < WINDOW; j++) {
                g.cell.oh[j] = oh[j];
                g.finish.ow[j] = ow[j];
                if (live && float_positive(ow[j])) g.cell.col_mask |= 1 << j;
                if (live && float_positive(oh[j])) g.cell.row_mask |= 1 << j;
            }
            const bool slow = !live && candidate.slot == slot;
            g.finish.col_lo = w.col_lo; g.finish.weight_lambda = fp.weight; g.finish.fast = live;
            g.finish.value = slow ? candidate.force : 0.0f;
            if (slow) candidate = slow_in.read();
            to_join.write(g);
        }
    }
    if (walk != WALK_GATHER) to_units.write(cells_end());
    if (walk == WALK_GATHER) {
        LaneGather done;
        done.end = true;
        done.cell.col_lo = 0; done.cell.row_lo = 0; done.cell.col_mask = 0; done.cell.row_mask = 0;
        done.finish.col_lo = 0; done.finish.weight_lambda = 0.0f; done.finish.fast = false; done.finish.value = 0.0f;
        for (int j = 0; j < WINDOW; j++) { done.cell.oh[j] = 0.0f; done.finish.ow[j] = 0.0f; }
        to_join.write(done);
    }
    // Every slow slot was walked, so in a gather each lane's next candidate is its sentinel, already read. Meow.
}

// The joiner's quad routes follow the S6 floorplan (density_CU/squeeze/try_whole_cols.tcl): bank columns 0-2 share
// X1Y3 and 3-4 share X1Y2, so each of those regions gets one 706-bit copy and a quad_relay there copies it to its
// columns; columns 5, 6, 7 are each alone in a region and read their route directly. 5 long copies instead of 8 (the
// full design's placer put density's gather at congestion level 6, REPORT_45_density_squeeze §8). Meow.
constexpr int RELAY_X1Y3_COLS = 3;                             // bank columns 0, 1, 2
constexpr int RELAY_X1Y2_COLS = 2;                             // bank columns 3, 4
constexpr int QUAD_ROUTES = 2 + BANK_SIDE - RELAY_X1Y3_COLS - RELAY_X1Y2_COLS;   // the two relays, then columns 5, 6, 7

// One region's relay: every quad (and the `end`) to each of its OUTS columns. Pure copies, so the bits are unchanged,
// and it blocks only when one of its columns' FIFOs is full, as the joiner itself does. Meow.
template <int OUTS>
static void quad_relay(hls::stream<GatherQuad>& quads_in, hls::stream<GatherQuad> quads_out[OUTS]) {
relay_quads:
    for (;;) {
#pragma HLS LOOP_TRIPCOUNT max=GATHER_STEPS*SLOT_BEATS_MAX
#pragma HLS PIPELINE II=1
        const GatherQuad quad = quads_in.read();
        for (int o = 0; o < OUTS; o++) quads_out[o].write(quad);
        if (quad.end) break;
    }
}

// The gather walk's lanes, one slot each per cycle, as one quad: the columns' windows, and the quad's conflict (some
// bank read by more lanes than it has ports); the lanes' finish halves to gather_finish. A deposit walk sends only
// the columns' `end`. A copy per route (above), not a column-to-column chain: a column hands its quad on early in its
// pipeline but writes its sum late, so a later column runs ahead, and with gather_finish reading sums in column order
// the chain deadlocked in RTL co-sim (2026-12-09; C simulation passes). Meow.
static void gather_join(int walk, hls::stream<LaneGather> lanes_in[GATHER_LANES], hls::stream<GatherQuad> quads_out[QUAD_ROUTES],
                        hls::stream<GatherFinishQuad>& finish_out) {
    if (walk == WALK_GATHER) {
    join_quads:
        for (;;) {
#pragma HLS LOOP_TRIPCOUNT max=GATHER_STEPS*SLOT_BEATS_MAX
#pragma HLS PIPELINE II=1
            LaneGather g[GATHER_LANES];
#pragma HLS ARRAY_PARTITION variable=g complete
            for (int l = 0; l < GATHER_LANES; l++) g[l] = lanes_in[l].read();
            if (g[0].end) break;
            GatherQuad quad;
            GatherFinishQuad finish;
            quad.end = false;
            for (int l = 0; l < GATHER_LANES; l++) { quad.lane[l] = g[l].cell; finish.lane[l] = g[l].finish; }
            bool conflict = false;
            for (int bank_col = 0; bank_col < BANK_SIDE; bank_col++)
                for (int bank_row = 0; bank_row < BANK_SIDE; bank_row++) {
                    int readers = 0;
                    for (int l = 0; l < GATHER_LANES; l++) readers += reads_bank(quad.lane[l], bank_col, bank_row);
                    conflict |= readers > FIELD_PORTS;
                }
            quad.conflict = conflict;
            for (int u = 0; u < QUAD_ROUTES; u++) quads_out[u].write(quad);
            finish_out.write(finish);
        }
    }
    GatherQuad done;
    done.end = true; done.conflict = false;
    for (int l = 0; l < GATHER_LANES; l++) {
        done.lane[l].col_lo = 0; done.lane[l].row_lo = 0; done.lane[l].col_mask = 0; done.lane[l].row_mask = 0;
        for (int j = 0; j < WINDOW; j++) done.lane[l].oh[j] = 0.0f;
    }
    for (int u = 0; u < QUAD_ROUTES; u++) quads_out[u].write(done);
}

// The cells of a gather walk's lanes: only each lane's `end`. Meow.
static void drop_cells(hls::stream<PreparedCell>& cells_in) {
drop:
    for (;;) {
#pragma HLS PIPELINE II=1
        if (cells_in.read().end) break;
    }
}

// One bank column COL of the field banks. A quad takes one pass, or two on a conflict (lanes 0-1,
// then 2-3: two lanes never need more than a bank's two ports); every column reads the same quads, so all 8 split
// the same quads the same way with no signal between them. Per bank, port 0 serves the first served lane that reads
// it and port 1 the second. Per lane: s = 0; s += oh[dr] * E over the window rows that count, rows in order -- the
// golden's inner chain, formed beside the column's own 8 banks. Inline, so bank_column can run it after its drain. Meow.
template <int COL>
static void gather_column_passes(hls::stream<GatherQuad>& quads_in, const rho_word field_URAM[NUM_BANKS][BANK_WORDS],
                                 hls::stream<ColumnSum>& sum_out) {
#pragma HLS INLINE
    GatherQuad quad;
    bool second_half = false;
gather_column_passes:
    for (;;) {
#pragma HLS LOOP_TRIPCOUNT max=2*GATHER_STEPS*SLOT_BEATS_MAX
#pragma HLS PIPELINE II=1
        // (1) Per bank of this column: the two ports' lanes and addresses; both read every pass.
        // (2) Per lane: its value from whichever port served it, then the column chain. Meow.
        if (!second_half) quad = quads_in.read();
        if (quad.end) break;
        const uint8_t served = !quad.conflict ? 0xF : (second_half ? 0xC : 0x3);
        ColumnSum out;
        out.served = served; out.end = false;
        out.quad_done = !quad.conflict || second_half;
        second_half = quad.conflict && !second_half;

        float value[GATHER_LANES][BANK_SIDE];
#pragma HLS ARRAY_PARTITION variable=value complete dim=0
        for (int bank_row = 0; bank_row < BANK_SIDE; bank_row++) {
            int first = -1;
            uint16_t address[FIELD_PORTS] = {0, 0};
            for (int l = 0; l < GATHER_LANES; l++) {
                const GatherLane& c = quad.lane[l];
                if (((served >> l) & 1) && reads_bank(c, COL, bank_row)) {
                    const int col = c.col_lo + ((COL - c.col_lo) & (BANK_SIDE - 1));
                    const int row = c.row_lo + ((bank_row - c.row_lo) & (BANK_SIDE - 1));
                    address[first < 0 ? 0 : 1] = (uint16_t)address_of(col, row);
                    if (first < 0) first = l;
                }
            }
            const int bank = BANK_SIDE * COL + bank_row;
            const float port0 = word_to_float(field_URAM[bank][address[0]]);
            const float port1 = word_to_float(field_URAM[bank][address[1]]);
            for (int l = 0; l < GATHER_LANES; l++) value[l][bank_row] = l == first ? port0 : port1;
        }
        for (int l = 0; l < GATHER_LANES; l++) {
            const GatherLane& c = quad.lane[l];
            float column = 0.0f;
            for (int dr = 0; dr < WINDOW; dr++) {
                const int bank_row = (c.row_lo + dr) & (BANK_SIDE - 1);
                if (reads_bank(c, COL, bank_row)) column += c.oh[dr] * value[l][bank_row];
            }
            out.s[l] = column;
        }
        sum_out.write(out);
    }
    ColumnSum done;
    done.end = true; done.served = 0; done.quad_done = false;
    for (int l = 0; l < GATHER_LANES; l++) done.s[l] = 0.0f;
    sum_out.write(done);
}

template <int COL>
static void gather_column(hls::stream<GatherQuad>& quads_in, const rho_word field_URAM[NUM_BANKS][BANK_WORDS],
                          hls::stream<ColumnSum>& sum_out) {
    gather_column_passes<COL>(quads_in, field_URAM, sum_out);
}

// The combined kernel's bank column COL: the deposit's drain, then the gather's passes, on the same 8 banks, as one
// process (a dataflow region may not give two processes the same banks). In a deposit walk the passes see only the
// joiner's `end`; in a gather walk the drain sees only every unit's `last`. Meow.
template <int COL>
static void bank_column(hls::stream<BankUpdate> from[PRODUCERS][BANK_SIDE], hls::stream<GatherQuad>& quads_in,
                        rho_word rho_URAM[NUM_BANKS][BANK_WORDS], hls::stream<ColumnSum>& sum_out) {
    drain_column_updates<COL>(from, rho_URAM);
    gather_column_passes<COL>(quads_in, rho_URAM, sum_out);
}

// Per lane: F = 0; F += ow[dc] * s[col_lo + dc] over the window columns that count, in column order; the force is
// (lambda * weight) * F for a fast cell, its slow force or 0 otherwise. A quad's 4 forces land in lanes step, 4 +
// step, 8 + step, 12 + step of the beat, which leaves after its 4th quad. Meow.
static void gather_finish(hls::stream<ColumnSum> sums_in[BANK_SIDE], hls::stream<GatherFinishQuad>& finish_in,
                          hls::stream<pinrec::SlotBeat>& force_out) {
    GatherFinishQuad finish;
    bool have_quad = false;
    int step = 0;
    pinrec::SlotBeat out;
gather_finish_passes:
    for (;;) {
#pragma HLS LOOP_TRIPCOUNT max=2*GATHER_STEPS*SLOT_BEATS_MAX
#pragma HLS PIPELINE II=1
        ColumnSum sums[BANK_SIDE];
#pragma HLS ARRAY_PARTITION variable=sums complete
        for (int u = 0; u < BANK_SIDE; u++) sums[u] = sums_in[u].read();
        if (sums[0].end) break;
        if (!have_quad) finish = finish_in.read();
        have_quad = !sums[0].quad_done;
        for (int l = 0; l < GATHER_LANES; l++) {
            const GatherFinish& f = finish.lane[l];
            float total = 0.0f;
            for (int dc = 0; dc < WINDOW; dc++)
                if (f.fast && float_positive(f.ow[dc])) total += f.ow[dc] * sums[(f.col_lo + dc) & (BANK_SIDE - 1)].s[l];
            if ((sums[0].served >> l) & 1) out.v[GATHER_STEPS * l + step] = f.fast ? f.weight_lambda * total : f.value;
        }
        if (sums[0].quad_done) {
            if (step == GATHER_STEPS - 1) force_out.write(out);
            step = (step + 1) & (GATHER_STEPS - 1);
        }
    }
}

// The gather of one axis from a field already in field_URAM, the slow forces already in the lane lists: the shared
// walk's reader and lanes (gather walk), then the joiner, the 8 columns and the finish. Meow.
#define GATHER_LANE(l)                                                                                         \
    density_lane<l>(WALK_GATHER, edges_FIFO[l], table_FIFO[l], num_footprints, slot_FIFO[l], slow_lane_FIFO[l],  \
                    grid_bins, inv_bin_w, inv_bin_h, cell_FIFO[l], lane_FIFO[l]);                              \
    drop_cells(cell_FIFO[l]);
static void gather_region(const pinrec::SlotBeat* pos_x_DDR, const pinrec::SlotBeat* pos_y_DDR,
                          const densrec::FootprintBeat* footprint_idx_DDR, const densrec::SlowSlot* slow_slots_DDR,
                          int num_chunks, const pinrec::ChunkDesc* chunks_DDR,
                          int filler_beat_offset, int num_filler_beats, const densrec::Footprint* footprints_DDR,
                          int num_footprints, const SlowForce slow0_URAM[SLOW_MAX], const SlowForce slow1_URAM[SLOW_MAX],
                          const SlowForce slow2_URAM[SLOW_MAX], const SlowForce slow3_URAM[SLOW_MAX], int num_slow0,
                          int num_slow1, int num_slow2, int num_slow3, int grid_bins,
                          float bin_w, float bin_h, float inv_bin_w, float inv_bin_h, float lambda,
                          const rho_word field_URAM[NUM_BANKS][BANK_WORDS], hls::stream<pinrec::SlotBeat>& force_out) {
#pragma HLS DATAFLOW
    hls::stream<SlowForce> slow_lane_FIFO[GATHER_LANES];
    hls::stream<BinEdges> edges_FIFO[PRODUCERS];
    hls::stream<densrec::Footprint> table_FIFO[PRODUCERS];
    hls::stream<SlotPair> slot_FIFO[PRODUCERS];
    hls::stream<PreparedCell> cell_FIFO[PRODUCERS];
    hls::stream<LaneGather> lane_FIFO[GATHER_LANES];
    hls::stream<GatherQuad> route_FIFO[QUAD_ROUTES];
    hls::stream<GatherQuad> x1y3_FIFO[RELAY_X1Y3_COLS];
    hls::stream<GatherQuad> x1y2_FIFO[RELAY_X1Y2_COLS];
    hls::stream<GatherFinishQuad> finish_FIFO;
    hls::stream<ColumnSum> sum_FIFO[BANK_SIDE];
#pragma HLS STREAM variable=slow_lane_FIFO depth=4
#pragma HLS STREAM variable=edges_FIFO depth=2
#pragma HLS STREAM variable=table_FIFO depth=2
#pragma HLS STREAM variable=slot_FIFO depth=4
#pragma HLS STREAM variable=cell_FIFO depth=2
#pragma HLS STREAM variable=lane_FIFO depth=2
#pragma HLS STREAM variable=route_FIFO depth=2
#pragma HLS STREAM variable=x1y3_FIFO depth=2
#pragma HLS STREAM variable=x1y2_FIFO depth=2
#pragma HLS STREAM variable=finish_FIFO depth=GATHER_FINISH_DEPTH
#pragma HLS STREAM variable=sum_FIFO depth=2
    slow_feeder(slow0_URAM, num_slow0, slow_lane_FIFO[0]);
    slow_feeder(slow1_URAM, num_slow1, slow_lane_FIFO[1]);
    slow_feeder(slow2_URAM, num_slow2, slow_lane_FIFO[2]);
    slow_feeder(slow3_URAM, num_slow3, slow_lane_FIFO[3]);
    walk_reader(WALK_GATHER, pos_x_DDR, pos_y_DDR, footprint_idx_DDR, 0, 0, slow_slots_DDR, 0, 0, footprints_DDR,
                num_footprints, lambda, num_chunks, chunks_DDR, filler_beat_offset, num_filler_beats, grid_bins, bin_w, bin_h,
                inv_bin_w, inv_bin_h, edges_FIFO, table_FIFO, slot_FIFO);
    GATHER_LANE(0)
    GATHER_LANE(1)
    GATHER_LANE(2)
    GATHER_LANE(3)
    gather_join(WALK_GATHER, lane_FIFO, route_FIFO, finish_FIFO);
    quad_relay<RELAY_X1Y3_COLS>(route_FIFO[0], x1y3_FIFO);
    quad_relay<RELAY_X1Y2_COLS>(route_FIFO[1], x1y2_FIFO);
    gather_column<0>(x1y3_FIFO[0], field_URAM, sum_FIFO[0]);
    gather_column<1>(x1y3_FIFO[1], field_URAM, sum_FIFO[1]);
    gather_column<2>(x1y3_FIFO[2], field_URAM, sum_FIFO[2]);
    gather_column<3>(x1y2_FIFO[0], field_URAM, sum_FIFO[3]);
    gather_column<4>(x1y2_FIFO[1], field_URAM, sum_FIFO[4]);
    gather_column<5>(route_FIFO[2], field_URAM, sum_FIFO[5]);
    gather_column<6>(route_FIFO[3], field_URAM, sum_FIFO[6]);
    gather_column<7>(route_FIFO[4], field_URAM, sum_FIFO[7]);
    gather_finish(sum_FIFO, finish_FIFO, force_out);
}
#undef GATHER_LANE

// One axis: load the field, the slow forces, then the walk. The URAM is the caller's, so the combined kernel can
// hand it bin_density_CU's rho_URAM. Meow.
static void density_force(const pinrec::SlotBeat* pos_x_DDR, const pinrec::SlotBeat* pos_y_DDR,
                          const densrec::FootprintBeat* footprint_idx_DDR, const densrec::SlowSlot* slow_slots_DDR,
                          int num_slow, const densrec::Footprint* footprints_DDR, int num_footprints,
                          const pinrec::SlotBeat* field_DDR, int grid_bins, float bin_w, float bin_h, float inv_bin_w,
                          float inv_bin_h, float lambda, int num_chunks, const pinrec::ChunkDesc* chunks_DDR,
                          int filler_beat_offset, int num_filler_beats, rho_word field_URAM[NUM_BANKS][BANK_WORDS],
                          hls::stream<pinrec::SlotBeat>& force_out) {
    SlowForce slow0_URAM[SLOW_MAX], slow1_URAM[SLOW_MAX], slow2_URAM[SLOW_MAX], slow3_URAM[SLOW_MAX];
#pragma HLS BIND_STORAGE variable=slow0_URAM type=ram_2p impl=uram
#pragma HLS BIND_STORAGE variable=slow1_URAM type=ram_2p impl=uram
#pragma HLS BIND_STORAGE variable=slow2_URAM type=ram_2p impl=uram
#pragma HLS BIND_STORAGE variable=slow3_URAM type=ram_2p impl=uram
    int num_lane_slow[GATHER_LANES];
#pragma HLS ARRAY_PARTITION variable=num_lane_slow complete
    load_field(field_DDR, grid_bins, field_URAM);
    slow_forces(pos_x_DDR, pos_y_DDR, slow_slots_DDR, num_slow, footprints_DDR, grid_bins, bin_w, bin_h, inv_bin_w, inv_bin_h,
                lambda, field_DDR, slow0_URAM, slow1_URAM, slow2_URAM, slow3_URAM, num_lane_slow);
    gather_region(pos_x_DDR, pos_y_DDR, footprint_idx_DDR, slow_slots_DDR, num_chunks, chunks_DDR, filler_beat_offset, num_filler_beats,
                  footprints_DDR, num_footprints, slow0_URAM, slow1_URAM, slow2_URAM, slow3_URAM, num_lane_slow[0],
                  num_lane_slow[1], num_lane_slow[2], num_lane_slow[3], grid_bins, bin_w, bin_h, inv_bin_w, inv_bin_h, lambda,
                  field_URAM, force_out);
}

// The force beats to DDR, for the standalone kernel (on the device they stream into COMBINE). Meow.
static void write_forces(hls::stream<pinrec::SlotBeat>& forces_in, pinrec::SlotBeat* force_DDR, int num_force_beats) {
write_force_beats:
    for (int beat = 0; beat < num_force_beats; beat++) {
#pragma HLS LOOP_TRIPCOUNT max=SLOT_BEATS_MAX
#pragma HLS PIPELINE II=1
        force_DDR[beat] = forces_in.read();
    }
}

static void gather_region_DDR(const pinrec::SlotBeat* pos_x_DDR, const pinrec::SlotBeat* pos_y_DDR,
                              const densrec::FootprintBeat* footprint_idx_DDR, const densrec::SlowSlot* slow_slots_DDR, int num_chunks, const pinrec::ChunkDesc* chunks_DDR,
                              int filler_beat_offset, int num_filler_beats, const densrec::Footprint* footprints_DDR,
                              int num_footprints, const SlowForce slow0_URAM[SLOW_MAX], const SlowForce slow1_URAM[SLOW_MAX],
                              const SlowForce slow2_URAM[SLOW_MAX], const SlowForce slow3_URAM[SLOW_MAX], int num_slow0,
                              int num_slow1, int num_slow2, int num_slow3, int grid_bins,
                              float bin_w, float bin_h, float inv_bin_w, float inv_bin_h, float lambda,
                              const rho_word field_URAM[NUM_BANKS][BANK_WORDS], pinrec::SlotBeat* force_DDR,
                              int num_force_beats) {
#pragma HLS DATAFLOW
    hls::stream<pinrec::SlotBeat> force_FIFO;
#pragma HLS STREAM variable=force_FIFO depth=2
    gather_region(pos_x_DDR, pos_y_DDR, footprint_idx_DDR, slow_slots_DDR, num_chunks, chunks_DDR, filler_beat_offset, num_filler_beats,
                  footprints_DDR, num_footprints, slow0_URAM, slow1_URAM, slow2_URAM, slow3_URAM, num_slow0, num_slow1,
                  num_slow2, num_slow3, grid_bins, bin_w, bin_h, inv_bin_w, inv_bin_h, lambda, field_URAM, force_FIFO);
    write_forces(force_FIFO, force_DDR, num_force_beats);
}

// density_force with the forces to DDR: the combined kernel's gather mode (synth/density_CU). Meow.
static void density_force_DDR(const pinrec::SlotBeat* pos_x_DDR, const pinrec::SlotBeat* pos_y_DDR,
                              const densrec::FootprintBeat* footprint_idx_DDR, const densrec::SlowSlot* slow_slots_DDR,
                              int num_slow, const densrec::Footprint* footprints_DDR, int num_footprints,
                              const pinrec::SlotBeat* field_DDR, int grid_bins, float bin_w, float bin_h, float inv_bin_w,
                              float inv_bin_h, float lambda, int num_chunks, const pinrec::ChunkDesc* chunks_DDR,
                              int filler_beat_offset, int num_filler_beats, rho_word field_URAM[NUM_BANKS][BANK_WORDS],
                              pinrec::SlotBeat* force_DDR, int num_force_beats) {
    SlowForce slow0_URAM[SLOW_MAX], slow1_URAM[SLOW_MAX], slow2_URAM[SLOW_MAX], slow3_URAM[SLOW_MAX];
#pragma HLS BIND_STORAGE variable=slow0_URAM type=ram_2p impl=uram
#pragma HLS BIND_STORAGE variable=slow1_URAM type=ram_2p impl=uram
#pragma HLS BIND_STORAGE variable=slow2_URAM type=ram_2p impl=uram
#pragma HLS BIND_STORAGE variable=slow3_URAM type=ram_2p impl=uram
    int num_lane_slow[GATHER_LANES];
#pragma HLS ARRAY_PARTITION variable=num_lane_slow complete
    load_field(field_DDR, grid_bins, field_URAM);
    slow_forces(pos_x_DDR, pos_y_DDR, slow_slots_DDR, num_slow, footprints_DDR, grid_bins, bin_w, bin_h, inv_bin_w, inv_bin_h,
                lambda, field_DDR, slow0_URAM, slow1_URAM, slow2_URAM, slow3_URAM, num_lane_slow);
    gather_region_DDR(pos_x_DDR, pos_y_DDR, footprint_idx_DDR, slow_slots_DDR, num_chunks, chunks_DDR, filler_beat_offset, num_filler_beats,
                      footprints_DDR, num_footprints, slow0_URAM, slow1_URAM, slow2_URAM, slow3_URAM, num_lane_slow[0],
                      num_lane_slow[1], num_lane_slow[2], num_lane_slow[3], grid_bins, bin_w, bin_h, inv_bin_w, inv_bin_h,
                      lambda, field_URAM, force_DDR, num_force_beats);
}

// The gather at the forces' own slots (#45: update_CU's COMBINE reads force_x / force_y with its other slot arrays,
// so density_CU_top writes them there and no copy sits between the kernels). The walk's segments (each chunk's owned
// beats, then the filler tail: COMBINE's) are read once before the region, because chunks_DDR may have only
// gather_prepare as its reader inside it. Meow.

static void write_forces_at_slots(hls::stream<pinrec::SlotBeat>& forces_in, pinrec::SlotBeat* force_DDR, int num_segments,
                                  const int seg_base[GATHER_CHUNKS_MAX + 1], const int seg_beats[GATHER_CHUNKS_MAX + 1]) {
write_force_segments:
    for (int seg = 0; seg < num_segments; seg++) {
#pragma HLS LOOP_TRIPCOUNT max=GATHER_CHUNKS_MAX+1
        const int base = seg_base[seg], num_beats = seg_beats[seg];
    write_force_beats:
        for (int b = 0; b < num_beats; b++) {
#pragma HLS LOOP_TRIPCOUNT max=65536
#pragma HLS PIPELINE II=1
            force_DDR[base + b] = forces_in.read();
        }
    }
}

static void gather_region_slots(const pinrec::SlotBeat* pos_x_DDR, const pinrec::SlotBeat* pos_y_DDR,
                                const densrec::FootprintBeat* footprint_idx_DDR, const densrec::SlowSlot* slow_slots_DDR, int num_chunks, const pinrec::ChunkDesc* chunks_DDR,
                                int filler_beat_offset, int num_filler_beats, const densrec::Footprint* footprints_DDR,
                                int num_footprints, const SlowForce slow0_URAM[SLOW_MAX], const SlowForce slow1_URAM[SLOW_MAX],
                                const SlowForce slow2_URAM[SLOW_MAX], const SlowForce slow3_URAM[SLOW_MAX], int num_slow0,
                                int num_slow1, int num_slow2, int num_slow3, int grid_bins,
                                float bin_w, float bin_h, float inv_bin_w, float inv_bin_h, float lambda,
                                const rho_word field_URAM[NUM_BANKS][BANK_WORDS], pinrec::SlotBeat* force_DDR,
                                const int seg_base[GATHER_CHUNKS_MAX + 1], const int seg_beats[GATHER_CHUNKS_MAX + 1]) {
#pragma HLS DATAFLOW
    hls::stream<pinrec::SlotBeat> force_FIFO;
#pragma HLS STREAM variable=force_FIFO depth=2
    gather_region(pos_x_DDR, pos_y_DDR, footprint_idx_DDR, slow_slots_DDR, num_chunks, chunks_DDR, filler_beat_offset, num_filler_beats,
                  footprints_DDR, num_footprints, slow0_URAM, slow1_URAM, slow2_URAM, slow3_URAM, num_slow0, num_slow1,
                  num_slow2, num_slow3, grid_bins, bin_w, bin_h, inv_bin_w, inv_bin_h, lambda, field_URAM, force_FIFO);
    write_forces_at_slots(force_FIFO, force_DDR, num_chunks + 1, seg_base, seg_beats);
}

// One axis of the gather: `field_DDR` is that axis's E (efield_CU's tiles), the forces land at their slots in force_DDR
// (num_slot_beats long; the beats outside the walk are left as they are). Meow.
static void density_force_slots(const pinrec::SlotBeat* pos_x_DDR, const pinrec::SlotBeat* pos_y_DDR,
                                const densrec::FootprintBeat* footprint_idx_DDR, const densrec::SlowSlot* slow_slots_DDR,
                                int num_slow, const densrec::Footprint* footprints_DDR, int num_footprints,
                                const pinrec::SlotBeat* field_DDR, int grid_bins, float bin_w, float bin_h, float inv_bin_w,
                                float inv_bin_h, float lambda, int num_chunks, const pinrec::ChunkDesc* chunks_DDR,
                                int filler_beat_offset, int num_filler_beats, rho_word field_URAM[NUM_BANKS][BANK_WORDS],
                                pinrec::SlotBeat* force_DDR) {
    SlowForce slow0_URAM[SLOW_MAX], slow1_URAM[SLOW_MAX], slow2_URAM[SLOW_MAX], slow3_URAM[SLOW_MAX];
#pragma HLS BIND_STORAGE variable=slow0_URAM type=ram_2p impl=uram
#pragma HLS BIND_STORAGE variable=slow1_URAM type=ram_2p impl=uram
#pragma HLS BIND_STORAGE variable=slow2_URAM type=ram_2p impl=uram
#pragma HLS BIND_STORAGE variable=slow3_URAM type=ram_2p impl=uram
    int num_lane_slow[GATHER_LANES];
#pragma HLS ARRAY_PARTITION variable=num_lane_slow complete
    int seg_base[GATHER_CHUNKS_MAX + 1], seg_beats[GATHER_CHUNKS_MAX + 1];
read_segments:
    for (int seg = 0; seg <= num_chunks; seg++) {
#pragma HLS LOOP_TRIPCOUNT max=GATHER_CHUNKS_MAX+1
        if (seg == num_chunks) { seg_base[seg] = filler_beat_offset; seg_beats[seg] = num_filler_beats; }
        else {
            const pinrec::ChunkDesc desc = chunks_DDR[seg];
            seg_base[seg] = desc.slot_beat_offset;
            seg_beats[seg] = desc.first_borrowed_slot / pinrec::LANES;
        }
    }
    load_field(field_DDR, grid_bins, field_URAM);
    slow_forces(pos_x_DDR, pos_y_DDR, slow_slots_DDR, num_slow, footprints_DDR, grid_bins, bin_w, bin_h, inv_bin_w, inv_bin_h,
                lambda, field_DDR, slow0_URAM, slow1_URAM, slow2_URAM, slow3_URAM, num_lane_slow);
    gather_region_slots(pos_x_DDR, pos_y_DDR, footprint_idx_DDR, slow_slots_DDR, num_chunks, chunks_DDR, filler_beat_offset, num_filler_beats,
                        footprints_DDR, num_footprints, slow0_URAM, slow1_URAM, slow2_URAM, slow3_URAM, num_lane_slow[0],
                        num_lane_slow[1], num_lane_slow[2], num_lane_slow[3], grid_bins, bin_w, bin_h, inv_bin_w, inv_bin_h,
                        lambda, field_URAM, force_DDR, seg_base, seg_beats);
}

// THE COMBINED KERNEL'S REGION (#45 squeeze, 2026-12-09): the deposit walk and the gather walk on ONE set of
// processes, since density_CU_top runs one or the other, never both. One reader and 4 lanes serve both walks (the
// deposit's producers and the gather's lanes take the same slots); behind them sit the deposit's unit chains, the
// gather's joiner and finish, and 8 bank_columns that drain a deposit and serve a gather on their own banks. Every
// call ends every stream: the idle side sees only `end` / `last` tokens. density_CU calls it three times (cells,
// fillers, gather) with ALLOCATION limit=1, which is what makes it one instance (without it, one per call site). Meow.
#define DENSITY_LANE(l)                                                                                        \
    density_lane<l>(walk, edges_FIFO[l], table_FIFO[l], num_footprints, slot_FIFO[l], slow_lane_FIFO[l],         \
                    grid_bins, inv_bin_w, inv_bin_h, cell_FIFO[l][0], lane_FIFO[l]);                           \
    deposit_unit<0>(cell_FIFO[l][0], cell_FIFO[l][1], bank_FIFO[0][l]);                                       \
    deposit_unit<1>(cell_FIFO[l][1], cell_FIFO[l][2], bank_FIFO[1][l]);                                       \
    deposit_unit<2>(cell_FIFO[l][2], cell_FIFO[l][3], bank_FIFO[2][l]);                                       \
    deposit_unit<3>(cell_FIFO[l][3], cell_FIFO[l][4], bank_FIFO[3][l]);                                       \
    deposit_unit<4>(cell_FIFO[l][4], cell_FIFO[l][5], bank_FIFO[4][l]);                                       \
    deposit_unit<5>(cell_FIFO[l][5], cell_FIFO[l][6], bank_FIFO[5][l]);                                       \
    deposit_unit<6>(cell_FIFO[l][6], cell_FIFO[l][7], bank_FIFO[6][l]);                                       \
    deposit_unit_tail<7>(cell_FIFO[l][7], bank_FIFO[7][l]);
static void density_region(int walk, const pinrec::SlotBeat* pos_x_DDR, const pinrec::SlotBeat* pos_y_DDR,
                           const densrec::FootprintBeat* footprint_idx_DDR, int first_beat, int last_beat,
                           const densrec::SlowSlot* slow_slots_DDR, int first_slow, int last_slow,
                           const densrec::Footprint* footprints_DDR, int num_footprints, float weight_scale,
                           int num_chunks, const pinrec::ChunkDesc* chunks_DDR, int filler_beat_offset, int num_filler_beats,
                           int grid_bins, float bin_w, float bin_h, float inv_bin_w, float inv_bin_h,
                           const SlowForce slow0_URAM[SLOW_MAX], const SlowForce slow1_URAM[SLOW_MAX],
                           const SlowForce slow2_URAM[SLOW_MAX], const SlowForce slow3_URAM[SLOW_MAX], int num_slow0,
                           int num_slow1, int num_slow2, int num_slow3, rho_word rho_URAM[NUM_BANKS][BANK_WORDS],
                           pinrec::SlotBeat* force_DDR, int num_force_segments, const int seg_base[GATHER_CHUNKS_MAX + 1],
                           const int seg_beats[GATHER_CHUNKS_MAX + 1]) {
#pragma HLS DATAFLOW
    hls::stream<SlowForce> slow_lane_FIFO[GATHER_LANES];
    hls::stream<BinEdges> edges_FIFO[PRODUCERS];
    hls::stream<densrec::Footprint> table_FIFO[PRODUCERS];
    hls::stream<SlotPair> slot_FIFO[PRODUCERS];
    hls::stream<PreparedCell> cell_FIFO[PRODUCERS][BANK_SIDE];
    hls::stream<BankUpdate> bank_FIFO[BANK_SIDE][PRODUCERS][BANK_SIDE];
    hls::stream<LaneGather> lane_FIFO[GATHER_LANES];
    hls::stream<GatherQuad> route_FIFO[QUAD_ROUTES];
    hls::stream<GatherQuad> x1y3_FIFO[RELAY_X1Y3_COLS];
    hls::stream<GatherQuad> x1y2_FIFO[RELAY_X1Y2_COLS];
    hls::stream<GatherFinishQuad> finish_FIFO;
    hls::stream<ColumnSum> sum_FIFO[BANK_SIDE];
    hls::stream<pinrec::SlotBeat> force_FIFO;
#pragma HLS STREAM variable=slow_lane_FIFO depth=4
#pragma HLS STREAM variable=edges_FIFO depth=2
#pragma HLS STREAM variable=table_FIFO depth=2
#pragma HLS STREAM variable=slot_FIFO depth=4
#pragma HLS STREAM variable=cell_FIFO depth=2
#pragma HLS STREAM variable=bank_FIFO depth=BANK_FIFO_DEPTH
#pragma HLS STREAM variable=lane_FIFO depth=2
#pragma HLS STREAM variable=route_FIFO depth=2
#pragma HLS STREAM variable=x1y3_FIFO depth=2
#pragma HLS STREAM variable=x1y2_FIFO depth=2
#pragma HLS STREAM variable=finish_FIFO depth=GATHER_FINISH_DEPTH
#pragma HLS STREAM variable=sum_FIFO depth=2
#pragma HLS STREAM variable=force_FIFO depth=2
    slow_feeder(slow0_URAM, num_slow0, slow_lane_FIFO[0]);
    slow_feeder(slow1_URAM, num_slow1, slow_lane_FIFO[1]);
    slow_feeder(slow2_URAM, num_slow2, slow_lane_FIFO[2]);
    slow_feeder(slow3_URAM, num_slow3, slow_lane_FIFO[3]);
    walk_reader(walk, pos_x_DDR, pos_y_DDR, footprint_idx_DDR, first_beat, last_beat, slow_slots_DDR, first_slow, last_slow,
                footprints_DDR, num_footprints, weight_scale, num_chunks, chunks_DDR, filler_beat_offset, num_filler_beats,
                grid_bins, bin_w, bin_h, inv_bin_w, inv_bin_h, edges_FIFO, table_FIFO, slot_FIFO);
    DENSITY_LANE(0)
    DENSITY_LANE(1)
    DENSITY_LANE(2)
    DENSITY_LANE(3)
    gather_join(walk, lane_FIFO, route_FIFO, finish_FIFO);
    quad_relay<RELAY_X1Y3_COLS>(route_FIFO[0], x1y3_FIFO);
    quad_relay<RELAY_X1Y2_COLS>(route_FIFO[1], x1y2_FIFO);
    bank_column<0>(bank_FIFO[0], x1y3_FIFO[0], rho_URAM, sum_FIFO[0]);
    bank_column<1>(bank_FIFO[1], x1y3_FIFO[1], rho_URAM, sum_FIFO[1]);
    bank_column<2>(bank_FIFO[2], x1y3_FIFO[2], rho_URAM, sum_FIFO[2]);
    bank_column<3>(bank_FIFO[3], x1y2_FIFO[0], rho_URAM, sum_FIFO[3]);
    bank_column<4>(bank_FIFO[4], x1y2_FIFO[1], rho_URAM, sum_FIFO[4]);
    bank_column<5>(bank_FIFO[5], route_FIFO[2], rho_URAM, sum_FIFO[5]);
    bank_column<6>(bank_FIFO[6], route_FIFO[3], rho_URAM, sum_FIFO[6]);
    bank_column<7>(bank_FIFO[7], route_FIFO[4], rho_URAM, sum_FIFO[7]);
    gather_finish(sum_FIFO, finish_FIFO, force_FIFO);
    write_forces_at_slots(force_FIFO, force_DDR, num_force_segments, seg_base, seg_beats);
}
#undef DENSITY_LANE

// density_CU_top's body, both modes on one density_region: bin_density's deposit (mode 0) or density_force_slots'
// gather (mode 1), same phases, same bits. Meow.
static void density_CU(
        int mode, const pinrec::SlotBeat* pos_x_DDR, const pinrec::SlotBeat* pos_y_DDR,
        const densrec::FootprintBeat* footprint_idx_DDR, int num_slot_beats, int num_cell_beats,
        const densrec::SlowSlot* slow_slots_DDR, int num_slow_cells, int num_slow, const densrec::Footprint* footprints_DDR,
        int num_footprints, const densrec::FixedBeat* fixed_base_DDR, int grid_bins, float bin_w, float bin_h,
        float inv_bin_w, float inv_bin_h, float fixed_scale, float rho_unit, uint32_t overflow_cap,
        pinrec::SlotBeat* rho_DDR, uint64_t& overflow_excess, const pinrec::SlotBeat* field_DDR, float lambda,
        int num_chunks, const pinrec::ChunkDesc* chunks_DDR, int filler_beat_offset, int num_filler_beats,
        pinrec::SlotBeat* force_DDR, rho_word rho_URAM[NUM_BANKS][BANK_WORDS]) {
#pragma HLS ALLOCATION function instances=density_region limit=1
    SlowForce slow0_URAM[SLOW_MAX], slow1_URAM[SLOW_MAX], slow2_URAM[SLOW_MAX], slow3_URAM[SLOW_MAX];
#pragma HLS BIND_STORAGE variable=slow0_URAM type=ram_2p impl=uram
#pragma HLS BIND_STORAGE variable=slow1_URAM type=ram_2p impl=uram
#pragma HLS BIND_STORAGE variable=slow2_URAM type=ram_2p impl=uram
#pragma HLS BIND_STORAGE variable=slow3_URAM type=ram_2p impl=uram
    int num_lane_slow[GATHER_LANES] = {0, 0, 0, 0};
#pragma HLS ARRAY_PARTITION variable=num_lane_slow complete
    int seg_base[GATHER_CHUNKS_MAX + 1], seg_beats[GATHER_CHUNKS_MAX + 1];
    if (mode == WALK_DEPOSIT) {
        load_base_map(fixed_base_DDR, grid_bins, rho_URAM);
        // Cells, the overflow excess, then the fillers: as bin_density. Meow.
        density_region(WALK_DEPOSIT, pos_x_DDR, pos_y_DDR, footprint_idx_DDR, 0, num_cell_beats, slow_slots_DDR, 0,
                       num_slow_cells, footprints_DDR, num_footprints, fixed_scale, 0, chunks_DDR, 0, 0, grid_bins, bin_w,
                       bin_h, inv_bin_w, inv_bin_h, slow0_URAM, slow1_URAM, slow2_URAM, slow3_URAM, 0, 0, 0, 0, rho_URAM,
                       force_DDR, 0, seg_base, seg_beats);
        overflow_excess = overflow_excess_sum(rho_URAM, grid_bins, overflow_cap);
        density_region(WALK_DEPOSIT, pos_x_DDR, pos_y_DDR, footprint_idx_DDR, num_cell_beats, num_slot_beats, slow_slots_DDR,
                       num_slow_cells, num_slow, footprints_DDR, num_footprints, fixed_scale, 0, chunks_DDR, 0, 0, grid_bins,
                       bin_w, bin_h, inv_bin_w, inv_bin_h, slow0_URAM, slow1_URAM, slow2_URAM, slow3_URAM, 0, 0, 0, 0,
                       rho_URAM, force_DDR, 0, seg_base, seg_beats);
        drain_map(grid_bins, rho_unit, rho_URAM, rho_DDR);
    } else {
    read_segments:
        for (int seg = 0; seg <= num_chunks; seg++) {
#pragma HLS LOOP_TRIPCOUNT max=GATHER_CHUNKS_MAX+1
            if (seg == num_chunks) { seg_base[seg] = filler_beat_offset; seg_beats[seg] = num_filler_beats; }
            else {
                const pinrec::ChunkDesc desc = chunks_DDR[seg];
                seg_base[seg] = desc.slot_beat_offset;
                seg_beats[seg] = desc.first_borrowed_slot / pinrec::LANES;
            }
        }
        load_field(field_DDR, grid_bins, rho_URAM);
        slow_forces(pos_x_DDR, pos_y_DDR, slow_slots_DDR, num_slow, footprints_DDR, grid_bins, bin_w, bin_h, inv_bin_w,
                    inv_bin_h, lambda, field_DDR, slow0_URAM, slow1_URAM, slow2_URAM, slow3_URAM, num_lane_slow);
        density_region(WALK_GATHER, pos_x_DDR, pos_y_DDR, footprint_idx_DDR, 0, 0, slow_slots_DDR, 0, 0, footprints_DDR,
                       num_footprints, lambda, num_chunks, chunks_DDR, filler_beat_offset, num_filler_beats, grid_bins, bin_w,
                       bin_h, inv_bin_w, inv_bin_h, slow0_URAM, slow1_URAM, slow2_URAM, slow3_URAM, num_lane_slow[0],
                       num_lane_slow[1], num_lane_slow[2], num_lane_slow[3], rho_URAM, force_DDR, num_chunks + 1, seg_base,
                       seg_beats);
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
        const pinrec::SlotBeat*        field_DDR,          // [bins*bins/16] this axis's E in 32 x 32 tiles (field_tiles.hpp)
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
    // ram_t2p: each gather_column reads two words per bank per pass; load_field writes two per bank per cycle. Meow.
    ONCHIP_ARRAY rho_word field_URAM[NUM_BANKS][BANK_WORDS];
#pragma HLS ARRAY_PARTITION variable=field_URAM complete dim=1
#pragma HLS BIND_STORAGE variable=field_URAM type=ram_t2p impl=uram latency=3
    density_force(pos_x_DDR, pos_y_DDR, footprint_idx_DDR, slow_slots_DDR, num_slow, footprints_DDR, num_footprints, field_DDR,
                  grid_bins, bin_w, bin_h, inv_bin_w, inv_bin_h, lambda, num_chunks, chunks_DDR, filler_beat_offset,
                  num_filler_beats, field_URAM, force_out);
}

} // namespace plalgo

#endif // PL_DENSITY_FORCE_CU_HPP
