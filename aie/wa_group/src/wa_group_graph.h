#ifndef AIE_WA_GROUP_GRAPH_H
#define AIE_WA_GROUP_GRAPH_H

// wa_group_graph.h -- TILES wa_group tiles behind one 128-bit PLIO pair: the PL's packets fan out
// through a pktsplit by packet id (one id per tile) and the answers come back through a pktmerge,
// each still carrying its tile's id. Packet switching runs in the array's stream switches, so it
// costs no PL wiring. The pktsplit/pktmerge width is one switch's worth (<= 32 per the ADF limit). Meow.

#include <adf.h>
#include "wa_group_kernel.h"

#ifndef WA_IN_FIFO
#define WA_IN_FIFO 0    // 32-bit words of FIFO on each tile's in net; 0 = none
#endif
#ifndef WA_OUT_FIFO
#define WA_OUT_FIFO 0   // the same on each tile's out net
#endif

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
            adf::connect<adf::pktstream> to_tile(split.out[t], tiles[t].in[0]);
            adf::connect<adf::pktstream> from_tile(tiles[t].out[0], merge.in[t]);
            // A tile reads a packet, computes, then writes: without room on these nets, a tile still busy holds
            // the pktsplit (and every tile behind it) and waits on the pktmerge (aiesim 28 tiles, 2026-12-09). Meow.
            if (WA_IN_FIFO > 0) adf::fifo_depth(to_tile) = WA_IN_FIFO;
            if (WA_OUT_FIFO > 0) adf::fifo_depth(from_tile) = WA_OUT_FIFO;
        }
        adf::connect<adf::pktstream>(merge.out[0], out);
    }
};

#endif // AIE_WA_GROUP_GRAPH_H
