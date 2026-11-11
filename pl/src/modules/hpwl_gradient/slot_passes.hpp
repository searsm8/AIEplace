#ifndef PL_HPWL_GRADIENT_SLOT_PASSES_HPP
#define PL_HPWL_GRADIENT_SLOT_PASSES_HPP

// slot_passes -- a chunk's positions DDR -> pos_URAM, and grad_URAM's movable slots zeroed, as three
// processes in a DATAFLOW region (2026-11-11, #45). Until then one loop did both from the m_axi read:
// that read's valid stalled the loop, so it fanned out to every pipeline register and to all 256 pos
// and grad URAM enables, and the loop counter's init replica drove all 256 URAM addresses. Those were
// the worst routed endpoints of builds I and L and of the split top. Same slots written, same values. Meow.

#ifndef PL_TIER1_STUB   // tier-1 harnesses supply an hls::stream stand-in (test/tier1_stub.hpp)
#include <hls_stream.h>
#endif
#include "modules/hpwl_gradient/slot_arrays.hpp"

namespace plalgo {

// The chunk's position beats DDR -> a FIFO. Only this small loop waits on DDR. Meow.
static void read_slot_beats(const pinrec::SlotBeat* pos_DDR, int num_slot_beats, hls::stream<pinrec::SlotBeat>& beats) {
read_slot_beats:
    for (int b = 0; b < num_slot_beats; b++) {
#pragma HLS PIPELINE II=1
        beats.write(pos_DDR[b]);
    }
}

// FIFO -> pos_URAM, one beat (16 floats, half a row) per cycle, slot-major as in slot_arrays.hpp.
// read_nb, so the loop never stalls: the URAM write enables come from the read flag carried down the
// pipeline as data, not from a stall signal that every pipeline register must also see. Meow.
static void write_pos_slots(hls::stream<pinrec::SlotBeat>& beats, int num_slot_beats,
                            float pos_URAM[pinrec::BANKS][ROWS_PER_BANK] PL_MARKS_PARAM) {
    int b = 0;
write_pos_slots:
    while (b < num_slot_beats) {
#pragma HLS PIPELINE II=1
        pinrec::SlotBeat beat;
        if (beats.read_nb(beat)) {
            PL_MARK_LAST(b, num_slot_beats, MARK_LOAD)
            for (int j = 0; j < pinrec::LANES; j++) {
                if (b & 1) pos_URAM[j + pinrec::LANES][b >> 1] = beat.v[j];
                else       pos_URAM[j][b >> 1] = beat.v[j];
            }
            b++;
        }
    }
}

// Zero grad_URAM's movable slots, a whole row (two slot beats) per cycle, on its own counter: it reads
// nothing, so it never stalls and finishes in half the load's cycles. The row and the upper-half enable
// pass through a register before the 128 URAMs: unregistered, the loop-init mux, counter and compare
// reached their address and enable pins in one cycle (6 levels, the worst routed endpoints of build V1). Meow.
static void zero_grad_slots(int movable_slot_beats, float grad_URAM[pinrec::BANKS][ROWS_PER_BANK]) {
zero_grad_slots:
    for (int row = 0; row < (movable_slot_beats + 1) / 2; row++) {
#pragma HLS PIPELINE II=1
        const int  row_reg       = pipe_reg(row);
        const bool upper_movable = pipe_reg(2 * row + 1 < movable_slot_beats);   // the row's second beat
        for (int j = 0; j < pinrec::LANES; j++) {
            grad_URAM[j][row_reg] = 0.0f;
            if (upper_movable) grad_URAM[j + pinrec::LANES][row_reg] = 0.0f;
        }
    }
}

// Load pos_URAM and zero grad_URAM's movable slots at the same time: separate arrays, so the zeroing
// costs no extra cycles. Meow.
static void load_pos_zero_grad(const pinrec::SlotBeat* pos_DDR, int num_slot_beats, int movable_slot_beats,
                               float pos_URAM[pinrec::BANKS][ROWS_PER_BANK],
                               float grad_URAM[pinrec::BANKS][ROWS_PER_BANK] PL_MARKS_PARAM) {
#pragma HLS DATAFLOW
    hls::stream<pinrec::SlotBeat> slot_beats;
#pragma HLS STREAM variable=slot_beats depth=4
    read_slot_beats(pos_DDR, num_slot_beats, slot_beats);
    write_pos_slots(slot_beats, num_slot_beats, pos_URAM PL_MARKS_ARG);
    zero_grad_slots(movable_slot_beats, grad_URAM);
}

} // namespace plalgo

#endif // PL_HPWL_GRADIENT_SLOT_PASSES_HPP
