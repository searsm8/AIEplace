#ifndef PL_UPDATE_COMBINE_CU_HPP
#define PL_UPDATE_COMBINE_CU_HPP

// update_combine_CU -- the first half of sw_flat's Placer::iteration_update (host/sw_flat/placer/placer.cpp):
// merge_borrowed_gradients + combine_gradients + lipschitz_estimate's gradient sum, ONE AXIS per call (`axis`;
// Mark 2026-11-06, so each axis's force gather can stream into it). next_grad (owned) = WL gradient + each
// borrower's gradient for it - density force; that axis's norms = |P^-1 (g_next - g)|^2, |g_wl|_1,
// |g_density|_1, each summed over the slots of that axis alone (sw_flat combine = "per_axis"); combine_norm
// adds the two. It writes norms[COMBINE_NORMS + COMBINE_AXIS_NORMS * axis, + 3).
//
// The shared beats (below first_private_slot, C8) run beside the owner's fused merge ops
// (borrowed_exchange.hpp); a beat costs one cycle plus its extra ops. Every sum is slot_reduce.hpp's order,
// which sw_flat's `reductions = "lanes"` reproduces. The density force is an input until a force gather
// produces it (#48). Per-lane arithmetic is sw_flat's expression for expression: bit-exact by construction,
// held so by host/sw_flat/test/iteration_update_check.cpp. Split from iteration_update_CU 2026-11-09 (Mark):
// smaller to read, and a ring of its own, so the ring's muxes no longer select between COMBINE and STEP. Meow.

#include "modules/iteration_update/update_streams.hpp"

namespace plalgo {

// One owned or filler beat with its borrowed gradients merged in, on its way to the combine. Meow.
struct MergedBeat {
    pinrec::SlotBeat wl;   // this call's axis: WL gradient + every borrower's
};

// Stage 1: the exchange. Every chunk's fused merge ops beside its owned beats, then the fillers. The ring's
// helpers move both axis slots; this call fills slot 0 with its axis and leaves slot 1 at zero. Meow.
static void merge_stage(int axis, int num_chunks, hls::stream<OwnedSegment>& segments, const uint64_t* fused_ops_DDR,
                        const pinrec::SlotBeat* next_grad_x_DDR, const pinrec::SlotBeat* next_grad_y_DDR,
                        float ring_BRAM[MAX_BORROWERS][2][pinrec::BANKS][RING_ROWS], hls::stream<MergedBeat>& merged) {
    int next_row_REG[MAX_BORROWERS][pinrec::BANKS];
#pragma HLS ARRAY_PARTITION variable=next_row_REG complete dim=0
    int beat_count_REG[MAX_BORROWERS];
#pragma HLS ARRAY_PARTITION variable=beat_count_REG complete dim=0
    float addend_REG[MAX_BORROWERS][2][pinrec::LANES];
#pragma HLS ARRAY_PARTITION variable=addend_REG complete dim=0
    bool held_REG[MAX_BORROWERS][pinrec::LANES];
#pragma HLS ARRAY_PARTITION variable=held_REG complete dim=0

merge_segments:
    for (int seg = 0; seg <= num_chunks; seg++) {
        const OwnedSegment owned = segments.read();
        const pinrec::FusedOwnerDesc own = owned.own;
        const Segment g = owned.g;
        reset_exchange(next_row_REG, beat_count_REG, held_REG);
        int t = 0;
        // One op or one private beat per cycle. A beat is finished at its BOUNDARY op (private beats are
        // all boundary): its owner lanes then hold the WL gradient plus every borrowed one. Meow.
    merge_beats:
        for (int i = 0; i < g.num_ops + g.owned_beats - g.shared_beats; i++) {
#pragma HLS LOOP_TRIPCOUNT max=65536
#pragma HLS PIPELINE II=1
            // No DEPENDENCE on ring_BRAM: with it, 166 of 801 beats merged wrong in RTL (co-sim 2026-11-04). Meow.
            const FusedOp op = decode_fused_op(i < g.num_ops ? fused_ops_DDR[g.op_offset + i] : pinrec::FUSED_BOUNDARY);
            const int beat_addr = op.beat ? own.block_beat_offset[op.borrower] + beat_count_REG[op.borrower] : g.base + t;
            // One read site per array per cycle: a borrowed block's beat, or the owned beat's WL gradient. Meow.
            pinrec::SlotBeat grad_in[2];
            for (int j = 0; j < pinrec::LANES; j++) { grad_in[0].v[j] = 0.0f; grad_in[1].v[j] = 0.0f; }
            if (op.beat || (op.boundary && !g.filler)) {
                if (axis) grad_in[0] = next_grad_y_DDR[beat_addr];
                else      grad_in[0] = next_grad_x_DDR[beat_addr];
            }
            if (op.beat) merge_load_beat(op, grad_in, ring_BRAM, beat_count_REG);
            else         merge_group(op, ring_BRAM, next_row_REG, addend_REG, held_REG);
            if (op.boundary) {
                MergedBeat out;
                for (int j = 0; j < pinrec::LANES; j++) {
                    float add[MAX_BORROWERS];
                    bool held[MAX_BORROWERS];
                    for (int s = 0; s < MAX_BORROWERS; s++) {
                        add[s] = addend_REG[s][0][j];
                        held[s] = held_REG[s][j];
                        held_REG[s][j] = false;
                    }
                    out.wl.v[j] = merge_chain(grad_in[0].v[j], add, held);   // merge_borrowed_gradients
                }
                merged.write(out);
                t++;
            }
        }
    }
}

// Stage 2: combine_gradients and lipschitz_estimate's terms for this call's axis, per beat, and its three
// norms. The combined beats go to write_axis_owned_beats. Meow.
static void combine_stage(int num_chunks, hls::stream<BeatRange>& ranges, hls::stream<MergedBeat>& merged, hls::stream<uint16_t>& movable_in,
                          hls::stream<pinrec::SlotBeat>& force_in, hls::stream<pinrec::SlotBeat>& cur_grad_in,
                          hls::stream<pinrec::SlotBeat>& inv_precond_in, hls::stream<pinrec::SlotBeat>& combined_out,
                          float norms_out[COMBINE_AXIS_NORMS]) {
    SlotReducer grad_sum, gwl_sum, gden_sum;
#pragma HLS ARRAY_PARTITION variable=grad_sum.acc complete
#pragma HLS ARRAY_PARTITION variable=gwl_sum.acc complete
#pragma HLS ARRAY_PARTITION variable=gden_sum.acc complete
    grad_sum.clear(); gwl_sum.clear(); gden_sum.clear();

combine_segments:
    for (int seg = 0; seg <= num_chunks; seg++) {
        const BeatRange range = ranges.read();
        const bool filler = seg == num_chunks;
    combine_beats:
        for (int t = 0; t < range.num_beats; t++) {
#pragma HLS LOOP_TRIPCOUNT max=65536
#pragma HLS PIPELINE II=PL_UPDATE_BEAT_II
            const MergedBeat in = merged.read();
            const uint16_t movable = movable_in.read();
            const pinrec::SlotBeat force = force_in.read(), cur_grad = cur_grad_in.read();
            const pinrec::SlotBeat ipw = inv_precond_in.read();
            pinrec::SlotBeat out;
            float grad_terms[pinrec::LANES], gwl_terms[pinrec::LANES], gden_terms[pinrec::LANES];
#pragma HLS ARRAY_PARTITION variable=grad_terms complete
#pragma HLS ARRAY_PARTITION variable=gwl_terms complete
#pragma HLS ARRAY_PARTITION variable=gden_terms complete
            for (int j = 0; j < pinrec::LANES; j++) {
                const bool m = (movable >> j) & 1;
                const float wl = in.wl.v[j];
                // combine_gradients: the two L1 terms, then g -= electro. Meow.
                gwl_terms[j]  = m && !filler ? fabsf(wl) : 0.0f;
                gden_terms[j] = m ? fabsf(force.v[j]) : 0.0f;
                const float g = wl - force.v[j];
                out.v[j] = m ? g : wl;
                // lipschitz_estimate's gradient term. Meow.
                const float dg = ipw.v[j] * (g - cur_grad.v[j]);
                grad_terms[j] = m ? dg * dg : 0.0f;
            }
            combined_out.write(out);
            grad_sum.add_beat(grad_terms);
            gwl_sum.add_beat(gwl_terms);
            gden_sum.add_beat(gden_terms);
        }
    }
    norms_out[NORM_GRAD] = grad_sum.total();
    norms_out[NORM_GWL] = gwl_sum.total();
    norms_out[NORM_GDEN] = gden_sum.total();
}

// Two stages, because one loop holding both never finished scheduling (90 min, 2026-10-29). next_grad and
// combined are one DDR buffer under two arguments, so neither process both reads and writes one: the
// merge reads owned rows and borrowed blocks, the combine rewrites owned rows, and a beat is rewritten
// only after the merge has read it. Meow.
static void combine_pass(int axis, int num_chunks, const pinrec::ChunkDesc* chunks_DDR, const pinrec::FusedOwnerDesc* owners_DDR,
                         const uint64_t* fused_ops_DDR, int filler_beat_offset, int num_filler_beats,
                         const uint16_t* movable_DDR, const pinrec::SlotBeat* force_x_DDR, const pinrec::SlotBeat* force_y_DDR,
                         const pinrec::SlotBeat* cur_grad_x_DDR, const pinrec::SlotBeat* cur_grad_y_DDR,
                         const pinrec::SlotBeat* next_grad_x_DDR, const pinrec::SlotBeat* next_grad_y_DDR,
                         pinrec::SlotBeat* combined_x_DDR, pinrec::SlotBeat* combined_y_DDR,
                         const pinrec::SlotBeat* inv_precond_DDR,
                         float ring_BRAM[MAX_BORROWERS][2][pinrec::BANKS][RING_ROWS], float norms_out[COMBINE_AXIS_NORMS]) {
#pragma HLS DATAFLOW
    hls::stream<OwnedSegment> segments;
#pragma HLS STREAM variable=segments depth=2
    hls::stream<BeatRange> ranges[COMBINE_READERS];
#pragma HLS STREAM variable=ranges depth=4
    hls::stream<MergedBeat> merged;
#pragma HLS STREAM variable=merged depth=4
    hls::stream<uint16_t> movable_s;
#pragma HLS STREAM variable=movable_s depth=READ_FIFO_DEPTH
    hls::stream<pinrec::SlotBeat> force_s, cur_grad_s, inv_precond_s, combined_s;
#pragma HLS STREAM variable=force_s depth=READ_FIFO_DEPTH
#pragma HLS STREAM variable=cur_grad_s depth=READ_FIFO_DEPTH
#pragma HLS STREAM variable=inv_precond_s depth=READ_FIFO_DEPTH
#pragma HLS STREAM variable=combined_s depth=READ_FIFO_DEPTH
    segment_source<COMBINE_READERS>(num_chunks, chunks_DDR, owners_DDR, filler_beat_offset, num_filler_beats, false, segments, ranges);
    read_owned_beats(movable_DDR, num_chunks, ranges[0], movable_s);
    read_axis_owned_beats(axis, force_x_DDR, force_y_DDR, num_chunks, ranges[1], force_s);
    read_axis_owned_beats(axis, cur_grad_x_DDR, cur_grad_y_DDR, num_chunks, ranges[2], cur_grad_s);
    read_owned_beats(inv_precond_DDR, num_chunks, ranges[3], inv_precond_s);
    merge_stage(axis, num_chunks, segments, fused_ops_DDR, next_grad_x_DDR, next_grad_y_DDR, ring_BRAM, merged);
    combine_stage(num_chunks, ranges[4], merged, movable_s, force_s, cur_grad_s, inv_precond_s, combined_s, norms_out);
    write_axis_owned_beats(axis, combined_x_DDR, combined_y_DDR, num_chunks, ranges[5], combined_s);
}

static void update_combine_CU(
        int                              axis,               // 0 = x, 1 = y
        int                              num_chunks,
        const pinrec::ChunkDesc*         chunks_DDR,         // [num_chunks]: slot_beat_offset, first_private_slot, first_borrowed_slot
        const pinrec::FusedOwnerDesc*    owners_DDR,         // [num_chunks]: each owner's fused op lists and borrower blocks
        const uint64_t*                  fused_ops_DDR,      // pin_record.hpp FUSED_*
        int                              filler_beat_offset, // the filler tail, in beats
        int                              num_filler_beats,
        const uint16_t*                  movable_DDR,        // per beat: bit j set when slot 16b+j is OWNED or FILLER
        const pinrec::SlotBeat* force_x_DDR, const pinrec::SlotBeat* force_y_DDR,           // electrostatic_force, lambda in
        const pinrec::SlotBeat* cur_grad_x_DDR,  const pinrec::SlotBeat* cur_grad_y_DDR,    // iteration k
        const pinrec::SlotBeat* next_grad_x_DDR, const pinrec::SlotBeat* next_grad_y_DDR,   // read: owned rows and borrowed blocks
        pinrec::SlotBeat* combined_x_DDR, pinrec::SlotBeat* combined_y_DDR,                 // owned rewritten; the SAME buffers as next_grad
        const pinrec::SlotBeat*          inv_precond_DDR,    // 1 / precond_weight, as the last STEP wrote it
        float                            norms_out[NUM_NORMS]) {
    // One ring per (borrower, axis, bank): each bank is addressed by at most one entry per cycle. Meow.
    ONCHIP_ARRAY float ring_BRAM[MAX_BORROWERS][2][pinrec::BANKS][RING_ROWS];
#pragma HLS ARRAY_PARTITION variable=ring_BRAM complete dim=1
#pragma HLS ARRAY_PARTITION variable=ring_BRAM complete dim=2
#pragma HLS ARRAY_PARTITION variable=ring_BRAM complete dim=3
#pragma HLS BIND_STORAGE variable=ring_BRAM type=ram_2p impl=bram
    combine_pass(axis, num_chunks, chunks_DDR, owners_DDR, fused_ops_DDR, filler_beat_offset, num_filler_beats, movable_DDR,
                 force_x_DDR, force_y_DDR, cur_grad_x_DDR, cur_grad_y_DDR,
                 next_grad_x_DDR, next_grad_y_DDR, combined_x_DDR, combined_y_DDR,
                 inv_precond_DDR, ring_BRAM, norms_out + COMBINE_NORMS + COMBINE_AXIS_NORMS * axis);
}

} // namespace plalgo

#endif // PL_UPDATE_COMBINE_CU_HPP
