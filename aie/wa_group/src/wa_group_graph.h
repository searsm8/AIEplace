#ifndef AIE_WA_GROUP_GRAPH_H
#define AIE_WA_GROUP_GRAPH_H

// wa_group_graph.h -- TILES wa_group tiles behind one 128-bit PLIO pair: the PL's packets fan out
// through a pktsplit by packet id (one id per tile) and the answers come back through a pktmerge,
// each still carrying its tile's id. Packet switching runs in the array's stream switches, so it
// costs no PL wiring. The pktsplit/pktmerge width is one switch's worth (<= 32 per the ADF limit). Meow.

#include <adf.h>
#include "wa_group_kernel.h"

template <int TILES>
class WaGroupFanout : public adf::graph {
public:
    adf::kernel tiles[TILES];
    adf::pktsplit<TILES> split;
    adf::pktmerge<TILES> merge;
    adf::port<adf::input>  in;
    adf::port<adf::output> out;

    WaGroupFanout() {
        split = adf::pktsplit<TILES>::create();
        merge = adf::pktmerge<TILES>::create();
        adf::connect<adf::pktstream>(in, split.in[0]);
        for (int t = 0; t < TILES; t++) {
            tiles[t] = adf::kernel::create_object<WaGroupTile>();
            adf::source(tiles[t]) = "wa_group_kernel.cpp";
            adf::runtime<adf::ratio>(tiles[t]) = 0.9;
            adf::stack_size(tiles[t]) = 4096;
            adf::connect<adf::pktstream>(split.out[t], tiles[t].in[0]);
            adf::connect<adf::pktstream>(tiles[t].out[0], merge.in[t]);
        }
        adf::connect<adf::pktstream>(merge.out[0], out);
    }
};

#endif // AIE_WA_GROUP_GRAPH_H
