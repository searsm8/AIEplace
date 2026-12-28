// efield_model.cpp -- efield_model.hpp: efield_CU on the float AIE stand-in, as density_chain's offline model. Meow.

#include "efield_model.hpp"

#ifdef FULL_CARD
#include "efield_aie_lane_standin.hpp"
#else
#include "efield_aie_standin.hpp"
#endif

namespace sw_flat::placer_pl {

static_assert(FIELD_GRID == plalgo::efield::GRID && FIELD_MATRIX_BEATS == plalgo::efield::MATRIX_BEATS, "efield_model.hpp's layout");
static_assert(REGION_RHO == plalgo::efield::RHO && REGION_SCRATCH == plalgo::efield::SCRATCH && REGION_EX == plalgo::efield::EX &&
              REGION_EY == plalgo::efield::EY && NUM_FIELD_REGIONS == plalgo::efield::NUM_REGIONS, "efield_model.hpp's regions");

#ifdef FULL_CARD
// full_card's field mover, efield_aie_CU, with the AIE field-math lanes in software. Meow.
long efield_model(pinrec::SlotBeat* field_DDR, float forward_scale)
{
    efield_test::AieLaneStandin s;
    s.in_double = false;
    efield_test::active_lane_standin = &s;
    plalgo::efield_aie::aie_standin = efield_test::run_active_lane_standin;
    plalgo::efield_aie_CU(field_DDR, field_DDR, field_DDR, field_DDR, forward_scale,
                          s.to[0], s.to[1], s.to[2], s.to[3], s.to[4], s.to[5], s.to[6], s.to[7],
                          s.from[0], s.from[1], s.from[2], s.from[3], s.from[4], s.from[5], s.from[6], s.from[7]);
    plalgo::efield_aie::aie_standin = nullptr;
    long faults = s.leftover_beats() + s.protocol_errors + s.header_errors;
    for (int lane = 0; lane < plalgo::efield::LANES; lane++)
        faults += s.frames[lane] != (long)plalgo::efield::NUM_PASSES * plalgo::efield::GRID / plalgo::efield::LANES;
    return faults;
}
#else
long efield_model(pinrec::SlotBeat* field_DDR, float forward_scale)
{
    efield_test::AieStandin standin;
    standin.in_double = false;   // roughly the cfloat AIE's own error (efield_aie_standin.hpp). Meow.
    efield_test::active_standin = &standin;
    plalgo::efield::aie_standin = efield_test::run_active_standin;
    auto& s = standin;
    plalgo::efield_CU(field_DDR, field_DDR, field_DDR, field_DDR, forward_scale,
                      s.to[0], s.to[1], s.to[2], s.to[3], s.to[4], s.to[5], s.to[6], s.to[7],
                      s.from[0], s.from[1], s.from[2], s.from[3], s.from[4], s.from[5], s.from[6], s.from[7]);
    plalgo::efield::aie_standin = nullptr;
    long faults = standin.leftover_beats() + standin.protocol_errors;
    for (int lane = 0; lane < plalgo::efield::LANES; lane++)
        faults += standin.frames[lane] != (long)plalgo::efield::NUM_PASSES * plalgo::efield::GRID / plalgo::efield::LANES;
    return faults;
}
#endif

} // namespace sw_flat::placer_pl
