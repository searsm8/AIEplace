// micro_fixed_graph.cpp -- one tile running test/micro_fixed.cpp, only to compile it (GRAPH=micro_fixed_graph.cpp test/micro_pipe.sh). Meow.
#include <adf.h>
void micro_kernel(input_stream<int32>* __restrict in, output_stream<int32>* __restrict out);
class MicroGraph : public adf::graph {
public:
    adf::kernel k;
    adf::input_plio pin; adf::output_plio pout;
    MicroGraph() {
        k = adf::kernel::create(micro_kernel);
        adf::source(k) = "micro_fixed.cpp";
        adf::runtime<adf::ratio>(k) = 0.9;
        pin = adf::input_plio::create("m_in", adf::plio_32_bits, "data/m.dat");
        pout = adf::output_plio::create("m_out", adf::plio_32_bits, "m_out.dat");
        adf::connect<adf::stream>(pin.out[0], k.in[0]);
        adf::connect<adf::stream>(k.out[0], pout.in[0]);
    }
};
MicroGraph micro;
