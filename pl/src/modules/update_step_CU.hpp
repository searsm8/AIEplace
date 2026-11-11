#ifndef PL_UPDATE_STEP_CU_HPP
#define PL_UPDATE_STEP_CU_HPP

// update_step_CU -- the second half of sw_flat's Placer::iteration_update (host/sw_flat/placer/placer.cpp):
// update_precond_weights + take_step after the host swapped the [current, next] buffers (that swap IS
// cache_state). inv_precond, next node / probe positions, and the new probe positions sent into every
// borrower's block; norms[STEP_NORMS, + 4) = |a1|_1, |a2|_1, |v_next - v|^2, step length. The third is the
// next STEP's BB numerator: STEP has both positions, so COMBINE reads no probe array
// (REPORT_45_update_traffic_20261102.md). With step_from_norms, STEP forms lipschitz_estimate's step from both
// COMBINEs' |P^-1 (g_next - g)|^2 and the previous STEP's |v_next - v|^2 before it overwrites them, so the
// host's schedule need not wait for COMBINE (#44, PLAN_44_device_step_length_20261105.md).
//
// A lane is updated only if `movable` says it is OWNED or FILLER (row padding is not). Per-lane arithmetic is
// sw_flat's expression for expression: bit-exact by construction, held so by
// host/sw_flat/test/iteration_update_check.cpp. Split from iteration_update_CU 2026-11-09 (Mark): smaller to
// read, and a ring of its own, so the ring's muxes no longer select between COMBINE and STEP. Meow.

#include "modules/iteration_update/update_streams.hpp"

namespace plalgo {

// One beat's new probe positions, both axes, on their way to the send. Meow.
struct ProbeBeat { pinrec::SlotBeat axis[2]; };

// Stage 1: new preconditioner, the Nesterov step and the die clamp, every chunk's owned beats, then the fillers. Meow.
static void step_stage(int num_chunks, hls::stream<BeatRange>& ranges, hls::stream<uint16_t>& movable_in,
                       hls::stream<pinrec::SlotBeat>& cur_node_x_in, hls::stream<pinrec::SlotBeat>& cur_node_y_in,
                       hls::stream<pinrec::SlotBeat>& cur_probe_x_in, hls::stream<pinrec::SlotBeat>& cur_probe_y_in,
                       hls::stream<pinrec::SlotBeat>& cur_grad_x_in, hls::stream<pinrec::SlotBeat>& cur_grad_y_in,
                       hls::stream<pinrec::SlotWordBeat>& slot_words_in,
                       hls::stream<pinrec::SlotBeat>& node_x_out, hls::stream<pinrec::SlotBeat>& node_y_out,
                       hls::stream<pinrec::SlotBeat>& inv_precond_out,
                       const pinrec::SlotConstants* slot_table_DDR, int num_table_rows,
                       UpdateScalars sc, hls::stream<ProbeBeat>& new_probes, float norms_out[4]) {
    SlotReducer a1_sum, a2_sum, pos_sum;
#pragma HLS ARRAY_PARTITION variable=a1_sum.acc complete
#pragma HLS ARRAY_PARTITION variable=a2_sum.acc complete
#pragma HLS ARRAY_PARTITION variable=pos_sum.acc complete
    a1_sum.clear(); a2_sum.clear(); pos_sum.clear();

    // One copy of the table per lane: every lane looks up its own row in the same beat. Simple dual-port LUTRAM,
    // so load_table writes through its own address port: single-port, every LUTRAM bit had a mux between
    // load_table's row and step_beats' (4,142 failing endpoints in the routed top, the explainer's section 3). Meow.
    ONCHIP_ARRAY pinrec::SlotConstants table_LUTRAM[pinrec::LANES][pinrec::SLOT_TABLE_ROWS];
#pragma HLS ARRAY_PARTITION variable=table_LUTRAM complete dim=1
#pragma HLS BIND_STORAGE variable=table_LUTRAM type=ram_s2p impl=lutram
load_table:
    for (int row = 0; row < num_table_rows; row++) {
#pragma HLS LOOP_TRIPCOUNT max=128
#pragma HLS PIPELINE II=1
        const pinrec::SlotConstants constants = slot_table_DDR[row];
        for (int j = 0; j < pinrec::LANES; j++) table_LUTRAM[j][row] = constants;
    }

step_segments:
    for (int seg = 0; seg <= num_chunks; seg++) {
        const BeatRange range = ranges.read();
    step_beats:
        for (int t = 0; t < range.num_beats; t++) {
#pragma HLS LOOP_TRIPCOUNT max=65536
            // No style=frp: routed in the split top it took WNS from -0.015 to -0.340 ns and timing congestion 6 -> 7
            // (EXPLAINER_45_update_cu_congestion_20261109.md). Meow.
#pragma HLS PIPELINE II=PL_UPDATE_BEAT_II
            const uint16_t movable = movable_in.read();
            const pinrec::SlotBeat cnx = cur_node_x_in.read(), cny = cur_node_y_in.read();
            const pinrec::SlotBeat cpx = cur_probe_x_in.read(), cpy = cur_probe_y_in.read();
            const pinrec::SlotBeat cgx = cur_grad_x_in.read(), cgy = cur_grad_y_in.read();
            const pinrec::SlotWordBeat words = slot_words_in.read();
            pinrec::SlotBeat node_x, node_y, ipw_out;
            ProbeBeat probe_out;
            float a1_terms[pinrec::LANES], a2_terms[pinrec::LANES], pos_terms[pinrec::LANES];
#pragma HLS ARRAY_PARTITION variable=a1_terms complete
#pragma HLS ARRAY_PARTITION variable=a2_terms complete
#pragma HLS ARRAY_PARTITION variable=pos_terms complete
            for (int j = 0; j < pinrec::LANES; j++) {
                const bool m = (movable >> j) & 1;
                const uint32_t word = words.word[j];
                const pinrec::SlotConstants constants = table_LUTRAM[j][(word >> pinrec::SLOT_WORD_PIN_BITS) & (pinrec::SLOT_TABLE_ROWS - 1)];
                const float pins = (float)(word & ((1u << pinrec::SLOT_WORD_PIN_BITS) - 1));
                // update_precond_weights. precond_weight starts at 1, so with the preconditioner off
                // inv_precond stays 1 and needs no read. Meow.
                const float a2 = sc.lambda_area_coef * constants.area;
                a1_terms[j] = m ? pins : 0.0f;
                a2_terms[j] = m ? a2 : 0.0f;
                const float weight = std_max(1.0f, pins + a2);
                const float ipw = sc.precond_enabled ? 1.0f / weight : 1.0f;
                // step_all_nodes: u_next = v - step * P^-1 g; v_next = u_next + momentum (u_next - u). Meow.
                float nx = cpx.v[j] - sc.step_length * (ipw * cgx.v[j]);
                float ny = cpy.v[j] - sc.step_length * (ipw * cgy.v[j]);
                float px = nx + sc.momentum_coeff * (nx - cnx.v[j]);
                float py = ny + sc.momentum_coeff * (ny - cny.v[j]);
                // enforce_die_boundaries. Meow.
                nx = std_clamp(nx, constants.die_lo_x, constants.die_hi_x); ny = std_clamp(ny, constants.die_lo_y, constants.die_hi_y);
                px = std_clamp(px, constants.die_lo_x, constants.die_hi_x); py = std_clamp(py, constants.die_lo_y, constants.die_hi_y);
                // lipschitz_estimate's position term, for the next COMBINE's step length. Meow.
                const float dx = px - cpx.v[j], dy = py - cpy.v[j];
                pos_terms[j] = m ? dx * dx + dy * dy : 0.0f;
                node_x.v[j] = m ? nx : cnx.v[j];
                node_y.v[j] = m ? ny : cny.v[j];
                probe_out.axis[0].v[j] = m ? px : cpx.v[j];
                probe_out.axis[1].v[j] = m ? py : cpy.v[j];
                ipw_out.v[j] = ipw;   // a lane that is not movable is never read: every read is masked
            }
            // FIFOs, not DDR: a write buffer's full_n in this loop stalled all of it (the explainer's section 2). Meow.
            node_x_out.write(node_x);
            node_y_out.write(node_y);
            inv_precond_out.write(ipw_out);
            new_probes.write(probe_out);
            a1_sum.add_beat(a1_terms);
            a2_sum.add_beat(a2_terms);
            pos_sum.add_beat(pos_terms);
        }
    }
    norms_out[0] = a1_sum.total();
    norms_out[1] = a2_sum.total();
    norms_out[2] = pos_sum.total();
    norms_out[3] = sc.step_length;
}

// Stage 2: the owned probe positions, and each shared slot's new position into its borrowers' blocks. Apart from
// the step because the ring is written and read in neighbouring ops: inside the 138-stage math loop, a BEAT op read
// the ring before the group ahead of it had written (RTL only; C runs one op at a time). Meow.
static void send_stage(int num_chunks, hls::stream<OwnedSegment>& segments, const uint64_t* fused_ops_DDR,
                       pinrec::SlotBeat* next_probe_x_DDR, pinrec::SlotBeat* next_probe_y_DDR,
                       float ring_BRAM[MAX_BORROWERS][2][pinrec::BANKS][RING_ROWS], hls::stream<ProbeBeat>& new_probes) {
    int next_row_REG[MAX_BORROWERS][pinrec::BANKS];
#pragma HLS ARRAY_PARTITION variable=next_row_REG complete dim=0
    int beat_count_REG[MAX_BORROWERS];
#pragma HLS ARRAY_PARTITION variable=beat_count_REG complete dim=0
    bool held_REG[MAX_BORROWERS][pinrec::LANES];   // unused by send; reset_exchange's shape
#pragma HLS ARRAY_PARTITION variable=held_REG complete dim=0
    float new_probe_REG[2][pinrec::LANES];         // the beat's new probe positions, for its later groups
#pragma HLS ARRAY_PARTITION variable=new_probe_REG complete dim=0

send_segments:
    for (int seg = 0; seg <= num_chunks; seg++) {
        const OwnedSegment owned = segments.read();
        const pinrec::FusedOwnerDesc own = owned.own;
        const Segment g = owned.g;
        reset_exchange(next_row_REG, beat_count_REG, held_REG);
        int t = 0;
        // One op or one private beat per cycle. A beat arrives at its BOUNDARY op, the first of its span, so that
        // op's group and the span's later ones send the new positions. Meow.
    send_beats:
        for (int i = 0; i < g.num_ops + g.owned_beats - g.shared_beats; i++) {
#pragma HLS LOOP_TRIPCOUNT max=65536
#pragma HLS PIPELINE II=1
#pragma HLS DEPENDENCE variable=next_probe_x_DDR inter false
#pragma HLS DEPENDENCE variable=next_probe_y_DDR inter false
// No DEPENDENCE on ring_BRAM here: a BEAT op can read the row the op before it wrote, so HLS must order them. Meow.
            const FusedOp op = decode_fused_op(i < g.num_ops ? fused_ops_DDR[g.op_offset + i] : pinrec::FUSED_BOUNDARY);
            const int addr = g.base + t;
            pinrec::SlotBeat probe_out[2];
            if (op.boundary) {
                const ProbeBeat beat = new_probes.read();
                probe_out[0] = beat.axis[0];
                probe_out[1] = beat.axis[1];
                for (int j = 0; j < pinrec::LANES; j++) {
                    new_probe_REG[0][j] = beat.axis[0].v[j];
                    new_probe_REG[1][j] = beat.axis[1].v[j];
                }
                t++;
            }
            int probe_addr = addr;
            if (op.beat) {
                probe_addr = own.block_beat_offset[op.borrower] + beat_count_REG[op.borrower];
                send_drain_beat(op, ring_BRAM, beat_count_REG, probe_out);
            } else {
                send_group(op, new_probe_REG, ring_BRAM, next_row_REG);
            }
            // One write site per array per cycle: the owned beat at its boundary, or a block beat. Meow.
            if (op.beat || op.boundary) { next_probe_x_DDR[probe_addr] = probe_out[0]; next_probe_y_DDR[probe_addr] = probe_out[1]; }
        }
    }
}

static void step_pass(int num_chunks, const pinrec::ChunkDesc* chunks_DDR, const pinrec::FusedOwnerDesc* owners_DDR,
                      const uint64_t* fused_ops_DDR, int filler_beat_offset, int num_filler_beats,
                      const uint16_t* movable_DDR,
                      const pinrec::SlotBeat* cur_node_x_DDR, const pinrec::SlotBeat* cur_node_y_DDR,
                      const pinrec::SlotBeat* cur_probe_x_DDR, const pinrec::SlotBeat* cur_probe_y_DDR,
                      const pinrec::SlotBeat* cur_grad_x_DDR, const pinrec::SlotBeat* cur_grad_y_DDR,
                      pinrec::SlotBeat* next_node_x_DDR, pinrec::SlotBeat* next_node_y_DDR,
                      pinrec::SlotBeat* next_probe_x_DDR, pinrec::SlotBeat* next_probe_y_DDR,
                      pinrec::SlotBeat* inv_precond_DDR,
                      const pinrec::SlotWordBeat* slot_words_DDR, const pinrec::SlotConstants* slot_table_DDR, int num_table_rows,
                      UpdateScalars sc, float ring_BRAM[MAX_BORROWERS][2][pinrec::BANKS][RING_ROWS], float norms_out[4]) {
#pragma HLS DATAFLOW
    hls::stream<OwnedSegment> segments;
#pragma HLS STREAM variable=segments depth=2
    hls::stream<BeatRange> ranges[STEP_READERS];
#pragma HLS STREAM variable=ranges depth=4
    hls::stream<uint16_t> movable_s;
#pragma HLS STREAM variable=movable_s depth=READ_FIFO_DEPTH
    hls::stream<pinrec::SlotBeat> cur_node_x_s, cur_node_y_s, cur_probe_x_s, cur_probe_y_s, cur_grad_x_s, cur_grad_y_s;
#pragma HLS STREAM variable=cur_node_x_s depth=READ_FIFO_DEPTH
#pragma HLS STREAM variable=cur_node_y_s depth=READ_FIFO_DEPTH
#pragma HLS STREAM variable=cur_probe_x_s depth=READ_FIFO_DEPTH
#pragma HLS STREAM variable=cur_probe_y_s depth=READ_FIFO_DEPTH
#pragma HLS STREAM variable=cur_grad_x_s depth=READ_FIFO_DEPTH
#pragma HLS STREAM variable=cur_grad_y_s depth=READ_FIFO_DEPTH
    hls::stream<pinrec::SlotWordBeat> slot_words_s;
#pragma HLS STREAM variable=slot_words_s depth=READ_FIFO_DEPTH
    hls::stream<ProbeBeat> new_probes;
#pragma HLS STREAM variable=new_probes depth=4
    hls::stream<pinrec::SlotBeat> node_x_s, node_y_s, inv_precond_s;
#pragma HLS STREAM variable=node_x_s depth=READ_FIFO_DEPTH
#pragma HLS STREAM variable=node_y_s depth=READ_FIFO_DEPTH
#pragma HLS STREAM variable=inv_precond_s depth=READ_FIFO_DEPTH
    segment_source<STEP_READERS>(num_chunks, chunks_DDR, owners_DDR, filler_beat_offset, num_filler_beats, true, segments, ranges);
    read_owned_beats(movable_DDR, num_chunks, ranges[0], movable_s);
    read_owned_beats(cur_node_x_DDR, num_chunks, ranges[1], cur_node_x_s);
    read_owned_beats(cur_node_y_DDR, num_chunks, ranges[2], cur_node_y_s);
    read_owned_beats(cur_probe_x_DDR, num_chunks, ranges[3], cur_probe_x_s);
    read_owned_beats(cur_probe_y_DDR, num_chunks, ranges[4], cur_probe_y_s);
    read_owned_beats(cur_grad_x_DDR, num_chunks, ranges[5], cur_grad_x_s);
    read_owned_beats(cur_grad_y_DDR, num_chunks, ranges[6], cur_grad_y_s);
    read_owned_beats(slot_words_DDR, num_chunks, ranges[7], slot_words_s);
    step_stage(num_chunks, ranges[8], movable_s, cur_node_x_s, cur_node_y_s, cur_probe_x_s, cur_probe_y_s, cur_grad_x_s, cur_grad_y_s,
               slot_words_s, node_x_s, node_y_s, inv_precond_s, slot_table_DDR, num_table_rows, sc, new_probes, norms_out);
    write_owned_beats(next_node_x_DDR, num_chunks, ranges[9], node_x_s);
    write_owned_beats(next_node_y_DDR, num_chunks, ranges[10], node_y_s);
    write_owned_beats(inv_precond_DDR, num_chunks, ranges[11], inv_precond_s);
    send_stage(num_chunks, segments, fused_ops_DDR, next_probe_x_DDR, next_probe_y_DDR, ring_BRAM, new_probes);
}

static void update_step_CU(
        int                              num_chunks,
        const pinrec::ChunkDesc*         chunks_DDR,         // [num_chunks]: slot_beat_offset, first_private_slot, first_borrowed_slot
        const pinrec::FusedOwnerDesc*    owners_DDR,         // [num_chunks]: each owner's fused op lists and borrower blocks
        const uint64_t*                  fused_ops_DDR,      // pin_record.hpp FUSED_*
        int                              filler_beat_offset, // the filler tail, in beats
        int                              num_filler_beats,
        const uint16_t*                  movable_DDR,        // per beat: bit j set when slot 16b+j is OWNED or FILLER
        // cur = iteration k (after the host's swap), next = k + 1. Meow.
        const pinrec::SlotBeat* cur_node_x_DDR,  const pinrec::SlotBeat* cur_node_y_DDR,
        const pinrec::SlotBeat* cur_probe_x_DDR, const pinrec::SlotBeat* cur_probe_y_DDR,
        const pinrec::SlotBeat* cur_grad_x_DDR,  const pinrec::SlotBeat* cur_grad_y_DDR,
        pinrec::SlotBeat* next_node_x_DDR, pinrec::SlotBeat* next_node_y_DDR,
        pinrec::SlotBeat* next_probe_x_DDR, pinrec::SlotBeat* next_probe_y_DDR,             // owned rows and borrowed blocks
        pinrec::SlotBeat* inv_precond_DDR,                                                   // 1 / precond_weight, rewritten
        const pinrec::SlotWordBeat* slot_words_DDR,                                         // constant, table row + pin count (fillers' pins 0)
        const pinrec::SlotConstants* slot_table_DDR, int num_table_rows,                    // constant, area and die ranges
        UpdateScalars                    scalars,
        float                            norms_out[NUM_NORMS]) {
    // One ring per (borrower, axis, bank): each bank is addressed by at most one entry per cycle. Meow.
    ONCHIP_ARRAY float ring_BRAM[MAX_BORROWERS][2][pinrec::BANKS][RING_ROWS];
#pragma HLS ARRAY_PARTITION variable=ring_BRAM complete dim=1
#pragma HLS ARRAY_PARTITION variable=ring_BRAM complete dim=2
#pragma HLS ARRAY_PARTITION variable=ring_BRAM complete dim=3
#pragma HLS BIND_STORAGE variable=ring_BRAM type=ram_2p impl=bram
    // Read before step_pass overwrites STEP's four. Meow.
    UpdateScalars sc = scalars;
    if (scalars.step_from_norms) sc.step_length = bb_step_length(norms_out[NORM_POS], combine_norm(norms_out, NORM_GRAD));
    step_pass(num_chunks, chunks_DDR, owners_DDR, fused_ops_DDR, filler_beat_offset, num_filler_beats, movable_DDR,
              cur_node_x_DDR, cur_node_y_DDR, cur_probe_x_DDR, cur_probe_y_DDR, cur_grad_x_DDR, cur_grad_y_DDR,
              next_node_x_DDR, next_node_y_DDR, next_probe_x_DDR, next_probe_y_DDR, inv_precond_DDR,
              slot_words_DDR, slot_table_DDR, num_table_rows, sc, ring_BRAM, norms_out + STEP_NORMS);
}

} // namespace plalgo

#endif // PL_UPDATE_STEP_CU_HPP
