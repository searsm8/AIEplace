// graph.cpp -- simulation top: SIM_TILES wa_group tiles behind one PLIO pair. The kernels return on
// CMD_END, so graph.run(1) processes the whole input file once. Meow.

#include <adf.h>
#include "wa_group_graph.h"

#ifndef SIM_TILES
#define SIM_TILES 2
#endif

class WaGroupSim : public adf::graph {
public:
    adf::input_plio  pl_in;
    adf::output_plio pl_out;
    WaGroupFanout<SIM_TILES> fanout;
    WaGroupSim() {
        pl_in  = adf::input_plio::create("wa_in",   adf::plio_128_bits, "data/input.dat");
        pl_out = adf::output_plio::create("wa_out", adf::plio_128_bits, "output.dat");
        adf::connect<>(pl_in.out[0], fanout.in);
        adf::connect<>(fanout.out, pl_out.in[0]);
    }
};

WaGroupSim wa_graph;

#if defined(__AIESIM__) || defined(__X86SIM__)
int main(void) {
    wa_graph.init();
    wa_graph.run(1);
    wa_graph.end();
    return 0;
}
#endif
