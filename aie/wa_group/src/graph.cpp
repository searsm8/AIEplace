// graph.cpp -- one wa_group tile between a PLIO in and a PLIO out, for simulation (WaGroupGraph).
// The real design runs ~25 of these behind packet splitters; one is enough to verify the kernel and
// time a group. The call ends on the stream's degree-0 vector, so the graph runs once. Meow.

#include <adf.h>
#include "wa_group_kernel.h"

using namespace adf;

class WaGroupGraph : public graph {
public:
    kernel wa_kernel;
    input_plio  pl_in;
    output_plio pl_out;

    WaGroupGraph() {
        wa_kernel = kernel::create(wa_group_kernel);
        pl_in  = input_plio::create("wa_in",   plio_128_bits, "data/input.dat");
        pl_out = output_plio::create("wa_out", plio_128_bits, "output.dat");
        connect<stream>(pl_in.out[0], wa_kernel.in[0]);
        connect<stream>(wa_kernel.out[0], pl_out.in[0]);
        source(wa_kernel) = "wa_group_kernel.cpp";
        runtime<ratio>(wa_kernel) = 0.9;
    }
};

WaGroupGraph wa_graph;

#if defined(__AIESIM__) || defined(__X86SIM__)
int main(void) {
    wa_graph.init();
    wa_graph.run(1);
    wa_graph.end();
    return 0;
}
#endif
