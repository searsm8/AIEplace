// two_port_records_top -- can two 512-bit read ports, merged in order, feed hpwl_gradient_CU's records stream at
// one beat per cycle (16 GB/s at 250 MHz)? Both ports read the SAME buffer: port A the even 4 KB blocks, port B
// the odd ones. The merge emits the beats in buffer order and counts the cycles it waited on an empty FIFO.
// one_port = 1 reads every block through port A alone: the baseline, like the CU's single records port. Driven
// by host/sw_flat/test/two_port_records_xrt.cpp. Meow.

#include <ap_int.h>
#include <hls_burst_maxi.h>
#include <hls_stream.h>

typedef ap_uint<512> Beat;
typedef ap_uint<64>  Word;

static const int BLOCK_BEATS = 64;        // 4 KB, the DDR interleave and the AXI burst limit
// Requests run this many blocks ahead of the data, so a port pays the DDR latency once, not per block. 3 blocks
// + the one being read = 256 beats, exactly the adapter's buffer at the default 16 bursts x 16 beats outstanding;
// more could fill the buffer with unread data and stall the loop that must read it. Meow.
static const int BLOCKS_AHEAD = 3;
static const int FIFO_BEATS = 2 * BLOCK_BEATS;

// Port A (is_b = 0) reads every block in one-port mode, else the even ones; port B the odd ones. Meow.
static void read_blocks(hls::burst_maxi<Beat> mem_DDR, int total_beats, int one_port, int is_b, hls::stream<Beat>& beats_out) {
    const int total_blocks = total_beats / BLOCK_BEATS;
    const int num_blocks = one_port ? (is_b ? 0 : total_blocks) : (total_blocks + 1 - is_b) / 2;
    const int stride = one_port ? 1 : 2;
    const int lead = BLOCKS_AHEAD * BLOCK_BEATS;
    const int num_beats = num_blocks * BLOCK_BEATS;
    // One loop issues block k's request at t = 64 k and reads its beats from t = 64 k + lead. Meow.
read_loop:
    for (int t = 0; t < num_beats + lead; t++) {
#pragma HLS PIPELINE II=1
        if (t < num_beats && t % BLOCK_BEATS == 0)
            mem_DDR.read_request(size_t(t / BLOCK_BEATS * stride + is_b) * BLOCK_BEATS, BLOCK_BEATS);
        if (t >= lead) beats_out.write(mem_DDR.read());
    }
}

static Word fold(const Beat& beat) {
    Word folded = 0;
    for (int w = 0; w < 8; w++) {
#pragma HLS UNROLL
        folded ^= beat.range(64 * w + 63, 64 * w);
    }
    return folded;
}

// One iteration per cycle: take the next beat in buffer order from A's or B's FIFO, or count a starved cycle.
// num_beats must be a whole number of blocks (the host's sizes are). cycles runs from the first beat to the last, inclusive, so cycles == num_beats means one beat per cycle.
// The checksum rotates per beat and mixes in the beat index, so a swapped block or beat changes it. Meow.
static void merge(hls::stream<Beat>& a_in, hls::stream<Beat>& b_in, int num_beats, int one_port, Word* results_DDR) {
    Word checksum = 0;
    ap_uint<40> cycles = 0, before_first = 0;
    int emitted = 0;
    bool started = false;
merge_loop:
    while (emitted < num_beats) {
#pragma HLS PIPELINE II=1
        const bool from_b = !one_port && ((emitted / BLOCK_BEATS) & 1);
        Beat beat;
        const bool got = from_b ? b_in.read_nb(beat) : a_in.read_nb(beat);
        if (got) {
            checksum = ((checksum << 1) | (checksum >> 63)) ^ fold(beat) ^ Word(emitted);
            emitted++;
            started = true;
        }
        if (started) cycles++;
        else before_first++;
    }
    results_DDR[0] = cycles;
    results_DDR[1] = cycles - emitted;   // starved cycles
    results_DDR[2] = checksum;
    results_DDR[3] = emitted;
    results_DDR[4] = before_first;
}

extern "C" void two_port_records_top(hls::burst_maxi<Beat> a_DDR, hls::burst_maxi<Beat> b_DDR, Word* results_DDR,
                                     int num_beats, int one_port) {
#pragma HLS INTERFACE m_axi port=a_DDR       bundle=gmem0 offset=slave depth=4096
#pragma HLS INTERFACE m_axi port=b_DDR       bundle=gmem1 offset=slave depth=4096
#pragma HLS INTERFACE m_axi port=results_DDR bundle=gmem2 offset=slave depth=8
#pragma HLS DATAFLOW
    hls::stream<Beat> a_beats, b_beats;
#pragma HLS STREAM variable=a_beats depth=FIFO_BEATS
#pragma HLS STREAM variable=b_beats depth=FIFO_BEATS
#pragma HLS BIND_STORAGE variable=a_beats type=fifo impl=bram
#pragma HLS BIND_STORAGE variable=b_beats type=fifo impl=bram
    read_blocks(a_DDR, num_beats, one_port, 0, a_beats);
    read_blocks(b_DDR, num_beats, one_port, 1, b_beats);
    merge(a_beats, b_beats, num_beats, one_port, results_DDR);
}
