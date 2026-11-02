// update_ports_tb.cpp -- both calls through the 7 ports: every written beat and the sum, against a software
// model of the stand-in math. Segments are not contiguous and not multiples of a block. Buffers match the
// pragma's depth, or the co-sim wrapper segfaults (noteToSelf). Meow.
#include <hls_burst_maxi.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
struct Beat { uint32_t w[16]; };
extern "C" void update_ports_top(int step_call, const int* chunks, uint32_t* norms, hls::burst_maxi<uint16_t> movable,
                                 hls::burst_maxi<Beat> p2, hls::burst_maxi<Beat> p3,
                                 hls::burst_maxi<Beat> p4_rd_x, hls::burst_maxi<Beat> p4_rd_y, hls::burst_maxi<Beat> p4_wr_x, hls::burst_maxi<Beat> p4_wr_y,
                                 hls::burst_maxi<Beat> p5_rd_x, hls::burst_maxi<Beat> p5_rd_y, hls::burst_maxi<Beat> p5_wr_x, hls::burst_maxi<Beat> p5_wr_y,
                                 hls::burst_maxi<Beat> p6_rd, hls::burst_maxi<Beat> p6_wr);
constexpr int DEPTH = 1024;
constexpr uint32_t UNWRITTEN = 0xabababab;
static Beat rd[7][DEPTH], wr[5][DEPTH];
static uint16_t movable[DEPTH];
#ifndef TB_DIVISOR
#define TB_DIVISOR 1
#endif
static int chunks[6] = {0, 301 / TB_DIVISOR, 340, 203 / TB_DIVISOR, 600, 150 / TB_DIVISOR};   // base, beats
static uint32_t norms[1];

static int run(int step) {
    for (int a = 0; a < 7; a++) for (int b = 0; b < DEPTH; b++) for (int j = 0; j < 16; j++) rd[a][b].w[j] = (a + 1) * 2654435761u ^ (b * 40503u + j * 977u + step * 13u);
    for (int b = 0; b < DEPTH; b++) movable[b] = (uint16_t)(0xffff ^ (b * 37));
    std::memset(wr, 0xab, sizeof wr);
    update_ports_top(step, chunks, norms, movable, rd[0], rd[1], rd[2], rd[3], wr[0], wr[1], rd[4], rd[5], wr[2], wr[3], rd[6], wr[4]);
    long differ = 0, touched_outside = 0;
    uint32_t sum = 0;
    static bool in_segment[DEPTH];
    std::memset(in_segment, 0, sizeof in_segment);
    for (int g = 0; g < 3; g++) for (int b = chunks[2 * g]; b < chunks[2 * g] + chunks[2 * g + 1]; b++) {
        in_segment[b] = true;
        for (int j = 0; j < 16; j++) {
            const uint32_t on = (movable[b] >> j) & 1 ? 0xffffffffu : 0u;
            const uint32_t e0 = (rd[0][b].w[j] ^ rd[2][b].w[j] ^ rd[4][b].w[j]) & on, e1 = (rd[1][b].w[j] ^ rd[3][b].w[j] ^ rd[5][b].w[j]) & on;
            const uint32_t e2 = (rd[2][b].w[j] ^ rd[6][b].w[j]) & on, e3 = (rd[3][b].w[j] ^ rd[6][b].w[j]) & on, e4 = (rd[0][b].w[j] ^ rd[1][b].w[j] ^ rd[6][b].w[j]) & on;
            differ += wr[0][b].w[j] != e0;
            differ += wr[1][b].w[j] != e1;
            if (j == 0) sum ^= e0;
            if (j == 15) sum ^= e1;
            differ += wr[2][b].w[j] != (step ? e2 : UNWRITTEN);
            differ += wr[3][b].w[j] != (step ? e3 : UNWRITTEN);
            differ += wr[4][b].w[j] != (step ? e4 : UNWRITTEN);
        }
    }
    for (int b = 0; b < DEPTH; b++) if (!in_segment[b]) for (int a = 0; a < 5; a++) touched_outside += wr[a][b].w[3] != UNWRITTEN;
    const bool ok = differ == 0 && touched_outside == 0 && sum == norms[0];
    printf("%s step=%d: %ld words differ, %ld beats written outside, sum %u vs %u\n", ok ? "ok  " : "FAIL", step, differ, touched_outside, norms[0], sum);
    return ok ? 0 : 1;
}

int main() {
    const int failed = run(0) + run(1);
    printf(failed ? "FAIL: update_ports\n" : "PASS: update_ports\n");
    return failed;
}
