#ifndef PL_BIN_DENSITY_CU_HPP
#define PL_BIN_DENSITY_CU_HPP

// bin_density_CU -- the bin density map rho (the ePlace charge density, XPlace's density_map) from the
// slot-ordered positions: every OWNED and FILLER slot deposits its clamped footprint's overlap area
// into the bins it covers, on top of the host's capped fixed-node base map; then rho = overlap / bin
// area. Same math as sw_flat Placer::deposit_fixed_point (density.cpp, [sw_flat] deposit = "fixed").
//
// FIXED POINT (#48): each bin is one URAM_WORD_WIDTH (36) word counting 2^-F bin areas, F chosen per
// design by the host from the total-area bound (densrec::rho_frac_bits), so no bin can overflow. Each
// overlap is computed in float exactly as sw_flat computes it, with the footprint weight pre-scaled by
// fixed_scale = 2^F / bin_area, and rounded once (densrec::to_fixed). The adds are integer, so the map
// and the overflow excess do not depend on the deposit order -- which is what lets 8 producers deposit
// in parallel and in any interleaving.
//
// BANKS (#48, folded from pl/synth/bin_density_banked 2026-10-29): 64 URAM banks, 8 x 8 interleaved:
// bin (col, row) lives in bank 8 * (col % 8) + row % 8, address (col / 8) * BANK_PITCH + row / 8. Any
// window of up to 4 x 4 bins hits 16 different banks. Each bank is 16K x 36 b at GRID_MAX 1024: 128
// URAMs in all.
//
// THE FAST DEPOSIT is a dataflow region, run once for the cells and once for the fillers:
//   deal_slots     one 16-slot beat (x, y, footprint index) per cycle; slots dealt evenly to the producers
//   produce x 4    one cell per cycle each: its window and its 4 + 4 overlap factors, a PreparedCell
//   units x 8      per producer, a chain of 8 bank-column units (#48 "send cells, not deposits"): unit c
//                  passes the cell on and makes its at most 4 deposits, into banks 8c..8c+7, through FIFOs
//                  that stay in that bank column (4 x 64 private FIFOs, none die wide)
//   drain x 8      one process per bank column (drain_bank_column): each of its 8 banks takes one update per
//                  cycle from the first of its 4 FIFOs that has one and does its read-add-write, with forwarding
// The region ends when every bank has seen every producer's `last`: that is the overflow barrier.
//
// FORWARDING: a bank's read-add-write spans several pipeline stages, so an update one cycle after
// another to the same word would read a stale value. Each bank keeps its last FORWARD_DEPTH writes
// (address, new value) in registers; a read whose address matches one takes the newest. The DEPENDENCE
// pragma tells HLS the URAM need not wait, which is only correct because of this. C simulation runs the
// processes one after another, so it cannot tell whether FORWARD_DEPTH covers the real read-to-write
// distance; RTL co-simulation can (pl/synth/density_CU/cosim).
//
// Footprints that may span more than WINDOW_BINS bins (macros, very large cells) are NO_DEPOSIT in the
// stream and arrive on a separate list (slow_slots_DDR), deposited one bin at a time.
//
//   load base       rho_URAM <- fixed_base_DDR (fixed units, capped by the host), one beat per cycle
//   deposit cells   fast region over the cell beats, then the slow cells
//   overflow        excess = sum max(0, rho - cap), one 8x8 tile (64 banks) per cycle, exact (#48 B')
//   deposit fillers fast region over the filler beats, then the slow fillers
//   drain           rho_DDR <- (float)rho_URAM * rho_unit, one beat per cycle
// Each phase is the only one touching rho_URAM while it runs; inside the region only the drain_bank_columns do.
//
// The device returns the integer excess; the host forms the ratio (sw_flat Placer::overflow_from_excess),
// as hpwl_CU returns its int64 HPWL. Grid layout from DDR (fixed_base_DDR): col-major, bin = col * bins + row,
// 16 per beat. To DDR (rho_DDR): 32 x 32 tiles of those beats, the field mover's layout (drain_map). Meow.

#include "format/density_footprint.hpp"

#ifdef __SYNTHESIS__
#include <ap_int.h>
#endif

// The real hls::stream when the Vitis HLS headers are on the include path (HLS, co-sim, banked_check);
// otherwise this queue, so the host g++ builds (pl tier 1, sw_flat check-bin-density) need no Vitis.
// The region's processes run one after another off-synthesis, so an unbounded queue is all a stream has
// to be there. Meow.
// Under pl/test/tier1_stub.hpp (the full top's g++ hosts) the stub's stream is already defined. Meow.
#if defined(PL_TIER1_STUB) && !defined(__SYNTHESIS__)
#elif defined(__SYNTHESIS__) || __has_include(<hls_stream.h>)
#include <hls_stream.h>
#else
#include <cstdio>
#include <cstdlib>
#include <deque>
namespace hls {
template <typename T> class stream {
    std::deque<T> queue;
public:
    void write(const T& value) { queue.push_back(value); }
    T read() {
        if (queue.empty()) { std::fprintf(stderr, "hls::stream shim: read while empty\n"); std::abort(); }
        T value = queue.front();
        queue.pop_front();
        return value;
    }
    bool read_nb(T& value) {
        if (queue.empty()) return false;
        value = read();
        return true;
    }
    bool empty() const { return queue.empty(); }
};
} // namespace hls
#endif

#ifndef BIN_FORWARD_DEPTH
// >= drain_bank_column's scheduled read-to-write distance, 4: co-sim of this CU on a stream that re-hits bank
// words across producers, depths 1-3 FAIL, 4-6 PASS (pl/synth/density_CU/cosim/run_depths.sh,
// 2026-10-29; banked_top measured the same). 6 leaves two spare. Re-run it whenever drain_bank_column changes. Meow.
#define BIN_FORWARD_DEPTH 6
#endif

namespace plalgo {

#ifndef ONCHIP_ARRAY   // same rule as hpwl_gradient/slot_arrays.hpp: static only off-synthesis
#ifdef __SYNTHESIS__
#define ONCHIP_ARRAY
#else
#define ONCHIP_ARRAY static
#endif
#endif

// One bin's accumulator. Off-synthesis it is a wider integer, so a bin past URAM_WORD_WIDTH is visible
// to the harnesses (bin_density_CU_test, sw_flat bin_density_check) instead of wrapping as the URAM would. Meow.
#ifdef __SYNTHESIS__
typedef ap_uint<densrec::URAM_WORD_WIDTH> rho_word;
#else
typedef uint64_t rho_word;
#endif

constexpr int WINDOW         = densrec::WINDOW_BINS;           // 4: bins per axis a fast footprint spans
#ifndef BIN_PRODUCERS
// 4, not 8 (#48, 2026-11-13): at 8 the producer -> bank crossbar (8 x 64 FIFOs, 49 bits each, to banks pinned on
// the URAM columns) routed at congestion level 7 and WNS -1.0 ns alone at 250 MHz. Meow.
#define BIN_PRODUCERS 4
#endif
constexpr int PRODUCERS      = BIN_PRODUCERS;
constexpr int SLOTS_PER_DEAL = pinrec::LANES / PRODUCERS;      // slots of a beat each producer gets
constexpr int BANK_SIDE      = 8;                              // banks per axis
constexpr int NUM_BANKS      = BANK_SIDE * BANK_SIDE;          // 64
constexpr int BANK_PITCH     = densrec::GRID_MAX / BANK_SIDE;  // words per bank column, at every grid size
constexpr int BANK_WORDS     = BANK_PITCH * BANK_PITCH;        // 16K at 1024
constexpr int FORWARD_DEPTH  = BIN_FORWARD_DEPTH;
constexpr int BANK_FIFO_DEPTH = 8;
constexpr int SLOT_BEATS_MAX = 1 << 20;                        // tripcount hint only
static_assert(WINDOW <= BANK_SIDE, "a window must land in distinct banks");
static_assert(SLOTS_PER_DEAL * PRODUCERS == pinrec::LANES, "a beat must deal evenly");
static_assert(PRODUCERS == 4 || PRODUCERS == 8, "deposit_region calls 4 or 8 producers");
static_assert(BANK_WORDS <= 65536, "BankUpdate.addr is 16 bits");
// One beat is 16 rows of one column: rows 16k..16k+7 at address 2k and rows 16k+8..16k+15 at 2k+1 of
// the same 8 banks, so load_base and drain move a beat per cycle with two accesses per bank. Meow.
static_assert(pinrec::LANES == 2 * BANK_SIDE, "a beat is two words of one bank column");

// The pitch is GRID_MAX / 8, not grid_bins / 8: a constant power of two makes the multiply a shift. The
// run-time pitch cost one DSP per bank per producer (#48). A smaller grid leaves words unused, which
// were allocated anyway. Meow.
inline int bank_of(int col, int row) { return BANK_SIDE * (col % BANK_SIDE) + row % BANK_SIDE; }
inline int address_of(int col, int row) { return (col / BANK_SIDE) * BANK_PITCH + row / BANK_SIDE; }

// A footprint's corner bins: Grid::computeNodeOverlaps' index range, clipped to the grid. By multiply,
// as sw_flat's bin_index = "multiply": a float divider per edge cost +7.8K LUT per producer (#48). Meow.
struct Window { float xl, yl, xh, yh; int col_lo, col_hi, row_lo, row_hi; };

static Window footprint_window(float x, float y, const densrec::Footprint& fp, int grid_bins, float inv_bin_w, float inv_bin_h) {
#pragma HLS INLINE
    Window w;
    w.xl = x + fp.half_w - fp.half_cw;
    w.yl = y + fp.half_h - fp.half_ch;
    w.xh = w.xl + 2.0f * fp.half_cw;
    w.yh = w.yl + 2.0f * fp.half_ch;
    w.col_lo = (int)(w.xl * inv_bin_w);  if (w.col_lo < 0)        w.col_lo = 0;
    w.col_hi = (int)(w.xh * inv_bin_w);  if (w.col_hi > grid_bins - 1) w.col_hi = grid_bins - 1;
    w.row_lo = (int)(w.yl * inv_bin_h);  if (w.row_lo < 0)        w.row_lo = 0;
    w.row_hi = (int)(w.yh * inv_bin_h);  if (w.row_hi > grid_bins - 1) w.row_hi = grid_bins - 1;
    return w;
}

// The golden's per-column and per-row overlap lengths (sw_flat for_each_overlap), same float expressions. Meow.
static inline float overlap_x(const Window& w, int col, float bin_w) {
#pragma HLS INLINE
    const float bin_xl = col * bin_w;
    return (w.xh < bin_xl + bin_w ? w.xh : bin_xl + bin_w) - (w.xl > bin_xl ? w.xl : bin_xl);
}
static inline float overlap_y(const Window& w, int row, float bin_h) {
#pragma HLS INLINE
    const float bin_yl = row * bin_h;
    return (w.yh < bin_yl + bin_h ? w.yh : bin_yl + bin_h) - (w.yl > bin_yl ? w.yl : bin_yl);
}

// densrec::to_fixed, (uint32_t)(units + 0.5f), with the float -> int conversion written out for the range a
// deposit can reach, 0 <= units + 0.5f < 2^32: the same float add, then floor by one 32-bit right shift of the
// mantissa. HLS's generic conversion is two 79-bit barrel shifters, ~580 of a to_fixed's ~610 LUT, 16 per
// producer (#48). Equal to the cast on every float in that range: bin_density_CU_test [9], exhaustive. Meow.
static uint32_t to_fixed_by_shift(float units) {
#pragma HLS INLINE
    union { float f; uint32_t u; } rounded;
    rounded.f = units + 0.5f;
    const uint32_t biased_exp = (rounded.u >> 23) & 0xFF;
    const uint32_t mantissa   = (rounded.u & 0x7FFFFF) | 0x800000;   // value = mantissa * 2^(biased_exp - 150)
    if (biased_exp < 127) return 0;                                  // below 1: floor is 0
    // mantissa << 8 is 1.f at bit 31; shifting it right by 31 - e leaves the integer part, e = biased_exp - 127
    // in 0..31. Beyond 31 (out of range, never deposited) the & 31 only keeps the shift defined. Meow.
    return (mantissa << 8) >> ((158 - biased_exp) & 31);
}

// One column's and one row's bin edges, the golden's own floats: lo = col * bin_w, hi = lo + bin_w (overlap_x).
// The reader computes them once per region and every producer keeps a copy, so a producer looks its 4 + 4
// edges up instead of computing them: 8 fmul + 8 fadd fewer per producer, bit for bit the same values (#48). Meow.
struct BinEdges   { float x_lo, x_hi, y_lo, y_hi; };
struct EdgePair   { float lo, hi; };
constexpr int EDGE_BANKS = WINDOW;                              // a window's 4 columns land in 4 different banks
constexpr int EDGE_DEPTH = densrec::GRID_MAX / EDGE_BANKS;
static_assert((EDGE_DEPTH & (EDGE_DEPTH - 1)) == 0, "the edge address wraps by mask");

// Float order by an integer compare: for every non-NaN a, b, a < b exactly when float_order_key(a) <
// float_order_key(b); -0 and +0 both key 0, so ties pick the same operand as the float compare. A 32-bit integer
// compare is a carry chain; HLS's fcmp was ~95 LUT each, 9.1 K of the 4-lane gather's prepare (#45). Meow.
static inline int32_t float_order_key(float value) {
#pragma HLS INLINE
    union { float f; uint32_t u; } bits;
    bits.f = value;
    const int32_t magnitude = (int32_t)(bits.u & 0x7FFFFFFF);
    return (bits.u >> 31) ? -magnitude : magnitude;
}
static inline bool float_less(float a, float b) {
#pragma HLS INLINE
    return float_order_key(a) < float_order_key(b);
}
// value > 0.0f for every non-NaN float: sign clear and not +0. Meow.
static inline bool float_positive(float value) {
#pragma HLS INLINE
    union { float f; int32_t i; } bits;
    bits.f = value;
    return bits.i > 0;
}

// overlap_x / overlap_y with the bin's edges given: the same compares, by float_less, and the same subtract. Meow.
static float overlap_between(float lo_edge, float hi_edge, float lo, float hi) {
#pragma HLS INLINE
    return (float_less(hi, hi_edge) ? hi : hi_edge) - (float_less(lo_edge, lo) ? lo : lo_edge);
}

// A window's overlap lengths per column (ow) and per row (oh), from the bin-edge tables: bank m holds the window
// column (row) that is m mod 4; the address wraps by mask, since a column past the grid is read but never used (it
// is beyond col_hi). Beyond col_hi / row_hi the length is 0; inside it may be <= 0, which callers mask. Shared by
// the deposit's producers and the force gather's lanes, so both see the golden's floats. Meow.
static void window_overlaps(const Window& w, const EdgePair col_edges_BRAM[EDGE_BANKS][EDGE_DEPTH],
                            const EdgePair row_edges_BRAM[EDGE_BANKS][EDGE_DEPTH], float ow[WINDOW], float oh[WINDOW]) {
#pragma HLS INLINE
    EdgePair col_edge[EDGE_BANKS], row_edge[EDGE_BANKS];
#pragma HLS ARRAY_PARTITION variable=col_edge complete
#pragma HLS ARRAY_PARTITION variable=row_edge complete
    for (int m = 0; m < EDGE_BANKS; m++) {
        const int col = w.col_lo + ((m - w.col_lo) & (EDGE_BANKS - 1));
        const int row = w.row_lo + ((m - w.row_lo) & (EDGE_BANKS - 1));
        col_edge[m] = col_edges_BRAM[m][(col / EDGE_BANKS) & (EDGE_DEPTH - 1)];
        row_edge[m] = row_edges_BRAM[m][(row / EDGE_BANKS) & (EDGE_DEPTH - 1)];
    }
    for (int j = 0; j < WINDOW; j++) {
        const EdgePair ce = col_edge[(w.col_lo + j) & (EDGE_BANKS - 1)];
        const EdgePair re = row_edge[(w.row_lo + j) & (EDGE_BANKS - 1)];
        ow[j] = w.col_lo + j <= w.col_hi ? overlap_between(ce.lo, ce.hi, w.xl, w.xh) : 0.0f;
        oh[j] = w.row_lo + j <= w.row_hi ? overlap_between(re.lo, re.hi, w.yl, w.yh) : 0.0f;
    }
}

// Two slots for one producer. A macro TILE is a wide footprint clipped to one 4 x 4 block of the bank grid,
// columns clip_col..clip_col+3, rows clip_row..clip_row+3; a tile pair is two vertically adjacent tiles of
// one footprint (#48, HANDOFF_48_macro_tiles_20261022.md). `end`: the reader is done with this producer. Meow.
struct SlotPair {
    float x[SLOTS_PER_DEAL], y[SLOTS_PER_DEAL];
    uint32_t footprint[SLOTS_PER_DEAL];
    uint32_t beat;                         // the beat dealt; the force gather's lanes form each slot number from it. Meow.
    uint16_t clip_col, clip_row[SLOTS_PER_DEAL];
    bool tile, end;
};
struct BankUpdate { uint16_t addr; uint32_t inc; bool last; };   // last: this producer is done

// A producer's cell as the bank-column units take it (#48 "send cells, not deposits"): the amounts are the
// outer product ow[dc] * ohw[dr], so the 4 + 4 factors and the window corner are enough. col_mask bit dc:
// the cell is live and ow[dc] > 0; row_mask bit dr: oh[dr] > 0, the golden's own test (not ohw > 0). Meow.
struct PreparedCell {
    float ow[WINDOW], ohw[WINDOW];
    uint16_t col_lo, row_lo;
    uint8_t col_mask, row_mask;
    bool end;
};

// A wide footprint's tile range, in tile units (4 bins), and what a producer needs to recompute its window. Meow.
struct WideEntry { float x, y; uint32_t footprint; uint16_t tile_col_lo, tile_col_hi, tile_row_lo, tile_row_hi; };
constexpr int WIDE_CHUNK    = 256;    // wide footprints windowed, then tiled, per round of the reader
constexpr int TILE_PAIRS_MAX = 1 << 20;   // tripcount hint only

// The reader's first two phases: bin i's edges on both axes, as overlap_x / overlap_y form them (int -> float,
// multiply, add), then the footprint table with each weight times `weight_scale` (the deposit's fixed_scale, sw_flat's
// fp.weight *= fixed_scale; the gather's lambda, its lambda * weight), to every producer's own copy, and the unscaled
// table into shape_BRAM. Shared by deal_slots and the combined kernel's walk_reader. Meow.
static void deal_edges_table(const densrec::Footprint* footprints_DDR, int num_footprints, float weight_scale,
                             int grid_bins, float bin_w, float bin_h, hls::stream<BinEdges> edges_out[PRODUCERS],
                             hls::stream<densrec::Footprint> table_out[PRODUCERS],
                             densrec::Footprint shape_BRAM[densrec::FOOTPRINT_TABLE_MAX]) {
#pragma HLS INLINE
deal_edges:
    for (int i = 0; i < grid_bins; i++) {
#pragma HLS LOOP_TRIPCOUNT max=densrec::GRID_MAX
#pragma HLS PIPELINE II=1
        BinEdges e;
        e.x_lo = i * bin_w;  e.x_hi = e.x_lo + bin_w;
        e.y_lo = i * bin_h;  e.y_hi = e.y_lo + bin_h;
        for (int p = 0; p < PRODUCERS; p++) edges_out[p].write(e);
    }
deal_table:
    for (int i = 0; i < num_footprints; i++) {
#pragma HLS LOOP_TRIPCOUNT max=densrec::FOOTPRINT_TABLE_MAX
#pragma HLS PIPELINE II=1
        densrec::Footprint fp = footprints_DDR[i];
        shape_BRAM[i] = fp;
        fp.weight = fp.weight * weight_scale;
        for (int p = 0; p < PRODUCERS; p++) table_out[p].write(fp);
    }
}

// One beat of the three slot streams: producer p takes slots SLOTS_PER_DEAL * p .. + SLOTS_PER_DEAL - 1 as one FIFO
// word, so it reads its FIFO every SLOTS_PER_DEAL cycles and a beat per cycle keeps all of them busy. Meow.
static void deal_beat(const pinrec::SlotBeat* pos_x_DDR, const pinrec::SlotBeat* pos_y_DDR,
                      const densrec::FootprintBeat* footprint_idx_DDR, int beat, hls::stream<SlotPair> slots_out[PRODUCERS]) {
#pragma HLS INLINE
    const pinrec::SlotBeat x_beat = pos_x_DDR[beat], y_beat = pos_y_DDR[beat];
    const densrec::FootprintBeat idx_beat = footprint_idx_DDR[beat];
    for (int p = 0; p < PRODUCERS; p++) {
        SlotPair pair;
        pair.tile = false; pair.end = false; pair.clip_col = 0; pair.beat = (uint32_t)beat;
        for (int k = 0; k < SLOTS_PER_DEAL; k++) {
            pair.x[k] = x_beat.v[SLOTS_PER_DEAL * p + k];
            pair.y[k] = y_beat.v[SLOTS_PER_DEAL * p + k];
            pair.footprint[k] = idx_beat.idx[SLOTS_PER_DEAL * p + k];
            pair.clip_row[k] = 0;
        }
        slots_out[p].write(pair);
    }
}

// The wide footprints of [first_slow, last_slow) as macro tiles, WIDE_CHUNK per round. Order does not matter: the
// bank adds are integer. Meow.
static void deal_wide(const pinrec::SlotBeat* pos_x_DDR, const pinrec::SlotBeat* pos_y_DDR,
                      const densrec::SlowSlot* slow_slots_DDR, int first_slow, int last_slow,
                      const densrec::Footprint shape_BRAM[densrec::FOOTPRINT_TABLE_MAX], int grid_bins,
                      float inv_bin_w, float inv_bin_h, hls::stream<SlotPair> slots_out[PRODUCERS]) {
#pragma HLS INLINE
    int next_producer = 0;
deal_wide:
    for (int chunk = first_slow; chunk < last_slow; chunk += WIDE_CHUNK) {
        const int chunk_size = last_slow - chunk < WIDE_CHUNK ? last_slow - chunk : WIDE_CHUNK;
        WideEntry wide_BRAM[WIDE_CHUNK];
        int chunk_pairs = 0;
    find_wide:
        for (int i = 0; i < chunk_size; i++) {
#pragma HLS LOOP_TRIPCOUNT max=WIDE_CHUNK
#pragma HLS PIPELINE II=2   // slow_slots and pos_y share a port
            // (1) The slot's position, by slot number, and its window, as its producer will compute it.
            // (2) Its tile range, and how many vertical tile pairs that is. Meow.
            const densrec::SlowSlot slow = slow_slots_DDR[chunk + i];
            const float x = pos_x_DDR[slow.slot / pinrec::LANES].v[slow.slot % pinrec::LANES];
            const float y = pos_y_DDR[slow.slot / pinrec::LANES].v[slow.slot % pinrec::LANES];
            const Window w = footprint_window(x, y, shape_BRAM[slow.footprint], grid_bins, inv_bin_w, inv_bin_h);
            WideEntry e;
            e.x = x; e.y = y; e.footprint = slow.footprint;
            e.tile_col_lo = w.col_lo / WINDOW; e.tile_col_hi = w.col_hi / WINDOW;
            e.tile_row_lo = w.row_lo / WINDOW; e.tile_row_hi = w.row_hi / WINDOW;
            wide_BRAM[i] = e;
            chunk_pairs += (e.tile_col_hi - e.tile_col_lo + 1) * ((e.tile_row_hi - e.tile_row_lo + SLOTS_PER_DEAL) / SLOTS_PER_DEAL);
        }
        // One tile pair per cycle, round robin over the producers: (tile_col, tile_row) and the tile below it,
        // or NO_DEPOSIT if the window ends first. `next` is the following entry, read a cycle ahead, so moving
        // to it needs no BRAM read in the loop's recurrence. Meow.
        int entry = 0, tile_col = wide_BRAM[0].tile_col_lo, tile_row = wide_BRAM[0].tile_row_lo;
        WideEntry current = wide_BRAM[0];
    expand_wide:
        for (int t = 0; t < chunk_pairs; t++) {
#pragma HLS LOOP_TRIPCOUNT max=TILE_PAIRS_MAX
#pragma HLS PIPELINE II=1
            const WideEntry next = wide_BRAM[(entry + 1) & (WIDE_CHUNK - 1)];
            SlotPair pair;
            pair.tile = true; pair.end = false; pair.clip_col = WINDOW * tile_col; pair.beat = 0;
            for (int k = 0; k < SLOTS_PER_DEAL; k++) {
                pair.x[k] = current.x; pair.y[k] = current.y;
                pair.footprint[k] = tile_row + k <= current.tile_row_hi ? current.footprint : densrec::NO_DEPOSIT;
                pair.clip_row[k] = WINDOW * (tile_row + k);
            }
            for (int p = 0; p < PRODUCERS; p++)
                if (p == next_producer) slots_out[p].write(pair);
            next_producer = (next_producer + 1) & (PRODUCERS - 1);
            if (tile_row + SLOTS_PER_DEAL <= current.tile_row_hi) {
                tile_row += SLOTS_PER_DEAL;
            } else if (tile_col < current.tile_col_hi) {
                tile_col++; tile_row = current.tile_row_lo;
            } else {
                entry++; current = next; tile_col = next.tile_col_lo; tile_row = next.tile_row_lo;
            }
        }
    }
}

static void deal_end(hls::stream<SlotPair> slots_out[PRODUCERS]) {
#pragma HLS INLINE
    for (int p = 0; p < PRODUCERS; p++) {
        SlotPair done;
        done.tile = false; done.end = true; done.clip_col = 0; done.beat = 0;
        for (int k = 0; k < SLOTS_PER_DEAL; k++) {
            done.x[k] = 0.0f; done.y[k] = 0.0f; done.footprint[k] = densrec::NO_DEPOSIT; done.clip_row[k] = 0;
        }
        slots_out[p].write(done);
    }
}

// The region's reader: the edges and the table (weights times fixed_scale), then one beat per cycle, then the wide
// footprints of [first_slow, last_slow) as macro tiles, then `end` to every producer. The dealing is by lane, so a
// producer's share of real cells depends on the slot order; accepted (#48, 2026-10-29), to be measured, not modelled. Meow.
static void deal_slots(const pinrec::SlotBeat* pos_x_DDR, const pinrec::SlotBeat* pos_y_DDR,
                       const densrec::FootprintBeat* footprint_idx_DDR, int first_beat, int last_beat,
                       const densrec::SlowSlot* slow_slots_DDR, int first_slow, int last_slow,
                       const densrec::Footprint* footprints_DDR, int num_footprints, float fixed_scale,
                       int grid_bins, float bin_w, float bin_h, float inv_bin_w, float inv_bin_h,
                       hls::stream<BinEdges> edges_out[PRODUCERS],
                       hls::stream<densrec::Footprint> table_out[PRODUCERS], hls::stream<SlotPair> slots_out[PRODUCERS]) {
    densrec::Footprint shape_BRAM[densrec::FOOTPRINT_TABLE_MAX];   // the reader's own copy, to window wide slots
    deal_edges_table(footprints_DDR, num_footprints, fixed_scale, grid_bins, bin_w, bin_h, edges_out, table_out, shape_BRAM);
deal_beats:
    for (int beat = first_beat; beat < last_beat; beat++) {
#pragma HLS LOOP_TRIPCOUNT max=SLOT_BEATS_MAX
#pragma HLS PIPELINE II=1
        deal_beat(pos_x_DDR, pos_y_DDR, footprint_idx_DDR, beat, slots_out);
    }
    deal_wide(pos_x_DDR, pos_y_DDR, slow_slots_DDR, first_slow, last_slow, shape_BRAM, grid_bins, inv_bin_w, inv_bin_h,
              slots_out);
    deal_end(slots_out);
}

// A producer's first two phases: its bin edges per axis (bin i in bank i % 4 at address i / 4, so any 4 consecutive
// bins are one read per bank), then its footprint table. Shared by produce and the combined kernel's density_lane. Meow.
static void load_lane_tables(hls::stream<BinEdges>& edges_in, hls::stream<densrec::Footprint>& table_in,
                             int num_footprints, int grid_bins, EdgePair col_edges_BRAM[EDGE_BANKS][EDGE_DEPTH],
                             EdgePair row_edges_BRAM[EDGE_BANKS][EDGE_DEPTH],
                             densrec::Footprint table_BRAM[densrec::FOOTPRINT_TABLE_MAX]) {
#pragma HLS INLINE
load_edges:
    for (int i = 0; i < grid_bins; i++) {
#pragma HLS LOOP_TRIPCOUNT max=densrec::GRID_MAX
#pragma HLS PIPELINE II=1
        const BinEdges e = edges_in.read();
        col_edges_BRAM[i % EDGE_BANKS][i / EDGE_BANKS] = EdgePair{e.x_lo, e.x_hi};
        row_edges_BRAM[i % EDGE_BANKS][i / EDGE_BANKS] = EdgePair{e.y_lo, e.y_hi};
    }
load_table:
    for (int i = 0; i < num_footprints; i++) {
#pragma HLS LOOP_TRIPCOUNT max=densrec::FOOTPRINT_TABLE_MAX
#pragma HLS PIPELINE II=1
        table_BRAM[i] = table_in.read();
    }
}

// Slot k of a pair: its footprint and window, and the window's overlap lengths per column (ow) and row (oh). A
// NO_DEPOSIT slot (nothing to deposit, or a slow slot's place in the beats) reads entry 0 so the pipeline never
// branches; `live` false marks it. A tile's window is the footprint's, clipped to the tile's 4 x 4 bins. Meow.
static void slot_overlaps(const SlotPair& pair, int k, const densrec::Footprint table_BRAM[densrec::FOOTPRINT_TABLE_MAX],
                          const EdgePair col_edges_BRAM[EDGE_BANKS][EDGE_DEPTH],
                          const EdgePair row_edges_BRAM[EDGE_BANKS][EDGE_DEPTH], int grid_bins, float inv_bin_w,
                          float inv_bin_h, densrec::Footprint& fp, bool& live, Window& w, float ow[WINDOW], float oh[WINDOW]) {
#pragma HLS INLINE
    const uint32_t idx = pair.footprint[k];
    live = idx != densrec::NO_DEPOSIT;
    fp = table_BRAM[live ? idx : 0];
    w = footprint_window(pair.x[k], pair.y[k], fp, grid_bins, inv_bin_w, inv_bin_h);
    if (pair.tile) {
        const int clip_col = pair.clip_col, clip_row = pair.clip_row[k];
        if (w.col_lo < clip_col)              w.col_lo = clip_col;
        if (w.col_hi > clip_col + WINDOW - 1) w.col_hi = clip_col + WINDOW - 1;
        if (w.row_lo < clip_row)              w.row_lo = clip_row;
        if (w.row_hi > clip_row + WINDOW - 1) w.row_hi = clip_row + WINDOW - 1;
    }
    window_overlaps(w, col_edges_BRAM, row_edges_BRAM, ow, oh);
}

// The cell the units take: the weight folds into the 4 row factors once, ow * (oh * weight), 4 + 16 multiplies, not 32
// (sw_flat for_each_overlap<WEIGHT_ON_ROWS>, Mark 2026-11-13). A cell with no column or no row left is not sent. Meow.
static PreparedCell prepared_cell(const Window& w, const float ow[WINDOW], const float oh[WINDOW], float weight, bool live) {
#pragma HLS INLINE
    PreparedCell cell;
    cell.col_lo = w.col_lo; cell.row_lo = w.row_lo; cell.col_mask = 0; cell.row_mask = 0; cell.end = false;
    for (int j = 0; j < WINDOW; j++) {
        cell.ow[j] = ow[j];
        cell.ohw[j] = oh[j] * weight;
        if (live && ow[j] > 0.0f) cell.col_mask |= 1 << j;
        if (oh[j] > 0.0f)         cell.row_mask |= 1 << j;
    }
    return cell;
}

static PreparedCell cells_end() {
#pragma HLS INLINE
    PreparedCell done;
    done.col_lo = 0; done.row_lo = 0; done.col_mask = 0; done.row_mask = 0; done.end = true;
    for (int j = 0; j < WINDOW; j++) { done.ow[j] = 0.0f; done.ohw[j] = 0.0f; }
    return done;
}

// One producer: its bin edges and footprint table, then one cell or macro tile per cycle until the reader's
// `end`; each cell goes to its lane's chain of bank-column units as a PreparedCell. Meow.
static void produce(hls::stream<BinEdges>& edges_in, hls::stream<densrec::Footprint>& table_in, int num_footprints,
                    hls::stream<SlotPair>& slots_in, int grid_bins, float inv_bin_w, float inv_bin_h,
                    hls::stream<PreparedCell>& to_units) {
    EdgePair col_edges_BRAM[EDGE_BANKS][EDGE_DEPTH], row_edges_BRAM[EDGE_BANKS][EDGE_DEPTH];
#pragma HLS ARRAY_PARTITION variable=col_edges_BRAM complete dim=1
#pragma HLS ARRAY_PARTITION variable=row_edges_BRAM complete dim=1
#pragma HLS BIND_STORAGE variable=col_edges_BRAM type=ram_1p impl=bram
#pragma HLS BIND_STORAGE variable=row_edges_BRAM type=ram_1p impl=bram
    densrec::Footprint table_BRAM[densrec::FOOTPRINT_TABLE_MAX];
    load_lane_tables(edges_in, table_in, num_footprints, grid_bins, col_edges_BRAM, row_edges_BRAM, table_BRAM);
    SlotPair pair;
produce_cells:
    for (int s = 0; ; s++) {
#pragma HLS LOOP_TRIPCOUNT max=SLOTS_PER_DEAL*SLOT_BEATS_MAX
#pragma HLS PIPELINE II=1
        // (1) A new pair every SLOTS_PER_DEAL cycles; k picks this cycle's slot of it.
        // (2) Footprint, window, overlap lengths; (3) the cell, if any of it is left. Meow.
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
        const PreparedCell cell = prepared_cell(w, ow, oh, fp.weight, live);
        if (cell.col_mask != 0 && cell.row_mask != 0) to_units.write(cell);
    }
    to_units.write(cells_end());
}

// Bank-column unit UNIT of one lane: banks 8 * UNIT .. 8 * UNIT + 7, every bin whose col % 8 is UNIT. A 4-wide
// window holds at most one such column, so a cell gives this unit at most 4 deposits, in 4 different banks. Same
// float product and rounding as the golden, ow * (oh * weight) (sw_flat for_each_overlap<true>). Meow.
template <int UNIT>
static void unit_deposits(const PreparedCell& cell, hls::stream<BankUpdate> to_bank[BANK_SIDE]) {
#pragma HLS INLINE
    const int dc = (UNIT - cell.col_lo) & (BANK_SIDE - 1);
    const bool has_column = dc < WINDOW && ((cell.col_mask >> dc) & 1);
    const float ow = cell.ow[dc & (WINDOW - 1)];
    const int column_base = ((cell.col_lo + dc) / BANK_SIDE) * BANK_PITCH;
    uint32_t inc[WINDOW];
#pragma HLS ARRAY_PARTITION variable=inc complete
    for (int dr = 0; dr < WINDOW; dr++) inc[dr] = to_fixed_by_shift(ow * cell.ohw[dr]);
    for (int bank_row = 0; bank_row < BANK_SIDE; bank_row++) {
        const int dr = (bank_row - cell.row_lo) & (BANK_SIDE - 1);
        if (has_column && dr < WINDOW && ((cell.row_mask >> dr) & 1))
            to_bank[bank_row].write(BankUpdate{(uint16_t)(column_base + (cell.row_lo + dr) / BANK_SIDE), inc[dr], false});
    }
}

// A unit in the middle of its lane's chain: pass every cell on, then deposit its own bins. The chain, not a
// fan-out from the producer, keeps each lane one ~290-bit trunk past the URAM columns. Meow.
template <int UNIT>
static void deposit_unit(hls::stream<PreparedCell>& cells_in, hls::stream<PreparedCell>& cells_next,
                         hls::stream<BankUpdate> to_bank[BANK_SIDE]) {
unit_cells:
    for (;;) {
#pragma HLS LOOP_TRIPCOUNT max=SLOTS_PER_DEAL*SLOT_BEATS_MAX
#pragma HLS PIPELINE II=1
        const PreparedCell cell = cells_in.read();
        cells_next.write(cell);
        if (cell.end) break;
        unit_deposits<UNIT>(cell, to_bank);
    }
    for (int bank_row = 0; bank_row < BANK_SIDE; bank_row++) {
#pragma HLS UNROLL
        to_bank[bank_row].write(BankUpdate{0, 0, true});
    }
}

// The last unit of a chain: nothing to pass on. Meow.
template <int UNIT>
static void deposit_unit_tail(hls::stream<PreparedCell>& cells_in, hls::stream<BankUpdate> to_bank[BANK_SIDE]) {
unit_cells:
    for (;;) {
#pragma HLS LOOP_TRIPCOUNT max=SLOTS_PER_DEAL*SLOT_BEATS_MAX
#pragma HLS PIPELINE II=1
        const PreparedCell cell = cells_in.read();
        if (cell.end) break;
        unit_deposits<UNIT>(cell, to_bank);
    }
    for (int bank_row = 0; bank_row < BANK_SIDE; bank_row++) {
#pragma HLS UNROLL
        to_bank[bank_row].write(BankUpdate{0, 0, true});
    }
}

// One bank column COL (banks 8 * COL .. 8 * COL + 7): each bank takes one update per cycle from its lanes' units and
// adds it in, until every lane has said `last`. One process per bank column, not one for all 64 banks (try 7 of the
// placer_pl link, 2026-11-28): a single pipeline's enable and exit reached every bank column, five clock regions
// apart, and density's corner did not route. Each column now has its own pipeline, counts and exit, beside its banks;
// the region still ends only when all 8 have seen every lane's `last`. From banked_top.cpp (#48). Meow.
// The body, inline, so the combined kernel's bank_column can run it before its gather pass. Meow.
template <int COL>
static void drain_column_updates(hls::stream<BankUpdate> from[PRODUCERS][BANK_SIDE], rho_word rho_URAM[NUM_BANKS][BANK_WORDS]) {
#pragma HLS INLINE
    uint8_t  finished[BANK_SIDE];
    uint16_t fwd_addr[BANK_SIDE][FORWARD_DEPTH + 1];   // +1: FORWARD_DEPTH = 0 must still compile
    rho_word fwd_value[BANK_SIDE][FORWARD_DEPTH + 1];
    bool     fwd_valid[BANK_SIDE][FORWARD_DEPTH + 1];
#pragma HLS ARRAY_PARTITION variable=finished complete
#pragma HLS ARRAY_PARTITION variable=fwd_addr complete dim=0
#pragma HLS ARRAY_PARTITION variable=fwd_value complete dim=0
#pragma HLS ARRAY_PARTITION variable=fwd_valid complete dim=0
    for (int r = 0; r < BANK_SIDE; r++) {
#pragma HLS UNROLL
        finished[r] = 0;
        for (int d = 0; d <= FORWARD_DEPTH; d++) fwd_valid[r][d] = false;
    }
    bool done = false, all_finished = false;
drain:
    while (!done) {
#pragma HLS PIPELINE II=1
#pragma HLS DEPENDENCE variable=rho_URAM inter false   // safe ONLY because of the forwarding registers
        // The exit drives the pipeline's enables, so it must come straight from a register: the AND over the
        // counts lands in `all_finished` and the exit reads it a cycle later. With the AND on the exit itself,
        // every failing path in Vivado started at finished[]. Two idle cycles. Meow.
        done = all_finished;
        all_finished = true;
        for (int r = 0; r < BANK_SIDE; r++) all_finished &= finished[r] == PRODUCERS;
    banks:
        for (int r = 0; r < BANK_SIDE; r++) {
#pragma HLS UNROLL
            const int b = BANK_SIDE * COL + r;
            // (1) Fixed priority over this bank's 8 FIFOs as a one-hot `take`; only the taken read is
            //     nonzero, so the update is the OR of all 8: a balanced tree, not the 8-deep mux chain
            //     that `if (pick == p) u = read()` became. read_nb, not empty() + read(): a blocking
            //     read stalls the pipeline on empty_n, and that never-true stall reached the URAM
            //     enables (168 FIFO empty_n on EN_A, WNS -0.732). r holds FIFO data on a failed
            //     read in RTL, so it counts only when taken. Meow.
            BankUpdate u{0, 0, false};
            bool got = false;
            for (int p = 0; p < PRODUCERS; p++) {
                BankUpdate r_in;
                const bool take = !got && from[p][r].read_nb(r_in);
                got |= take;
                if (take) { u.addr |= r_in.addr; u.inc |= r_in.inc; u.last |= r_in.last; }
            }
            const bool add = got && !u.last;
            if (got && u.last) finished[r]++;

            // (2) Read, then forward: a register holding a newer value for this address wins, newest last. Meow.
            rho_word current = rho_URAM[b][u.addr];
            for (int d = FORWARD_DEPTH - 1; d >= 0; d--)
                if (fwd_valid[r][d] && fwd_addr[r][d] == u.addr) current = fwd_value[r][d];
            const rho_word updated = current + u.inc;

            // (3) Write back the PREVIOUS cycle's sum (forwarding slot 0), so the store's data is a register
            //     and the URAM read -> select -> add path ends in fwd_value. Every real update is followed
            //     by at least one more cycle (its bank's `last`s come after it), so none is left unwritten. Meow.
            if (fwd_valid[r][0]) rho_URAM[b][fwd_addr[r][0]] = fwd_value[r][0];
            for (int d = FORWARD_DEPTH; d > 0; d--) {
                fwd_addr[r][d] = fwd_addr[r][d - 1]; fwd_value[r][d] = fwd_value[r][d - 1]; fwd_valid[r][d] = fwd_valid[r][d - 1];
            }
            fwd_addr[r][0] = u.addr; fwd_value[r][0] = updated; fwd_valid[r][0] = add;
        }
    }
}
template <int COL>
static void drain_bank_column(hls::stream<BankUpdate> from[PRODUCERS][BANK_SIDE], rho_word rho_URAM[NUM_BANKS][BANK_WORDS]) {
    drain_column_updates<COL>(from, rho_URAM);
}

// The deposit of beats [first_beat, last_beat) and of the wide footprints [first_slow, last_slow) as macro
// tiles. Explicit calls, one per process, as a DATAFLOW region wants: the producers, then each lane's chain of
// 8 bank-column units, then the 8 bank columns. bank_FIFO[unit][lane][bank_row]: grouped by bank column, so each
// drain_bank_column takes its own column's streams and nothing else. Meow.
#define BIN_DENSITY_LANE(l)                                                                                   \
    produce(edges_FIFO[l], table_FIFO[l], num_footprints, slot_FIFO[l], grid_bins, inv_bin_w, inv_bin_h,       \
            cell_FIFO[l][0]);                                                                                 \
    deposit_unit<0>(cell_FIFO[l][0], cell_FIFO[l][1], bank_FIFO[0][l]);                                       \
    deposit_unit<1>(cell_FIFO[l][1], cell_FIFO[l][2], bank_FIFO[1][l]);                                       \
    deposit_unit<2>(cell_FIFO[l][2], cell_FIFO[l][3], bank_FIFO[2][l]);                                       \
    deposit_unit<3>(cell_FIFO[l][3], cell_FIFO[l][4], bank_FIFO[3][l]);                                       \
    deposit_unit<4>(cell_FIFO[l][4], cell_FIFO[l][5], bank_FIFO[4][l]);                                       \
    deposit_unit<5>(cell_FIFO[l][5], cell_FIFO[l][6], bank_FIFO[5][l]);                                       \
    deposit_unit<6>(cell_FIFO[l][6], cell_FIFO[l][7], bank_FIFO[6][l]);                                       \
    deposit_unit_tail<7>(cell_FIFO[l][7], bank_FIFO[7][l]);
static void deposit_region(const pinrec::SlotBeat* pos_x_DDR, const pinrec::SlotBeat* pos_y_DDR,
                           const densrec::FootprintBeat* footprint_idx_DDR, int first_beat, int last_beat,
                           const densrec::SlowSlot* slow_slots_DDR, int first_slow, int last_slow,
                           const densrec::Footprint* footprints_DDR, int num_footprints, float fixed_scale, int grid_bins,
                           float bin_w, float bin_h, float inv_bin_w, float inv_bin_h, rho_word rho_URAM[NUM_BANKS][BANK_WORDS]) {
#pragma HLS DATAFLOW
    hls::stream<BinEdges> edges_FIFO[PRODUCERS];
    hls::stream<densrec::Footprint> table_FIFO[PRODUCERS];
    hls::stream<SlotPair> slot_FIFO[PRODUCERS];
    hls::stream<PreparedCell> cell_FIFO[PRODUCERS][BANK_SIDE];
    hls::stream<BankUpdate> bank_FIFO[BANK_SIDE][PRODUCERS][BANK_SIDE];
#pragma HLS STREAM variable=edges_FIFO depth=2
#pragma HLS STREAM variable=table_FIFO depth=2
#pragma HLS STREAM variable=slot_FIFO depth=4
#pragma HLS STREAM variable=cell_FIFO depth=2
#pragma HLS STREAM variable=bank_FIFO depth=BANK_FIFO_DEPTH
    deal_slots(pos_x_DDR, pos_y_DDR, footprint_idx_DDR, first_beat, last_beat, slow_slots_DDR, first_slow, last_slow,
               footprints_DDR, num_footprints, fixed_scale, grid_bins, bin_w, bin_h, inv_bin_w, inv_bin_h,
               edges_FIFO, table_FIFO, slot_FIFO);
    BIN_DENSITY_LANE(0)
    BIN_DENSITY_LANE(1)
    BIN_DENSITY_LANE(2)
    BIN_DENSITY_LANE(3)
#if BIN_PRODUCERS > 4
    BIN_DENSITY_LANE(4)
    BIN_DENSITY_LANE(5)
    BIN_DENSITY_LANE(6)
    BIN_DENSITY_LANE(7)
#endif
    drain_bank_column<0>(bank_FIFO[0], rho_URAM);
    drain_bank_column<1>(bank_FIFO[1], rho_URAM);
    drain_bank_column<2>(bank_FIFO[2], rho_URAM);
    drain_bank_column<3>(bank_FIFO[3], rho_URAM);
    drain_bank_column<4>(bank_FIFO[4], rho_URAM);
    drain_bank_column<5>(bank_FIFO[5], rho_URAM);
    drain_bank_column<6>(bank_FIFO[6], rho_URAM);
    drain_bank_column<7>(bank_FIFO[7], rho_URAM);
}
#undef BIN_DENSITY_LANE

// XPlace's overflow_fn (run_placement_nesterov.py:41) numerator: sum over bins of max(0, rho - cap), in
// fixed units. One address in every bank is one aligned 8x8 tile: 64 bins per cycle, one per bank.
// Integer adds are exact and one cycle, so a plain tree and one accumulator hold II=1. Meow.
static uint64_t overflow_excess_sum(const rho_word rho_URAM[NUM_BANKS][BANK_WORDS], int grid_bins, uint32_t overflow_cap) {
    uint64_t excess_sum = 0;
    const int tiles_per_axis = grid_bins / BANK_SIDE;
    int tile_col = 0, tile_row = 0;   // counters, not a / tiles_per_axis: that would be a run-time divide. Meow.
reduce:
    for (int t = 0; t < tiles_per_axis * tiles_per_axis; t++) {
#pragma HLS LOOP_TRIPCOUNT max=BANK_WORDS
#pragma HLS PIPELINE II=1
        // (1) Read address a in all 64 banks: the 8x8 tile of bins at (tile_col, tile_row). On a grid
        //     below GRID_MAX the words with tile_row >= tiles_per_axis are never visited: never loaded.
        // (2) Each bin's excess over the cap, clipped at zero.
        // (3) Adder tree: 64 -> 32 -> ... -> 1, six levels.
        // (4) Add the tile's total to the running sum. Meow.
        uint64_t excess[NUM_BANKS];
#pragma HLS ARRAY_PARTITION variable=excess complete
        const int a = tile_col * BANK_PITCH + tile_row;
        if (++tile_row == tiles_per_axis) { tile_row = 0; tile_col++; }
        for (int b = 0; b < NUM_BANKS; b++) {
            const uint64_t q = (uint64_t)rho_URAM[b][a];
            excess[b] = q > overflow_cap ? q - overflow_cap : 0;
        }
        for (int width = NUM_BANKS / 2; width > 0; width /= 2)   // in place: slot j is read before it is rewritten
            for (int j = 0; j < width; j++) excess[j] = excess[2 * j] + excess[2 * j + 1];
        excess_sum += excess[0];
    }
    return excess_sum;
}

// rho_URAM <- fixed_base_DDR, one beat per cycle. Shared by bin_density and the combined kernel's density_CU. Meow.
static void load_base_map(const densrec::FixedBeat* fixed_base_DDR, int grid_bins, rho_word rho_URAM[NUM_BANKS][BANK_WORDS]) {
#pragma HLS INLINE
    const int grid_beats = grid_bins * grid_bins / pinrec::LANES;
    const int beats_per_col = grid_bins / pinrec::LANES;
load_base:
    for (int beat = 0, col = 0, k = 0; beat < grid_beats; beat++) {
#pragma HLS LOOP_TRIPCOUNT max=densrec::GRID_MAX*densrec::GRID_MAX/16
#pragma HLS PIPELINE II=1
        // (1) Beat `beat` is rows 16k..16k+15 of column col. (2) Its lanes 0..7 go to address 2k and
        //     lanes 8..15 to 2k+1 of the 8 banks of bank column col % 8. Constant bank indices, each
        //     write enabled only in the selected bank column, so every bank has exactly two ports' worth. Meow.
        const densrec::FixedBeat in = fixed_base_DDR[beat];
        const int addr = (col / BANK_SIDE) * BANK_PITCH + 2 * k;
        for (int bank_col = 0; bank_col < BANK_SIDE; bank_col++)
            for (int bank_row = 0; bank_row < BANK_SIDE; bank_row++)
                if (bank_col == col % BANK_SIDE) {
                    rho_URAM[BANK_SIDE * bank_col + bank_row][addr]     = in.q[bank_row];
                    rho_URAM[BANK_SIDE * bank_col + bank_row][addr + 1] = in.q[BANK_SIDE + bank_row];
                }
        if (++k == beats_per_col) { k = 0; col++; }
    }
}

// rho_DDR <- (float)rho_URAM * rho_unit, one beat per cycle, in 32 x 32 tiles (format/field_tiles.hpp, the layout the
// field mover reads): beat n is bin column col, rows 16k .. 16k + 15, with n = fieldtile::beat_of(col, k, grid_bins).
// Tiles let the field mover's pass 0 hand each AIE lane 4 beats in turn, as its other passes do; in column order one
// lane got 128 beats in a row. grid_bins must be a multiple of 32. Meow.
static void drain_map(int grid_bins, float rho_unit, const rho_word rho_URAM[NUM_BANKS][BANK_WORDS], pinrec::SlotBeat* rho_DDR) {
#pragma HLS INLINE
    constexpr int TILE = 32, TILE_BEATS = TILE * TILE / pinrec::LANES;
    const int grid_beats = grid_bins * grid_bins / pinrec::LANES;
    const int tiles_per_band = grid_bins / TILE;
drain:
    for (int beat = 0, tile_beat = 0, row_tile = 0, band = 0; beat < grid_beats; beat++) {
#pragma HLS LOOP_TRIPCOUNT max=densrec::GRID_MAX*densrec::GRID_MAX/16
#pragma HLS PIPELINE II=1
        // Tile (band, row_tile), its beat tile_beat: column 32 band + tile_beat / 2, rows 16k .. +15. Meow.
        const int col = TILE * band + tile_beat / 2, k = 2 * row_tile + tile_beat % 2;
        // The load_base walk in reverse: read address 2k and 2k+1 in all 64 banks (constant indices, two
        // reads per bank), keep the bank column col % 8, convert each to float bin areas (count x 2^-F). Meow.
        const int addr = (col / BANK_SIDE) * BANK_PITCH + 2 * k;
        rho_word low[BANK_SIDE][BANK_SIDE], high[BANK_SIDE][BANK_SIDE];
#pragma HLS ARRAY_PARTITION variable=low complete dim=0
#pragma HLS ARRAY_PARTITION variable=high complete dim=0
        for (int bank_col = 0; bank_col < BANK_SIDE; bank_col++)
            for (int bank_row = 0; bank_row < BANK_SIDE; bank_row++) {
                low[bank_col][bank_row]  = rho_URAM[BANK_SIDE * bank_col + bank_row][addr];
                high[bank_col][bank_row] = rho_URAM[BANK_SIDE * bank_col + bank_row][addr + 1];
            }
        pinrec::SlotBeat out;
        for (int bank_row = 0; bank_row < BANK_SIDE; bank_row++) {
            out.v[bank_row]             = (float)(uint64_t)low[col % BANK_SIDE][bank_row] * rho_unit;
            out.v[BANK_SIDE + bank_row] = (float)(uint64_t)high[col % BANK_SIDE][bank_row] * rho_unit;
        }
        rho_DDR[beat] = out;
        if (++tile_beat == TILE_BEATS) {
            tile_beat = 0;
            if (++row_tile == tiles_per_band) { row_tile = 0; band++; }
        }
    }
}

// The deposit on the caller's banks, so the combined kernel can share them with the force gather. Meow.
static void bin_density(
        const pinrec::SlotBeat*        pos_x_DDR,        // [num_slot_beats] slot-major, lower-left x, die frame
        const pinrec::SlotBeat*        pos_y_DDR,        // [num_slot_beats] same for y
        const densrec::FootprintBeat*  footprint_idx_DDR, // [num_slot_beats] per slot: table index, or NO_DEPOSIT
                                                         // (nothing to deposit, or a slow slot)
        int                            num_slot_beats,   // the whole slot range: every chunk, then the fillers
        int                            num_cell_beats,   // beats before the filler tail: first_filler_slot / 16
        const densrec::SlowSlot*       slow_slots_DDR,   // [num_slow] slots too wide for the window, ascending
        int                            num_slow_cells,   // slow slots before the filler tail
        int                            num_slow,
        const densrec::Footprint*      footprints_DDR,   // [num_footprints] the distinct footprints, weight unscaled
        int                            num_footprints,   // <= FOOTPRINT_TABLE_MAX
        const densrec::FixedBeat*      fixed_base_DDR,   // [bins*bins/16] fixed overlap, capped, in fixed units
        int                            grid_bins,        // bins per row, <= GRID_MAX, a multiple of 16
        float                          bin_w,            // bin size, die frame
        float                          bin_h,
        float                          inv_bin_w,        // 1.0f / bin_w, as the host's float divide gives it: the bin index
        float                          inv_bin_h,
        float                          fixed_scale,      // 2^F / bin_area[0]: die-frame area -> fixed units
        float                          rho_unit,         // 2^-F: bin areas per fixed unit
        uint32_t                       overflow_cap,     // to_fixed(bin_w * bin_h * td * fixed_scale): XPlace's uniform cap
        pinrec::SlotBeat*              rho_DDR,          // [bins*bins/16] out: bin density, in bin areas
        uint64_t&                      overflow_excess,  // out: fixed base + cells excess, before the fillers
        rho_word                       rho_URAM[NUM_BANKS][BANK_WORDS]) {
    load_base_map(fixed_base_DDR, grid_bins, rho_URAM);
    // Cells first (fast region, then slow list), then the overflow excess, then the fillers: XPlace's
    // overflow counts cells and fixed nodes but not fillers, so it must be summed between the two. The
    // region's return is the barrier: every bank has taken every producer's `last`. Meow.
    deposit_region(pos_x_DDR, pos_y_DDR, footprint_idx_DDR, 0, num_cell_beats, slow_slots_DDR, 0, num_slow_cells,
                   footprints_DDR, num_footprints, fixed_scale, grid_bins, bin_w, bin_h, inv_bin_w, inv_bin_h, rho_URAM);
    overflow_excess = overflow_excess_sum(rho_URAM, grid_bins, overflow_cap);
    deposit_region(pos_x_DDR, pos_y_DDR, footprint_idx_DDR, num_cell_beats, num_slot_beats, slow_slots_DDR, num_slow_cells,
                   num_slow, footprints_DDR, num_footprints, fixed_scale, grid_bins, bin_w, bin_h, inv_bin_w, inv_bin_h, rho_URAM);
    drain_map(grid_bins, rho_unit, rho_URAM, rho_DDR);
}

static void bin_density_CU(
        const pinrec::SlotBeat*        pos_x_DDR,        // [num_slot_beats] slot-major, lower-left x, die frame
        const pinrec::SlotBeat*        pos_y_DDR,        // [num_slot_beats] same for y
        const densrec::FootprintBeat*  footprint_idx_DDR, // [num_slot_beats] per slot: table index, or NO_DEPOSIT
                                                         // (nothing to deposit, or a slow slot)
        int                            num_slot_beats,   // the whole slot range: every chunk, then the fillers
        int                            num_cell_beats,   // beats before the filler tail: first_filler_slot / 16
        const densrec::SlowSlot*       slow_slots_DDR,   // [num_slow] slots too wide for the window, ascending
        int                            num_slow_cells,   // slow slots before the filler tail
        int                            num_slow,
        const densrec::Footprint*      footprints_DDR,   // [num_footprints] the distinct footprints, weight unscaled
        int                            num_footprints,   // <= FOOTPRINT_TABLE_MAX
        const densrec::FixedBeat*      fixed_base_DDR,   // [bins*bins/16] fixed overlap, capped, in fixed units
        int                            grid_bins,        // bins per row, <= GRID_MAX, a multiple of 16
        float                          bin_w,            // bin size, die frame
        float                          bin_h,
        float                          inv_bin_w,        // 1.0f / bin_w, as the host's float divide gives it: the bin index
        float                          inv_bin_h,
        float                          fixed_scale,      // 2^F / bin_area[0]: die-frame area -> fixed units
        float                          rho_unit,         // 2^-F: bin areas per fixed unit
        uint32_t                       overflow_cap,     // to_fixed(bin_w * bin_h * td * fixed_scale): XPlace's uniform cap
        pinrec::SlotBeat*              rho_DDR,          // [bins*bins/16] out: bin density, in bin areas
        uint64_t&                      overflow_excess) { // out: fixed base + cells excess, before the fillers
    // ram_t2p: URAM is natively true dual port, so load_base and drain take two words per bank per cycle
    // (a whole beat); drain_bank_column uses one port to read and the other to write. Meow.
    ONCHIP_ARRAY rho_word rho_URAM[NUM_BANKS][BANK_WORDS];
#pragma HLS ARRAY_PARTITION variable=rho_URAM complete dim=1
#pragma HLS BIND_STORAGE variable=rho_URAM type=ram_t2p impl=uram latency=3   // registered read: forwarding covers it
    bin_density(pos_x_DDR, pos_y_DDR, footprint_idx_DDR, num_slot_beats, num_cell_beats, slow_slots_DDR, num_slow_cells,
                num_slow, footprints_DDR, num_footprints, fixed_base_DDR, grid_bins, bin_w, bin_h, inv_bin_w, inv_bin_h,
                fixed_scale, rho_unit, overflow_cap, rho_DDR, overflow_excess, rho_URAM);
}

} // namespace plalgo

#endif // PL_BIN_DENSITY_CU_HPP
