// port_pair_tb.cpp -- asserts read_pair delivers both arrays in order. Meow.
#include "format/pin_record.hpp"
#include <hls_burst_maxi.h>
#include <cstdint>
#include <cstdio>
#include <vector>
using pinrec::SlotBeat;
extern "C" void port_pair_top(hls::burst_maxi<SlotBeat> x, hls::burst_maxi<SlotBeat> y, int num_blocks, uint32_t* checksum);
#ifndef PORT_TB_BLOCKS
#define PORT_TB_BLOCKS 32
#endif
#ifndef PORT_BLOCK_BEATS
#define PORT_BLOCK_BEATS 64
#endif
int main() {
    const int num_blocks = PORT_TB_BLOCKS, beats = num_blocks * PORT_BLOCK_BEATS;
    static SlotBeat x[4096], y[4096];
    uint32_t expected = 0;
    for (int b = 0; b < beats; b++) {
        uint32_t a = 1000003u * b + 7, c = 2000029u * b + 11;
        *(uint32_t*)&x[b].v[0] = a;
        *(uint32_t*)&y[b].v[15] = c;
        expected += a ^ (c << 1);
    }
    uint32_t checksum = 0;
    port_pair_top(x, y, num_blocks, &checksum);
    printf("%s checksum %u expected %u\n", checksum == expected ? "PASS" : "FAIL", checksum, expected);
    return checksum == expected ? 0 : 1;
}
