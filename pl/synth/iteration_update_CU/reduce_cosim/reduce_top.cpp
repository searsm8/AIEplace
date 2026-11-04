// SlotReducer alone, in the CU's shape: a reader process streams each beat's three term vectors, a II=2 loop adds
// them into three reducers. Separates the reducer from the CU when COMBINE's norms are wrong in RTL. Passed bit for
// bit flat, with stalls, with 5 segments and with LATE_DIVIDES=4 (139-deep pipeline), 2026-11-04. Meow.

#include "modules/iteration_update/slot_reduce.hpp"

#include <ap_utils.h>
#include <hls_stream.h>

#ifndef PL_UPDATE_BEAT_II
#define PL_UPDATE_BEAT_II 2
#endif

using namespace plalgo;

struct NormTermsBeat { pinrec::SlotBeat grad, gwl, gden; };

struct LateTerms { pinrec::SlotBeat grad, gwl; };

// gden on time, grad and gwl late with bubbles, as COMBINE's merged stream is. STALL_EVERY=0: no bubbles. Meow.
#ifndef LATE_DIVIDES
#define LATE_DIVIDES 4
#endif
#ifndef NUM_SEGMENTS
#define NUM_SEGMENTS 5
#endif
#ifndef STALL_EVERY
#define STALL_EVERY 5
#endif
static void read_terms(const NormTermsBeat* terms_DDR, int num_beats, hls::stream<pinrec::SlotBeat>& gden_out,
                       hls::stream<LateTerms>& late_out) {
    for (int b = 0; b < num_beats; b++) {
#pragma HLS LOOP_TRIPCOUNT max=65536
        const NormTermsBeat beat = terms_DDR[b];
        gden_out.write(beat.gden);
        if (STALL_EVERY && b % STALL_EVERY == 2) ap_wait_n(40);
        late_out.write(LateTerms{beat.grad, beat.gwl});
    }
}

static void reduce_terms(int num_beats, hls::stream<pinrec::SlotBeat>& gden_in, hls::stream<LateTerms>& late_in, float* totals_DDR) {
    SlotReducer grad_sum, gwl_sum, gden_sum;
#pragma HLS ARRAY_PARTITION variable=grad_sum.acc complete
#pragma HLS ARRAY_PARTITION variable=gwl_sum.acc complete
#pragma HLS ARRAY_PARTITION variable=gden_sum.acc complete
    grad_sum.clear(); gwl_sum.clear(); gden_sum.clear();
    const float one = (float)(num_beats > 0);
    // The CU's shape: an outer loop of segments around the pipelined beat loop. Meow.
    const int segment_beats = (num_beats + NUM_SEGMENTS - 1) / NUM_SEGMENTS;
    for (int seg = 0; seg < NUM_SEGMENTS; seg++) {
    const int seg_beats = seg < NUM_SEGMENTS - 1 ? segment_beats : num_beats - (NUM_SEGMENTS - 1) * segment_beats;
    for (int b = 0; b < seg_beats; b++) {
#pragma HLS LOOP_TRIPCOUNT max=65536
#pragma HLS PIPELINE II=PL_UPDATE_BEAT_II
        pinrec::SlotBeat gden = gden_in.read();
        LateTerms late = late_in.read();
        // Exact divisions by a runtime 1.0f put grad and gwl's adds deep in the pipeline, as in combine_beats. Meow.
        for (int d = 0; d < LATE_DIVIDES; d++)
            for (int j = 0; j < pinrec::LANES; j++) { late.grad.v[j] /= one; late.gwl.v[j] /= one; }
        grad_sum.add_beat(late.grad.v);
        gwl_sum.add_beat(late.gwl.v);
        gden_sum.add_beat(gden.v);
    }
    }
    totals_DDR[0] = grad_sum.total();
    totals_DDR[1] = gwl_sum.total();
    totals_DDR[2] = gden_sum.total();
}

extern "C" void slot_reduce_top(const NormTermsBeat* terms, int num_beats, float* totals) {
#pragma HLS INTERFACE m_axi port=terms  bundle=gmem0 offset=slave
#pragma HLS INTERFACE m_axi port=totals bundle=gmem1 offset=slave
#pragma HLS DATAFLOW
    hls::stream<pinrec::SlotBeat> gden_s;
#pragma HLS STREAM variable=gden_s depth=16
    hls::stream<LateTerms> late_s;
#pragma HLS STREAM variable=late_s depth=16
    read_terms(terms, num_beats, gden_s, late_s);
    reduce_terms(num_beats, gden_s, late_s, totals);
}
