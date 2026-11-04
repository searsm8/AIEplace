// RTL co-sim of slot_reduce_top on COMBINE's recorded terms: the three totals must equal the C module's norms bit
// for bit. Run from reduce_cosim.tcl. Meow.

#include "format/pin_record.hpp"

#include <cstdio>
#include <cstring>
#include <vector>

struct NormTermsBeat { pinrec::SlotBeat grad, gwl, gden; };

extern "C" void slot_reduce_top(const NormTermsBeat* terms, int num_beats, float* totals);

int main() {
    FILE* file = fopen("norm_terms.bin", "rb");
    if (!file) { printf("FAIL: no norm_terms.bin\n"); return 1; }
    fseek(file, 0, SEEK_END);
    const long num_beats = (ftell(file) - 3 * (long)sizeof(float)) / (long)sizeof(NormTermsBeat);
    fseek(file, 0, SEEK_SET);
    if (num_beats > COSIM_DEPTH) { printf("FAIL: %ld beats > depth\n", num_beats); return 1; }
    std::vector<NormTermsBeat> terms(COSIM_DEPTH);
    float want[3], totals[COSIM_DEPTH] = {};
    if ((long)fread(terms.data(), sizeof(NormTermsBeat), num_beats, file) != num_beats || fread(want, sizeof(float), 3, file) != 3) {
        printf("FAIL: short read\n");
        return 1;
    }
    fclose(file);

    slot_reduce_top(terms.data(), (int)num_beats, totals);
    int failed = 0;
    const char* names[3] = {"grad", "gwl", "gden"};
    for (int n = 0; n < 3; n++) {
        const bool differ = std::memcmp(&totals[n], &want[n], sizeof(float)) != 0;
        printf("%-4s device %.9g want %.9g%s\n", names[n], totals[n], want[n], differ ? " DIFFERS" : "");
        failed += differ;
    }
    printf("%ld beats\n", num_beats);
    printf(failed ? "FAIL: slot_reduce co-sim\n" : "PASS: slot_reduce co-sim\n");
    return failed != 0;
}
