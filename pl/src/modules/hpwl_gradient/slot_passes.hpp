#ifndef PL_HPWL_GRADIENT_SLOT_PASSES_HPP
#define PL_HPWL_GRADIENT_SLOT_PASSES_HPP

// slot_passes -- a chunk's positions DDR -> pos_URAM, and grad_URAM's movable slots zeroed, as three
// processes in a DATAFLOW region (2026-11-11, #45). Until then one loop did both from the m_axi read:
// that read's valid stalled the loop, so it fanned out to every pipeline register and to all 256 pos
// and grad URAM enables, and the loop counter's init replica drove all 256 URAM addresses. Those were
// the worst routed endpoints of builds I and L and of the split top. Same slots written, same values.
// The macro-pin refresh is split the same way (DDR reader -> FIFO -> read_nb writer). Meow.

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

// A macro beat and its 16 pin offsets, as one FIFO word. Meow.
struct MacroRefreshBeat {
    pinrec::MacroBeat beat;
    pinrec::SlotBeat  lane_offset;
};

// The chunk's macro beats and offsets DDR -> a FIFO (two ports: both words arrive in one cycle). Meow.
static void read_macro_beats(const pinrec::MacroBeat* macro_beats_DDR, const pinrec::SlotBeat* macro_offsets_DDR,
                             int num_macro_beats, hls::stream<MacroRefreshBeat>& refresh_beats) {
read_macro_beats:
    for (int t = 0; t < num_macro_beats; t++) {
#pragma HLS PIPELINE II=1
        refresh_beats.write({macro_beats_DDR[t], macro_offsets_DDR[t]});
    }
}

// Set each macro pin's position to its macro's position plus the pin's offset, so the nets see the pin
// where the macro is now: up to 16 pins of one macro per beat. read_nb, as write_pos_slots: until
// 2026-11-12 this loop read macro_beats from m_axi itself, and that read's valid reached the pos_URAM
// write enables through the stall logic (the 11 near-critical endpoints left in build V2). Meow.
static void write_macro_pins(hls::stream<MacroRefreshBeat>& refresh_beats, int num_macro_beats,
                             float pos_URAM[pinrec::BANKS][ROWS_PER_BANK] PL_MARKS_PARAM) {
    int t = 0;
refresh_macros:   // reads macro slots, writes macro-pin slots: disjoint, so no carried dependence
    while (t < num_macro_beats) {
#pragma HLS PIPELINE II=1
#pragma HLS DEPENDENCE variable=pos_URAM inter false // tells HLS the read and write are disjoint, so it can schedule II=1
        MacroRefreshBeat in;
        if (!refresh_beats.read_nb(in)) continue;
        PL_MARK_LAST(t, num_macro_beats, MARK_REFRESH)
        t++;
        const pinrec::MacroBeat& beat = in.beat;
        if (beat.macro_slot == pinrec::MACRO_BEAT_SKIP) continue;   // fold-schedule padding
        const float macro_pos = pos_URAM[beat.macro_slot % pinrec::BANKS][beat.macro_slot / pinrec::BANKS];
        float pin_pos[pinrec::LANES];
#pragma HLS ARRAY_PARTITION variable=pin_pos complete
        for (int lane = 0; lane < pinrec::LANES; lane++) {
            const float lane_pos = macro_pos + in.lane_offset.v[lane];
            // A binding unlike the fold's keeps HLS from sharing adders between the two loops:
            // shared, one adder's output fed every bank of pos, grad and acc, the worst routed
            // paths of 2026-09-23. The extra stage is free here (no carried dependence). Meow.
#pragma HLS BIND_OP variable=lane_pos op=fadd impl=primitivedsp latency=2
            pin_pos[lane] = pipe_reg(lane_pos);   // DSP output -> register -> URAM: the adder sits far from the URAM columns. Meow.
        }
        // Bank-major write: bank b takes lane b % LANES when that lane's pin is in b's half, so each
        // bank sees a 2:1 choice, not a 16-way crossbar. Meow.
        for (int bank = 0; bank < pinrec::BANKS; bank++) {
            const int lane = bank % pinrec::LANES;
            const bool upper = (beat.pin_row[lane] & pinrec::MACRO_ROW_UPPER) != 0;
            if ((beat.lane_valid >> lane & 1) && upper == (bank >= pinrec::LANES))
                pos_URAM[bank][beat.pin_row[lane] & pinrec::MACRO_ROW_MASK] = pin_pos[lane];
        }
    }
}

static void refresh_macro_pins(const pinrec::MacroBeat* macro_beats_DDR, const pinrec::SlotBeat* macro_offsets_DDR,
                               int num_macro_beats, float pos_URAM[pinrec::BANKS][ROWS_PER_BANK] PL_MARKS_PARAM) {
#pragma HLS DATAFLOW
    hls::stream<MacroRefreshBeat> refresh_beats;
#pragma HLS STREAM variable=refresh_beats depth=4
    read_macro_beats(macro_beats_DDR, macro_offsets_DDR, num_macro_beats, refresh_beats);
    write_macro_pins(refresh_beats, num_macro_beats, pos_URAM PL_MARKS_ARG);
}

} // namespace plalgo

#endif // PL_HPWL_GRADIENT_SLOT_PASSES_HPP
