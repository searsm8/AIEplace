// two_port_records_tb -- csim/cosim: both modes deliver every beat in buffer order (checksum vs a plain loop). Meow.
#include <ap_int.h>
#include <hls_burst_maxi.h>
#include <cstdint>
#include <cstdio>

typedef ap_uint<512> Beat;
typedef ap_uint<64>  Word;
extern "C" void two_port_records_top(hls::burst_maxi<Beat> a_DDR, hls::burst_maxi<Beat> b_DDR, Word* results_DDR,
                                     int num_beats, int one_port);

static const int TB_BEATS = 11 * 64;   // odd block count: port A gets one more block than B. Meow.

int main() {
    static Beat buffer[TB_BEATS];
    uint64_t expected = 0;
    for (int b = 0; b < TB_BEATS; b++) {
        uint64_t folded = 0;
        for (int w = 0; w < 8; w++) {
            const uint64_t word = (uint64_t(b) * 0x9E3779B97F4A7C15ull) ^ (uint64_t(w) << 56) ^ (uint64_t(w) * 1000003u);
            buffer[b].range(64 * w + 63, 64 * w) = word;
            folded ^= word;
        }
        expected = ((expected << 1) | (expected >> 63)) ^ folded ^ uint64_t(b);
    }
    int failures = 0;
    for (int one_port = 0; one_port <= 1; one_port++) {
        Word results[8] = {0};
        two_port_records_top(buffer, buffer, results, TB_BEATS, one_port);
        const bool ok = uint64_t(results[2]) == expected && int(results[3]) == TB_BEATS;
        printf("%s one_port=%d checksum %016llx expected %016llx beats %d cycles %llu starved %llu\n", ok ? "PASS" : "FAIL", one_port,
               (unsigned long long)uint64_t(results[2]), (unsigned long long)expected, int(results[3]),
               (unsigned long long)uint64_t(results[0]), (unsigned long long)uint64_t(results[1]));
        failures += !ok;
    }
    return failures;
}
