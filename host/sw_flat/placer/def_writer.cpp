// def_writer.cpp -- sw_flat_place's final placement as <output_dir>/<design>.def, in the form sw_only's
// DataBase::writeDEF gives it, so vck5000/tools/lgdp.py legalizes either the same way: one DEF for every
// tier (lgdp turns it into a .pl for ISPD2005 and MMS with def_to_bookshelf_pl.py).
//
// The header, DIEAREA and COMPONENTS are sw_only's, character for character, except that a component
// line carries no LEF macro name (FlatDesign does not keep it; neither patcher reads it). PINS and NETS
// are not written: the patchers take everything but the placements from the original files.
// Components are the non-IO-pad nodes in name order (DataBase's std::map), at float position plus the
// die shift, printed at ostream's default 6 significant digits as sw_only prints them. Meow.

#include "placer.hpp"

#include <algorithm>
#include <fstream>
#include <locale>

namespace sw_flat {

void write_def(const Placer& placer, const std::string& output_dir)
{
    const FlatDesign& design = placer.design;
    std::vector<int> components;
    for (int node = 0; node < design.num_nodes(); node++)
        if (design.node_kind[node] != NodeKind::IO_PAD) components.push_back(node);
    std::sort(components.begin(), components.end(),
              [&](int a, int b) { return design.node_name[a] < design.node_name[b]; });

    std::ofstream out(output_dir + "/" + design.name + ".def");
    out.imbue(std::locale::classic());
    out << "# Design after global placement\n"
        << "# Produced by sw_flat_place\n"
        << "VERSION 5.8 ;\n"
        << "DIVIDERCHAR \"/\" ;\n"
        << "BUSBITCHARS \"[]\" ;\n"
        << "DESIGN " << design.name << " ;\n"
        << "UNITS DISTANCE MICRONS " << design.units_per_micron << " ;\n\n";
    out << "DIEAREA ( " << design.die_xl + design.die_shift_x << " " << design.die_yl + design.die_shift_y << " ) ( "
        << design.die_xh + design.die_shift_x << " " << design.die_yh + design.die_shift_y << " ) ;\n\n";
    out << "COMPONENTS " << components.size() << " ;\n";
    for (int node : components) {
        const long slot = placer.layout.home_slot[node];
        const float x = slot >= 0 ? placer.next.node_pos[slot].x : design.node_x[node];
        const float y = slot >= 0 ? placer.next.node_pos[slot].y : design.node_y[node];
        out << "    - " << design.node_name[node] << "\n"
            << "      + PLACED ( " << x + design.die_shift_x << " " << y + design.die_shift_y << " ) N ;\n";
    }
    out << "END COMPONENTS\n\nEND DESIGN\n";
}

}   // namespace sw_flat
