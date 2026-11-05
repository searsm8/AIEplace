#ifndef PL_HPWL_GRADIENT_RECORD_FETCH_HPP
#define PL_HPWL_GRADIENT_RECORD_FETCH_HPP

// record_fetch -- reads a chunk's record beats from DDR through TWO 512-bit ports and hands them to stage A
// in buffer order, one beat per cycle. One port reads 12.5-13.6 GB/s on the VCK5000, under the 16 GB/s the
// beat loop takes at 250 MHz; two ports on alternate 4 KB blocks, merged in order, feed 1.0000 cycles per
// beat (pl/synth/two_port_records, [[REPORT_45_two_port_records_20261105.md]]). Both ports read the SAME
// buffer: port A the chunk's even blocks, port B its odd ones.
//
// Blocks are 64-beat (4 KB) pages of the BUFFER, not of the chunk: a chunk's range starts and ends anywhere,
// so its first and last blocks may be partial, but no burst ever crosses a 4 KB boundary.
//
// C-sim / sw_emu caveat: Vitis's simulation model of hls::burst_maxi keys its request queue by pointer, so
// the same buffer on both ports mixes their requests. Tier-1 uses tier1_stub's model, which does not. Meow.

#ifndef PL_TIER1_STUB   // tier-1 harnesses supply hls::stream and hls::burst_maxi stand-ins (test/tier1_stub.hpp)
#include <hls_burst_maxi.h>
#include <hls_stream.h>
#endif
#include "format/pin_record.hpp"

namespace plalgo {

constexpr uint32_t RECORD_BLOCK_BEATS = 64;   // 4 KB: the DDR interleave and the AXI burst limit
// Requests run this many blocks ahead of the data, so a port pays the DDR latency once per chunk, not per
// block. 3 blocks + the one being read = 256 beats, the m_axi adapter's buffer at its default 16 bursts x
// 16 beats outstanding; more could fill it with data nobody is reading yet. Meow.
constexpr uint32_t RECORD_BLOCKS_AHEAD = 3;
constexpr int      RECORD_PORT_FIFO_BEATS = 2 * RECORD_BLOCK_BEATS;

// The part of buffer block `block` that falls inside [first_beat, end_beat). Meow.
static void block_span(uint32_t block, uint32_t first_beat, uint32_t end_beat, uint32_t& lo, uint32_t& len) {
#pragma HLS INLINE
    const uint32_t block_lo = block * RECORD_BLOCK_BEATS;
    lo = block_lo > first_beat ? block_lo : first_beat;
    const uint32_t block_hi = block_lo + RECORD_BLOCK_BEATS;
    len = (block_hi < end_beat ? block_hi : end_beat) - lo;
}

// Port A (is_b = 0) reads the chunk's blocks 0, 2, 4, ...; port B blocks 1, 3, 5, ... Each block gets a
// 64-cycle slot whatever its length: block k's request goes out at t = 64 k and its beats are read from
// t = 64 k + lead. Only a chunk's first and last blocks are short, so the idle slot cycles are at most ~2x63
// per chunk, and the loop ends on this port's last beat. Meow.
static void read_record_blocks(hls::burst_maxi<pinrec::RecordBeat> records_DDR, uint32_t first_beat, uint32_t num_beats,
                               uint32_t is_b, hls::stream<pinrec::RecordBeat>& beats_out) {
    const uint32_t end_beat = first_beat + num_beats;
    const uint32_t first_block = first_beat / RECORD_BLOCK_BEATS;
    const uint32_t chunk_blocks = num_beats ? (end_beat - 1) / RECORD_BLOCK_BEATS - first_block + 1 : 0;
    const uint32_t num_blocks = (chunk_blocks + 1 - is_b) / 2;
    const uint32_t lead = RECORD_BLOCKS_AHEAD * RECORD_BLOCK_BEATS;
    uint32_t last_lo, last_len = 0;
    if (num_blocks) block_span(first_block + 2 * (num_blocks - 1) + is_b, first_beat, end_beat, last_lo, last_len);
    const uint32_t slot_cycles = num_blocks ? (num_blocks - 1) * RECORD_BLOCK_BEATS + last_len : 0;
read_blocks:
    for (uint32_t t = 0; t < slot_cycles + (num_blocks ? lead : 0); t++) {
#pragma HLS PIPELINE II=1
        if (t < num_blocks * RECORD_BLOCK_BEATS && t % RECORD_BLOCK_BEATS == 0) {
            uint32_t lo, len;
            block_span(first_block + 2 * (t / RECORD_BLOCK_BEATS) + is_b, first_beat, end_beat, lo, len);
            records_DDR.read_request(lo, len);
        }
        if (t >= lead) {
            const uint32_t slot = t - lead;
            uint32_t lo, len;
            block_span(first_block + 2 * (slot / RECORD_BLOCK_BEATS) + is_b, first_beat, end_beat, lo, len);
            if (slot % RECORD_BLOCK_BEATS < len) beats_out.write(records_DDR.read());
        }
    }
}

// The chunk's beats in buffer order: block parity picks the FIFO. read_nb, so the loop keeps turning while the
// port it needs has nothing yet. Meow.
static void merge_record_blocks(hls::stream<pinrec::RecordBeat>& a_in, hls::stream<pinrec::RecordBeat>& b_in,
                                uint32_t first_beat, uint32_t num_beats, hls::stream<pinrec::RecordBeat>& beats_out) {
    const uint32_t first_block = first_beat / RECORD_BLOCK_BEATS;
    uint32_t emitted = 0;
merge_blocks:
    while (emitted < num_beats) {
#pragma HLS PIPELINE II=1
        const bool from_b = ((first_beat + emitted) / RECORD_BLOCK_BEATS - first_block) & 1;
        pinrec::RecordBeat beat;
        if (from_b ? b_in.read_nb(beat) : a_in.read_nb(beat)) {
            beats_out.write(beat);
            emitted++;
        }
    }
}

} // namespace plalgo

#endif // PL_HPWL_GRADIENT_RECORD_FETCH_HPP
