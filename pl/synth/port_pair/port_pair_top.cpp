// port_pair_top.cpp -- can two slot arrays share one m_axi port at full rate (#45 port plan)? read_pair streams
// x and y from one bundle in alternating bursts, and a lockstep consumer sums them; RTL co-simulation gives
// the beats per cycle. Meow.

#include "format/pin_record.hpp"

#include <hls_burst_maxi.h>
#include <hls_stream.h>

#ifndef PORT_BLOCK_BEATS
#define PORT_BLOCK_BEATS 64
#endif
constexpr int BLOCKS_AHEAD = 2;   // requests issued ahead of the data, so DDR latency is paid once, not per block

using pinrec::SlotBeat;

// Beat t of the merged sequence: blocks of x and y alternate. A request goes out BLOCKS_AHEAD blocks before
// its data, in the same pipelined loop, so the read port never waits for a block's turn. Meow.
static void read_pair(hls::burst_maxi<SlotBeat> x_DDR, hls::burst_maxi<SlotBeat> y_DDR, int num_blocks,
                      hls::stream<SlotBeat>& x_out, hls::stream<SlotBeat>& y_out) {
    const int lead = BLOCKS_AHEAD * 2 * PORT_BLOCK_BEATS;
    const int num_transfers = 2 * num_blocks * PORT_BLOCK_BEATS;
read_pair_loop:
    for (int t = 0; t < num_transfers + lead; t++) {
#pragma HLS PIPELINE II=1
        if (t < num_transfers && t % PORT_BLOCK_BEATS == 0) {
            const int block = t / (2 * PORT_BLOCK_BEATS);
            if ((t / PORT_BLOCK_BEATS) & 1) y_DDR.read_request(block * PORT_BLOCK_BEATS, PORT_BLOCK_BEATS);
            else                            x_DDR.read_request(block * PORT_BLOCK_BEATS, PORT_BLOCK_BEATS);
        }
        if (t >= lead) {
            const int data_t = t - lead;
            if ((data_t / PORT_BLOCK_BEATS) & 1) y_out.write(y_DDR.read());
            else                                 x_out.write(x_DDR.read());
        }
    }
}

static void consume(hls::stream<SlotBeat>& x_in, hls::stream<SlotBeat>& y_in, int num_beats, uint32_t* checksum) {
    uint32_t sum = 0;
consume_loop:
    for (int b = 0; b < num_beats; b++) {
#pragma HLS PIPELINE II=2
        const SlotBeat x = x_in.read(), y = y_in.read();
        sum += *(const uint32_t*)&x.v[0] ^ (*(const uint32_t*)&y.v[15] << 1);
    }
    *checksum = sum;
}

extern "C" void port_pair_top(hls::burst_maxi<SlotBeat> x, hls::burst_maxi<SlotBeat> y, int num_blocks, uint32_t* checksum) {
#pragma HLS INTERFACE m_axi port=x bundle=gmem0 channel=0 offset=slave max_read_burst_length=64 num_read_outstanding=8 depth=4096
#pragma HLS INTERFACE m_axi port=y bundle=gmem0 channel=1 offset=slave max_read_burst_length=64 num_read_outstanding=8 depth=4096
#pragma HLS INTERFACE s_axilite port=checksum
#pragma HLS INTERFACE s_axilite port=return
#pragma HLS DATAFLOW
    hls::stream<SlotBeat> x_stream, y_stream;
#pragma HLS STREAM variable=x_stream depth=PORT_BLOCK_BEATS+8
#pragma HLS STREAM variable=y_stream depth=PORT_BLOCK_BEATS+8
    read_pair(x, y, num_blocks, x_stream, y_stream);
    consume(x_stream, y_stream, num_blocks * PORT_BLOCK_BEATS, checksum);
}
