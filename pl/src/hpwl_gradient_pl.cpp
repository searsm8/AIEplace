// hpwl_gradient_pl.cpp -- the HPWL gradient kernel of the placer_pl xclbin (#45, try 10): hpwl_gradient_CU on the
// next probe positions, x then y, into the next gradient and the two HPWL totals. Its own kernel, Pblock and clock
// (Mark, 2026-12-02): it needs only STEP's probe positions, so the host runs it beside the density chain (deposit ->
// field -> gather), and COMBINE waits on both. The AIE gradient (branch claude/aie-hpwl-grad-38318e) is a kernel of
// its own too, so swapping it in is a link-file change.
//
// Ports: placer_pl's HPWL arguments. Six bundles, one per stream that runs at the same time as another:
//   gmem0  chunks, hpwl_totals       descriptors and two totals, never streamed: 2 x 8-beat bursts (LUTRAM buffers)
//   gmem1  records, macro_beats      macro_beats are read before and after a chunk's beat loop, never during it
//   gmem2  records_b                 one port reads 12.5-13.6 GB/s, the beat loop takes 16 (record_fetch.hpp)
//   gmem3  probe_x, probe_y, macro_offsets   the axes run one after the other; refresh reads while pos is idle
//   gmem4  grad_x, grad_y            the drain, one axis at a time
//   gmem5  group_ends, offset_table, exp_lut   32 bits: wider, HLS loses these tables' bursts
// Every scalar is its own argument: sw_emu (2022.2) cannot pass a by-value struct. Meow.

#include "modules/hpwl_gradient_CU.hpp"

using namespace plalgo;

// -DPL_WA_FIXED builds hpwl_gradient_CU on R24n36 (#45), the default build: its offset and exp tables carry integers
// and its two float scalars become pinrec::WaFixedScalars' five. Meow.
#ifdef PL_WA_FIXED
using wa_table_t = int32_t;
#else
using wa_table_t = float;
#endif

extern "C" void hpwl_gradient_pl(
        int num_chunks,
        const pinrec::ChunkDesc* chunks,          // [2 * num_chunks]: x, then y with its record and macro offsets
        const int32_t* group_ends,
        hls::burst_maxi<pinrec::RecordBeat> records,     // x then y
        hls::burst_maxi<pinrec::RecordBeat> records_b,   // the host passes the records buffer here too
        const pinrec::MacroBeat* macro_beats,     // x then y
        const pinrec::SlotBeat* macro_offsets,    // x then y
        const wa_table_t* offset_table,           // x then y
        int offset_table_size_x, int offset_table_size_y,
        const wa_table_t* exp_lut, int lut_size, int offset_bits,
#ifdef PL_WA_FIXED
        unsigned int lut_mult_lo, int lut_shift, unsigned long long d_sat, int d_shift, int pos_frac,
#else
        float inv_gamma, float inv_lut_step,
#endif
        const pinrec::SlotBeat* probe_x, const pinrec::SlotBeat* probe_y,   // STEP's next probe positions
        pinrec::SlotBeat* grad_x, pinrec::SlotBeat* grad_y,                 // the next gradient (WL only)
        int64_t* hpwl_totals) {                                             // [2], per axis
#pragma HLS INTERFACE m_axi port=chunks        bundle=gmem0 offset=slave num_read_outstanding=2 max_read_burst_length=8 num_write_outstanding=2 max_write_burst_length=8
#pragma HLS INTERFACE m_axi port=hpwl_totals   bundle=gmem0 offset=slave num_read_outstanding=2 max_read_burst_length=8 num_write_outstanding=2 max_write_burst_length=8
#pragma HLS INTERFACE m_axi port=records       bundle=gmem1 offset=slave
#pragma HLS INTERFACE m_axi port=macro_beats   bundle=gmem1 offset=slave
#pragma HLS INTERFACE m_axi port=records_b     bundle=gmem2 offset=slave
#pragma HLS INTERFACE m_axi port=probe_x       bundle=gmem3 offset=slave
#pragma HLS INTERFACE m_axi port=probe_y       bundle=gmem3 offset=slave
#pragma HLS INTERFACE m_axi port=macro_offsets bundle=gmem3 offset=slave
#pragma HLS INTERFACE m_axi port=grad_x        bundle=gmem4 offset=slave
#pragma HLS INTERFACE m_axi port=grad_y        bundle=gmem4 offset=slave
#pragma HLS INTERFACE m_axi port=group_ends    bundle=gmem5 offset=slave max_widen_bitwidth=32
#pragma HLS INTERFACE m_axi port=offset_table  bundle=gmem5 offset=slave max_widen_bitwidth=32
#pragma HLS INTERFACE m_axi port=exp_lut       bundle=gmem5 offset=slave max_widen_bitwidth=32

#ifdef PL_WA_FIXED
    pinrec::WaFixedScalars wa_scalars;
    wa_scalars.lut_mult_lo = lut_mult_lo;
    wa_scalars.lut_shift = lut_shift;
    wa_scalars.d_sat = d_sat;
    wa_scalars.d_shift = d_shift;
    wa_scalars.pos_frac = pos_frac;
#endif

    // One call site, so the CU is one instance in hardware, reused for both axes. Meow.
axes:
    for (int axis = 0; axis < 2; axis++) {
        int64_t hpwl_fixed;
        hpwl_gradient_CU(axis, chunks + axis * num_chunks, group_ends, num_chunks, records, records_b,
                         probe_x, probe_y, macro_beats, macro_offsets,
                         offset_table + axis * offset_table_size_x, axis ? offset_table_size_y : offset_table_size_x,
#ifdef PL_WA_FIXED
                         exp_lut, lut_size, grad_x, grad_y, offset_bits, wa_scalars, hpwl_fixed);
#else
                         exp_lut, lut_size, grad_x, grad_y, offset_bits, inv_gamma, inv_lut_step, hpwl_fixed);
#endif
        hpwl_totals[axis] = hpwl_fixed;
    }
}
