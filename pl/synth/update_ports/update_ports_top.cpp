// update_ports_top.cpp -- iteration_update_CU's 7-port layout (PLAN_45_update_ports_20261102.md), with a stand-in
// for the math: do bursting readers and writers on shared bundles keep up with one beat per 2 cycles, in both
// calls, reading and writing at once? The host points each argument at COMBINE's or STEP's array. Owned-beat
// order only: the op-chosen addresses of merge and the send are not here. Meow.

#include <hls_stream.h>
#include <cstdint>

#ifndef PORT_BLOCK_BEATS
#define PORT_BLOCK_BEATS 16
#endif
constexpr int BLOCKS_AHEAD = 2;      // requests ahead of data, responses behind it: DDR latency is paid once
constexpr int NUM_SEGMENTS = 3;
constexpr int FIFO_DEPTH = PORT_BLOCK_BEATS + 8;

struct Beat { uint32_t w[16]; };     // one 512-bit DDR beat
struct Segments { int base[NUM_SEGMENTS], beats[NUM_SEGMENTS]; };

static int total_beats(const Segments& s) {
#pragma HLS INLINE
    return s.beats[0] + s.beats[1] + s.beats[2];
}

// One array, one channel, plain sequential loops: HLS infers the bursts, as in hpwl_gradient_CU, which closes
// 250 MHz this way. Manual burst_maxi could not: request and data in one pipeline deadlocked or ran slow, and HLS
// rejects one burst_maxi in two dataflow processes. Meow.
template <class T>
static void read_segment(const T* a_DDR, int base, int num_beats, hls::stream<T>& a_out) {
read_segment_loop:
    for (int b = 0; b < num_beats; b++) {
#pragma HLS PIPELINE II=1
        a_out.write(a_DDR[base + b]);
    }
}

template <class T>
static void read_all(const T* a_DDR, Segments s, hls::stream<T>& a_out) {
#pragma HLS ARRAY_PARTITION variable=s.base complete
#pragma HLS ARRAY_PARTITION variable=s.beats complete
    for (int g = 0; g < NUM_SEGMENTS; g++) read_segment(a_DDR, s.base[g], s.beats[g], a_out);
}

static void write_segment(Beat* a_DDR, int base, int num_beats, hls::stream<Beat>& a_in) {
write_segment_loop:
    for (int b = 0; b < num_beats; b++) {
#pragma HLS PIPELINE II=1
        a_DDR[base + b] = a_in.read();
    }
}

static void write_all(Beat* a_DDR, Segments s, bool enable, hls::stream<Beat>& a_in) {
#pragma HLS ARRAY_PARTITION variable=s.base complete
#pragma HLS ARRAY_PARTITION variable=s.beats complete
    if (enable)
        for (int g = 0; g < NUM_SEGMENTS; g++) write_segment(a_DDR, s.base[g], s.beats[g], a_in);
}

// The stand-in: one beat per 2 cycles from every read, into every write the call makes. Meow.
static void math_stage(int num_beats, bool step, hls::stream<uint16_t>& mask_in,
                       hls::stream<Beat>& p2_in, hls::stream<Beat>& p3_in, hls::stream<Beat>& p4x_in, hls::stream<Beat>& p4y_in,
                       hls::stream<Beat>& p5x_in, hls::stream<Beat>& p5y_in, hls::stream<Beat>& p6_in,
                       hls::stream<Beat>& p4x_out, hls::stream<Beat>& p4y_out, hls::stream<Beat>& p5x_out, hls::stream<Beat>& p5y_out,
                       hls::stream<Beat>& p6_out, uint32_t& sum) {
    uint32_t running = 0;
math_loop:
    for (int b = 0; b < num_beats; b++) {
#pragma HLS PIPELINE II=2
        const uint16_t mask = mask_in.read();
        const Beat p2 = p2_in.read(), p3 = p3_in.read(), p4x = p4x_in.read(), p4y = p4y_in.read();
        const Beat p5x = p5x_in.read(), p5y = p5y_in.read(), p6 = p6_in.read();
        Beat out0, out1, out2, out3, out4;
        for (int j = 0; j < 16; j++) {
            const uint32_t on = (mask >> j) & 1 ? 0xffffffffu : 0u;
            out0.w[j] = (p2.w[j] ^ p4x.w[j] ^ p5x.w[j]) & on;
            out1.w[j] = (p3.w[j] ^ p4y.w[j] ^ p5y.w[j]) & on;
            out2.w[j] = (p4x.w[j] ^ p6.w[j]) & on;
            out3.w[j] = (p4y.w[j] ^ p6.w[j]) & on;
            out4.w[j] = (p2.w[j] ^ p3.w[j] ^ p6.w[j]) & on;
        }
        running ^= out0.w[0] ^ out1.w[15];
        p4x_out.write(out0);
        p4y_out.write(out1);
        if (step) { p5x_out.write(out2); p5y_out.write(out3); p6_out.write(out4); }
    }
    sum = running;
}

static void run_ports(const Beat* p2, const Beat* p3, const Beat* p4_rd_x, const Beat* p4_rd_y,
                      Beat* p4_wr_x, Beat* p4_wr_y, const Beat* p5_rd_x, const Beat* p5_rd_y,
                      Beat* p5_wr_x, Beat* p5_wr_y, const Beat* p6_rd, Beat* p6_wr,
                      const uint16_t* movable, Segments s, int num_beats, bool step, uint32_t& sum) {
#pragma HLS DATAFLOW
    hls::stream<uint16_t> mask;
    hls::stream<Beat> p2_s, p3_s, p4x_s, p4y_s, p5x_s, p5y_s, p6_s, out4x, out4y, out5x, out5y, out6;
#pragma HLS STREAM variable=mask depth=FIFO_DEPTH
#pragma HLS STREAM variable=p2_s depth=FIFO_DEPTH
#pragma HLS STREAM variable=p3_s depth=FIFO_DEPTH
#pragma HLS STREAM variable=p4x_s depth=FIFO_DEPTH
#pragma HLS STREAM variable=p4y_s depth=FIFO_DEPTH
#pragma HLS STREAM variable=p5x_s depth=FIFO_DEPTH
#pragma HLS STREAM variable=p5y_s depth=FIFO_DEPTH
#pragma HLS STREAM variable=p6_s depth=FIFO_DEPTH
#pragma HLS STREAM variable=out4x depth=FIFO_DEPTH
#pragma HLS STREAM variable=out4y depth=FIFO_DEPTH
#pragma HLS STREAM variable=out5x depth=FIFO_DEPTH
#pragma HLS STREAM variable=out5y depth=FIFO_DEPTH
#pragma HLS STREAM variable=out6 depth=FIFO_DEPTH
    read_all(movable, s, mask);
    read_all(p2, s, p2_s);
    read_all(p3, s, p3_s);
    read_all(p4_rd_x, s, p4x_s);
    read_all(p4_rd_y, s, p4y_s);
    read_all(p5_rd_x, s, p5x_s);
    read_all(p5_rd_y, s, p5y_s);
    read_all(p6_rd, s, p6_s);
    math_stage(num_beats, step, mask, p2_s, p3_s, p4x_s, p4y_s, p5x_s, p5y_s, p6_s, out4x, out4y, out5x, out5y, out6, sum);
    write_all(p4_wr_x, s, true, out4x);
    write_all(p4_wr_y, s, true, out4y);
    write_all(p5_wr_x, s, step, out5x);
    write_all(p5_wr_y, s, step, out5y);
    write_all(p6_wr, s, step, out6);
}

extern "C" void update_ports_top(int step_call, const int* chunks, uint32_t* norms, const uint16_t* movable,
                                 const Beat* p2, const Beat* p3,
                                 const Beat* p4_rd_x, const Beat* p4_rd_y, Beat* p4_wr_x, Beat* p4_wr_y,
                                 const Beat* p5_rd_x, const Beat* p5_rd_y, Beat* p5_wr_x, Beat* p5_wr_y,
                                 const Beat* p6_rd, Beat* p6_wr) {
#pragma HLS INTERFACE m_axi port=chunks   bundle=gmem0 offset=slave depth=6
#pragma HLS INTERFACE m_axi port=norms    bundle=gmem0 offset=slave depth=1
#pragma HLS INTERFACE m_axi port=movable  bundle=gmem1 offset=slave depth=1024 max_read_burst_length=64 num_read_outstanding=8
#pragma HLS INTERFACE m_axi port=p2       bundle=gmem2 offset=slave depth=1024 max_read_burst_length=64 num_read_outstanding=8
#pragma HLS INTERFACE m_axi port=p3       bundle=gmem3 offset=slave depth=1024 max_read_burst_length=64 num_read_outstanding=8
#pragma HLS INTERFACE m_axi port=p4_rd_x bundle=gmem4 channel=0 offset=slave depth=1024 max_read_burst_length=64 num_read_outstanding=8
#pragma HLS INTERFACE m_axi port=p4_rd_y bundle=gmem4 channel=1 offset=slave depth=1024 max_read_burst_length=64 num_read_outstanding=8
#pragma HLS INTERFACE m_axi port=p4_wr_x bundle=gmem4 channel=2 offset=slave depth=1024 max_write_burst_length=64 num_write_outstanding=8
#pragma HLS INTERFACE m_axi port=p4_wr_y bundle=gmem4 channel=3 offset=slave depth=1024 max_write_burst_length=64 num_write_outstanding=8
#pragma HLS INTERFACE m_axi port=p5_rd_x bundle=gmem5 channel=0 offset=slave depth=1024 max_read_burst_length=64 num_read_outstanding=8
#pragma HLS INTERFACE m_axi port=p5_rd_y bundle=gmem5 channel=1 offset=slave depth=1024 max_read_burst_length=64 num_read_outstanding=8
#pragma HLS INTERFACE m_axi port=p5_wr_x bundle=gmem5 channel=2 offset=slave depth=1024 max_write_burst_length=64 num_write_outstanding=8
#pragma HLS INTERFACE m_axi port=p5_wr_y bundle=gmem5 channel=3 offset=slave depth=1024 max_write_burst_length=64 num_write_outstanding=8
#pragma HLS INTERFACE m_axi port=p6_rd    bundle=gmem6 channel=0 offset=slave depth=1024 max_read_burst_length=64 num_read_outstanding=8
#pragma HLS INTERFACE m_axi port=p6_wr    bundle=gmem6 channel=1 offset=slave depth=1024 max_write_burst_length=64 num_write_outstanding=8
#pragma HLS INTERFACE s_axilite port=step_call
#pragma HLS INTERFACE s_axilite port=return
    Segments s;
#pragma HLS ARRAY_PARTITION variable=s.base complete
#pragma HLS ARRAY_PARTITION variable=s.beats complete
load_segments:
    for (int g = 0; g < NUM_SEGMENTS; g++) {
#pragma HLS PIPELINE II=2
        s.base[g] = chunks[2 * g];
        s.beats[g] = chunks[2 * g + 1];
    }
    uint32_t sum = 0;
    run_ports(p2, p3, p4_rd_x, p4_rd_y, p4_wr_x, p4_wr_y, p5_rd_x, p5_rd_y, p5_wr_x, p5_wr_y, p6_rd, p6_wr, movable, s, total_beats(s), step_call != 0, sum);
    norms[0] = sum;
}
