#ifndef SW_FLAT_EFIELD_MODEL_HPP
#define SW_FLAT_EFIELD_MODEL_HPP

// efield_model -- efield_CU_top with its AIE FFT graph replaced by pl/test/efield_aie_standin.hpp's float FFT, for
// the g++ model of the placer_pl xclbin. Its own translation unit (efield_model.cpp): efield_CU needs the real HLS
// headers (ap_uint streams), while placer_pl and density_CU_top build against tier1_stub.hpp. Meow.

namespace pinrec { struct SlotBeat; }

namespace sw_flat::placer_pl {

// efield_CU's field_DDR layout (efield_CU.hpp, static_asserted in efield_model.cpp), for hosts that cannot include it. Meow.
constexpr int FIELD_GRID = 1024;
constexpr long FIELD_MATRIX_BEATS = (long)FIELD_GRID * FIELD_GRID / 16;
enum FieldRegion { REGION_RHO = 0, REGION_SCRATCH = 1, REGION_EX = 2, REGION_EY = 3, NUM_FIELD_REGIONS = 4 };

// The field solve on field_DDR (efield_CU's four regions: RHO in, EX and EY out). Returns the number of AIE stream
// faults (a lane's frame count, a beat left on a stream, a bad keep / last): 0 on a clean run. Meow.
long efield_model(pinrec::SlotBeat* field_DDR, float forward_scale);

} // namespace sw_flat::placer_pl

#endif
