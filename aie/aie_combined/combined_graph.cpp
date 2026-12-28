// combined_graph.cpp -- the one AIE graph an xclbin carries when both AIE modules are in it (#45):
//   field math  (aie/efield_math, this branch):      8 lanes, columns 0-11, 64-bit PLIOs field_in/out0..7
//   WA gradient (aie/wa_group, claude/aie-hpwl-grad): 4 x 28 tiles, columns 12-49, 128-bit PLIOs wa_in/out0..3
// The wa_group sources are not on this branch; build_combined.sh fetches them at a pinned commit. WaGroupHw below
// mirrors that branch's src/graph_hw.cpp (which defines its own global graph, so it cannot be included). Meow.

#include <adf.h>
#include <string>
#include "efield_math_graph.h"
#include "wa_group_graph.h"

#ifndef WA_TILES_PER_PLIO
#define WA_TILES_PER_PLIO 28
#endif
constexpr int WA_PLIOS = 4;
constexpr int WA_FIRST_COLUMN = FIELD_LAST_COLUMN + 1;
constexpr int WA_BAND_COLUMNS = (50 - WA_FIRST_COLUMN) / WA_PLIOS;   // 9: bands 12-20, 21-29, 30-38, 39-49

class WaGroupHw : public adf::graph {
public:
    adf::input_plio  wa_in[WA_PLIOS];
    adf::output_plio wa_out[WA_PLIOS];
    WaGroupFanout<WA_TILES_PER_PLIO> fanout[WA_PLIOS];
    WaGroupHw() {
        for (int p = 0; p < WA_PLIOS; p++) {
            wa_in[p]  = adf::input_plio::create("wa_in" + std::to_string(p), adf::plio_128_bits, "data/wa_in" + std::to_string(p) + ".dat");
            wa_out[p] = adf::output_plio::create("wa_out" + std::to_string(p), adf::plio_128_bits, "wa_out" + std::to_string(p) + ".dat");
            adf::connect<>(wa_in[p].out[0], fanout[p].in);
            adf::connect<>(fanout[p].out, wa_out[p].in[0]);
#ifdef WA_BANDS
            // Each fanout in its own band of columns: with all four free over 12-49, the combined graph's global
            // placer timed out (aie_combined_1, 2026-12-03). Meow.
            const int first = WA_FIRST_COLUMN + p * WA_BAND_COLUMNS;
            const int last = p == WA_PLIOS - 1 ? 49 : first + WA_BAND_COLUMNS - 1;
#else
            const int first = WA_FIRST_COLUMN, last = 49;
#endif
            adf::location<adf::graph>(fanout[p]) = adf::area_group({{adf::aie_tile, first, 0, last, 7},
                                                                     {adf::shim_tile, first, 0, last, 0}});
        }
    }
};

EfieldMathGraph efield_math;
WaGroupHw wa_graph;

// aiecompiler --target=hw still builds a simulation wrapper that calls main(): without one the build fails at its
// last step (aie_combined_1). Both graphs free-run on the card; this only satisfies the wrapper. Meow.
#if defined(__AIESIM__) || defined(__X86SIM__)
int main() {
    efield_math.init();
    wa_graph.init();
    efield_math.run(1);
    wa_graph.run(1);
    efield_math.end();
    wa_graph.end();
    return 0;
}
#endif
