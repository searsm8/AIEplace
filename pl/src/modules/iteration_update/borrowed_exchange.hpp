#ifndef PL_ITERATION_UPDATE_BORROWED_EXCHANGE_HPP
#define PL_ITERATION_UPDATE_BORROWED_EXCHANGE_HPP

// borrowed_exchange -- #47 B4 = A: the borrowed copies exchanged inside iteration_update_CU's stream of an
// owner's shared beats, one fused op per cycle (pin_record.hpp FUSED_*). Replaces hpwl_gradient_CU's
// send_borrowed_pass / merge_borrowed_pass, which reloaded the shared rows a second and third time.
//
// Each of the owner's borrowers s has a block in its borrowed rows (packer rule C7) and a ring of
// BORROWED_BUFFER_ROWS rows here; one BRAM per (axis, bank) holds every borrower's (RING_SLOTS). A GROUP moves up to 4 entries between
// the owner beat's lanes and the ring, each entry the next row of its bank; the host puts a group's
// entries in distinct banks, so each bank is addressed by at most one entry. A BEAT moves one
// half-row between the ring and the block in DDR.
//
// These are op steps, inlined into iteration_update_CU's merge_beats and step_beats loops. Meow.

#include "format/pin_record.hpp"

namespace plalgo {

constexpr int MAX_BORROWERS = pinrec::FUSED_MAX_BORROWERS;
constexpr int RING_ROWS     = pinrec::BORROWED_BUFFER_ROWS;
// An op touches one borrower's ring only (op.borrower), so a bank's MAX_BORROWERS rings share one BRAM, the
// borrower in the address's top bits: 1024 x 32 is one RAMB36, where four 256-deep rings took four RAMB18
// (2026-11-11; STEP's ring 256 RAMB18 -> 64 RAMB36). STEP's send only; see merge_load_beat for COMBINE. Meow.
constexpr int RING_SLOTS    = MAX_BORROWERS * RING_ROWS;

static int ring_address(int borrower, int row_count) {
#pragma HLS INLINE
    return borrower * RING_ROWS + (row_count & (RING_ROWS - 1));
}

struct FusedOp {
    bool beat, boundary;
    int  borrower;
    bool valid[pinrec::FUSED_GROUP_ENTRIES];
    int  lane[pinrec::FUSED_GROUP_ENTRIES];
    int  bank[pinrec::FUSED_GROUP_ENTRIES];
};

static FusedOp decode_fused_op(uint64_t op) {
#pragma HLS INLINE
    FusedOp d;
    d.beat     = (op & pinrec::FUSED_BEAT) != 0;
    d.boundary = (op & pinrec::FUSED_BOUNDARY) != 0;
    d.borrower = pinrec::fused_borrower(op);
    for (int e = 0; e < pinrec::FUSED_GROUP_ENTRIES; e++) {
        d.valid[e] = !d.beat && pinrec::fused_entry_valid(op, e);
        d.lane[e]  = pinrec::fused_entry_lane(op, e);
        d.bank[e]  = pinrec::fused_entry_bank(op, e);
    }
    return d;
}

// The entry (if any) addressing bank b: one 4-way compare per bank, so each bank sees one access. Meow.
static int entry_for_bank(const FusedOp& op, int b) {
#pragma HLS INLINE
    int hit = -1;
    for (int e = 0; e < pinrec::FUSED_GROUP_ENTRIES; e++) if (op.valid[e] && op.bank[e] == b) hit = e;
    return hit;
}

// Merge, BEAT: borrower s's next half-row of borrowed gradients, from its block, into its ring. One axis: COMBINE
// runs per axis (#48), so its ring has no second axis (128 BRAM18 that only ever held zeros, until 2026-11-11).
// Loops over s and bank, never a run-time index: indexed writes put 4 mux trees on every register, and the
// schedule of that loop did not finish in 90 min (2026-10-29). Meow.
// The merge keeps a ring per (borrower, bank): with all borrowers in one BRAM, as STEP has, merge_beats did not
// finish scheduling in 3 h 20 min (C-synth, 2026-11-11). Meow.
static void merge_load_beat(const FusedOp& op, const pinrec::SlotBeat& block_beat,
                            float ring_BRAM[MAX_BORROWERS][pinrec::BANKS][RING_ROWS], int beat_count_REG[MAX_BORROWERS]) {
#pragma HLS INLINE
    for (int s = 0; s < MAX_BORROWERS; s++) {
        if (s != op.borrower) continue;
        const int half = beat_count_REG[s] & 1, row = (beat_count_REG[s] >> 1) & (RING_ROWS - 1);
        for (int b = 0; b < pinrec::BANKS; b++)
            if ((b / pinrec::LANES) == half) ring_BRAM[s][b][row] = block_beat.v[b % pinrec::LANES];
        beat_count_REG[s]++;
    }
}

// Merge, GROUP: each addressed bank of borrower s reads its next row; each lane an entry names takes that
// value (the 32 -> 4 gather) and is marked held for the chain. Meow.
static void merge_group(const FusedOp& op, const float ring_BRAM[MAX_BORROWERS][pinrec::BANKS][RING_ROWS],
                        int next_row_REG[MAX_BORROWERS][pinrec::BANKS],
                        float addend_REG[MAX_BORROWERS][pinrec::LANES], bool held_REG[MAX_BORROWERS][pinrec::LANES]) {
#pragma HLS INLINE
    float entry_val[pinrec::FUSED_GROUP_ENTRIES];
#pragma HLS ARRAY_PARTITION variable=entry_val complete dim=0
    for (int e = 0; e < pinrec::FUSED_GROUP_ENTRIES; e++) entry_val[e] = 0.0f;
    for (int s = 0; s < MAX_BORROWERS; s++) {
        if (s != op.borrower) continue;
        for (int b = 0; b < pinrec::BANKS; b++) {
            const int e = entry_for_bank(op, b);
            if (e < 0) continue;
            entry_val[e] = ring_BRAM[s][b][next_row_REG[s][b] & (RING_ROWS - 1)];
            next_row_REG[s][b]++;
        }
    }
    for (int s = 0; s < MAX_BORROWERS; s++) {
        if (s != op.borrower) continue;
        for (int j = 0; j < pinrec::LANES; j++)
            for (int e = 0; e < pinrec::FUSED_GROUP_ENTRIES; e++)
                if (op.valid[e] && op.lane[e] == j) {
                    addend_REG[s][j] = entry_val[e];
                    held_REG[s][j] = true;
                }
    }
}

// Merge, at the BOUNDARY: wirelength + every holding borrower's gradient, borrowers ascending -- B3's and
// M2's order. Selected, not "+ 0.0f" for a borrower that holds nothing: -0.0 + 0.0 is +0.0. Meow.
static float merge_chain(float wl, const float addend[MAX_BORROWERS], const bool held[MAX_BORROWERS]) {
#pragma HLS INLINE
    float sum = wl;
    for (int s = 0; s < MAX_BORROWERS; s++) sum = held[s] ? sum + addend[s] : sum;
    return sum;
}

// Send, GROUP: each entry's new position (owner lane) into its bank's next row of borrower s's ring. Meow.
static void send_group(const FusedOp& op, const float new_pos[2][pinrec::LANES],
                       float ring_BRAM[2][pinrec::BANKS][RING_SLOTS], int next_row_REG[MAX_BORROWERS][pinrec::BANKS]) {
#pragma HLS INLINE
    const int s = op.borrower;
    for (int b = 0; b < pinrec::BANKS; b++) {
        const int e = entry_for_bank(op, b);
        if (e >= 0) {
            const int row = ring_address(s, next_row_REG[s][b]);
            ring_BRAM[0][b][row] = new_pos[0][op.lane[e]];
            ring_BRAM[1][b][row] = new_pos[1][op.lane[e]];
            next_row_REG[s][b]++;
        }
    }
}

// Send, BEAT: borrower s's next half-row (both axes) out of its ring, for its block. Meow.
static void send_drain_beat(const FusedOp& op, const float ring_BRAM[2][pinrec::BANKS][RING_SLOTS],
                            int beat_count_REG[MAX_BORROWERS], pinrec::SlotBeat block_beat[2]) {
#pragma HLS INLINE
    const int s = op.borrower;
    const int half = beat_count_REG[s] & 1, row = ring_address(s, beat_count_REG[s] >> 1);
    for (int axis = 0; axis < 2; axis++)
        for (int j = 0; j < pinrec::LANES; j++) block_beat[axis].v[j] = ring_BRAM[axis][half * pinrec::LANES + j][row];
    beat_count_REG[s]++;
}

} // namespace plalgo

#endif // PL_ITERATION_UPDATE_BORROWED_EXCHANGE_HPP
