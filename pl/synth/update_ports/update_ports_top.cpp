// update_ports_top.cpp -- iteration_update_CU's 7-port layout (PLAN_45_update_ports_20261102.md), with a stand-in
// for the math: do bursting readers and writers on shared bundles keep up with one beat per 2 cycles, in both
// calls, reading and writing at once? The host points each argument at COMBINE's or STEP's array. Owned-beat
// order only: the op-chosen addresses of merge and the send are not here. Meow.

#include <hls_burst_maxi.h>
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

// Walks the segments in blocks: the request side and the data side each keep one. A down-counter and a running
// address, because recomputing base + done and beats - done from the segment arrays was a 5.3 ns chain. Meow.
struct BlockWalker {
    int seg, left, addr;
    void start(const Segments& s) { seg = 0; left = s.beats[0]; addr = s.base[0]; }
    int next_base() const { return addr; }
    int next_len() const { return left > PORT_BLOCK_BEATS ? PORT_BLOCK_BEATS : left; }
    void advance(const Segments& s, int len) {
        left -= len;
        addr += len;
        if (left == 0 && seg + 1 < NUM_SEGMENTS) { seg++; left = s.beats[seg]; addr = s.base[seg]; }
    }
};

static int total_beats(const Segments& s) {
#pragma HLS INLINE
    return s.beats[0] + s.beats[1] + s.beats[2];
}

// The read data sits one cycle in held_REG: the bus read and the FIFO write do not fit one 2.5 ns state. Meow.
template <class T>
static void read_one(hls::burst_maxi<T> a_DDR, Segments s, int total, hls::stream<T>& a_out) {
#pragma HLS ARRAY_PARTITION variable=s.base complete
#pragma HLS ARRAY_PARTITION variable=s.beats complete
    const int lead = BLOCKS_AHEAD * PORT_BLOCK_BEATS;
    BlockWalker request, data;
    request.start(s);
    data.start(s);
    int request_left = 0, data_left = 0;
    T held_REG;
    bool held_valid = false;
read_one_loop:
    for (int t = 0; t < total + lead + 1; t++) {
#pragma HLS PIPELINE II=1
        if (held_valid) a_out.write(held_REG);
        if (t < total) {
            if (request_left == 0) {
                const int len = request.next_len();
                a_DDR.read_request(request.next_base(), len);
                request.advance(s, len);
                request_left = len;
            }
            request_left--;
        }
        held_valid = t >= lead && t < total + lead;
        if (held_valid) {
            if (data_left == 0) { const int len = data.next_len(); data.advance(s, len); data_left = len; }
            held_REG = a_DDR.read();
            data_left--;
        }
    }
}

// x and y blocks alternate on one bundle. Meow.
static void read_pair(hls::burst_maxi<Beat> x_DDR, hls::burst_maxi<Beat> y_DDR, Segments s, int num_beats,
                      hls::stream<Beat>& x_out, hls::stream<Beat>& y_out) {
#pragma HLS ARRAY_PARTITION variable=s.base complete
#pragma HLS ARRAY_PARTITION variable=s.beats complete
    const int total = 2 * num_beats, lead = BLOCKS_AHEAD * 2 * PORT_BLOCK_BEATS;
    BlockWalker request, data;
    request.start(s);
    data.start(s);
    int request_left = 0, data_left = 0;
    bool request_y = true, data_y = true;   // the first block flips to x
    Beat held_REG;
    bool held_valid = false, held_y = false;
read_pair_loop:
    for (int t = 0; t < total + lead + 1; t++) {
#pragma HLS PIPELINE II=1
        if (held_valid) {
            if (held_y) y_out.write(held_REG);
            else        x_out.write(held_REG);
        }
        if (t < total) {
            if (request_left == 0) {
                const int len = request.next_len();
                request_y = !request_y;
                if (request_y) { y_DDR.read_request(request.next_base(), len); request.advance(s, len); }
                else           x_DDR.read_request(request.next_base(), len);
                request_left = len;
            }
            request_left--;
        }
        held_valid = t >= lead && t < total + lead;
        if (held_valid) {
            if (data_left == 0) {
                const int len = data.next_len();
                data_y = !data_y;
                if (data_y) data.advance(s, len);
                data_left = len;
            }
            held_REG = data_y ? y_DDR.read() : x_DDR.read();
            held_y = data_y;
            data_left--;
        }
    }
}

// Responses trail the data by BLOCKS_AHEAD blocks, then drain. Meow.
static void write_one(hls::burst_maxi<Beat> a_DDR, Segments s, int num_beats, bool enable, hls::stream<Beat>& a_in) {
#pragma HLS ARRAY_PARTITION variable=s.base complete
#pragma HLS ARRAY_PARTITION variable=s.beats complete
    const int total = enable ? num_beats : 0;
    BlockWalker walker;
    walker.start(s);
    int left = 0, outstanding = 0;
write_one_loop:
    for (int t = 0; t < total; t++) {
#pragma HLS PIPELINE II=1
        if (left == 0) {
            const int len = walker.next_len();
            a_DDR.write_request(walker.next_base(), len);
            walker.advance(s, len);
            left = len;
        }
        a_DDR.write(a_in.read());
        left--;
        if (left == 0) {
            if (outstanding == BLOCKS_AHEAD) a_DDR.write_response();
            else outstanding++;
        }
    }
drain_responses:
    for (int r = 0; r < outstanding; r++) a_DDR.write_response();
}

static void write_pair(hls::burst_maxi<Beat> x_DDR, hls::burst_maxi<Beat> y_DDR, Segments s, int num_beats, bool enable,
                       hls::stream<Beat>& x_in, hls::stream<Beat>& y_in) {
#pragma HLS ARRAY_PARTITION variable=s.base complete
#pragma HLS ARRAY_PARTITION variable=s.beats complete
    const int total = enable ? 2 * num_beats : 0;
    BlockWalker walker;
    walker.start(s);
    int left = 0, outstanding_x = 0, outstanding_y = 0;
    bool on_y = true;
write_pair_loop:
    for (int t = 0; t < total; t++) {
#pragma HLS PIPELINE II=1
        if (left == 0) {
            const int len = walker.next_len();
            on_y = !on_y;
            if (on_y) { y_DDR.write_request(walker.next_base(), len); walker.advance(s, len); }
            else      x_DDR.write_request(walker.next_base(), len);
            left = len;
        }
        if (on_y) y_DDR.write(y_in.read());
        else      x_DDR.write(x_in.read());
        left--;
        if (left == 0) {
            if (on_y) { if (outstanding_y == BLOCKS_AHEAD) y_DDR.write_response(); else outstanding_y++; }
            else      { if (outstanding_x == BLOCKS_AHEAD) x_DDR.write_response(); else outstanding_x++; }
        }
    }
drain_x:
    for (int r = 0; r < outstanding_x; r++) x_DDR.write_response();
drain_y:
    for (int r = 0; r < outstanding_y; r++) y_DDR.write_response();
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

static void run_ports(hls::burst_maxi<Beat> p2, hls::burst_maxi<Beat> p3, hls::burst_maxi<Beat> p4_rd_x, hls::burst_maxi<Beat> p4_rd_y,
                      hls::burst_maxi<Beat> p4_wr_x, hls::burst_maxi<Beat> p4_wr_y, hls::burst_maxi<Beat> p5_rd_x, hls::burst_maxi<Beat> p5_rd_y,
                      hls::burst_maxi<Beat> p5_wr_x, hls::burst_maxi<Beat> p5_wr_y, hls::burst_maxi<Beat> p6_rd, hls::burst_maxi<Beat> p6_wr,
                      hls::burst_maxi<uint16_t> movable, Segments s, int num_beats, bool step, uint32_t& sum) {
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
    read_one(movable, s, num_beats, mask);
    read_one(p2, s, num_beats, p2_s);
    read_one(p3, s, num_beats, p3_s);
    read_pair(p4_rd_x, p4_rd_y, s, num_beats, p4x_s, p4y_s);
    read_pair(p5_rd_x, p5_rd_y, s, num_beats, p5x_s, p5y_s);
    read_one(p6_rd, s, num_beats, p6_s);
    math_stage(num_beats, step, mask, p2_s, p3_s, p4x_s, p4y_s, p5x_s, p5y_s, p6_s, out4x, out4y, out5x, out5y, out6, sum);
    write_pair(p4_wr_x, p4_wr_y, s, num_beats, true, out4x, out4y);
    write_pair(p5_wr_x, p5_wr_y, s, num_beats, step, out5x, out5y);
    write_one(p6_wr, s, num_beats, step, out6);
}

extern "C" void update_ports_top(int step_call, const int* chunks, uint32_t* norms, hls::burst_maxi<uint16_t> movable,
                                 hls::burst_maxi<Beat> p2, hls::burst_maxi<Beat> p3,
                                 hls::burst_maxi<Beat> p4_rd_x, hls::burst_maxi<Beat> p4_rd_y, hls::burst_maxi<Beat> p4_wr_x, hls::burst_maxi<Beat> p4_wr_y,
                                 hls::burst_maxi<Beat> p5_rd_x, hls::burst_maxi<Beat> p5_rd_y, hls::burst_maxi<Beat> p5_wr_x, hls::burst_maxi<Beat> p5_wr_y,
                                 hls::burst_maxi<Beat> p6_rd, hls::burst_maxi<Beat> p6_wr) {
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
