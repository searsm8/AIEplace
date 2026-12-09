// graph_hw.cpp -- the wa_group graph the xclbin links: AIE_PLIOS fan-outs of WA_TILES_PER_PLIO tiles,
// one 128-bit PLIO pair each (wa_in<p> / wa_out<p>), matching hpwl_gradient_aie_CU's to_aie / from_aie.
//
// Size: one tile does ~35 M pins/s (aiesim 2026-12-01, 286 cycles a pin-vector at 1.25 GHz); the pump
// issues a record beat a cycle at 250 MHz, ~2 pin-vectors, so ~114 tiles keep up with it: 4 x 28 = 112.
// Kept to columns 12-49 so the field solve's graph (aie/efield_math, columns 0-11) fits beside it.
// The tiles never return (no CMD_END on the card): the graph free-runs from load, as XRT 2.18 refuses
// graph control (efield_graph.cpp). Meow.

#include <adf.h>
#include <string>
#include "wa_group_graph.h"

#ifndef WA_TILES_PER_PLIO
#define WA_TILES_PER_PLIO 28
#endif
#ifndef WA_PLIOS
#define WA_PLIOS 4   // PLIO pairs; the pump is built with the same PL_AIE_PLIOS. Meow.
#endif
constexpr int WA_FIRST_COLUMN = 12;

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
            adf::location<adf::graph>(fanout[p]) = adf::area_group({{adf::aie_tile, WA_FIRST_COLUMN, 0, 49, 7},
                                                                     {adf::shim_tile, WA_FIRST_COLUMN, 0, 49, 0}});
        }
    }
};

WaGroupHw wa_graph;

#if defined(__AIESIM__) || defined(__X86SIM__)
int main(void) {
    wa_graph.init();
    wa_graph.run(1);
    wa_graph.end();
    return 0;
}
#endif
