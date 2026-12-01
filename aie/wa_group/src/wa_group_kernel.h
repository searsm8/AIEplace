#ifndef AIE_WA_GROUP_KERNEL_H
#define AIE_WA_GROUP_KERNEL_H

#include <adf.h>
#include "aie_api/aie.hpp"
#include "aie_api/aie_adf.hpp"
#include "wa_group_format.hpp"

// One wa_group tile. A kernel class, not a free function, so every tile owns its buffers: the
// x86 simulator runs all tiles in one process and shared file-scope arrays crashed it. Meow.
class WaGroupTile {
    alignas(32) float x_buf   [wagroup::MAX_DEGREE * wagroup::VEC];
    alignas(32) float ap_buf  [wagroup::MAX_DEGREE * wagroup::VEC];
    alignas(32) float am_buf  [wagroup::MAX_DEGREE * wagroup::VEC];
    alignas(32) float grad_buf[wagroup::MAX_DEGREE * wagroup::VEC];
    alignas(32) float pair_table[(wagroup::LUT_MAX + 1) * wagroup::PAIR_FLOATS];
    alignas(32) int32 offset_scratch[2][wagroup::VEC];
    alignas(32) float pair_scratch[2][wagroup::VEC * wagroup::PAIR_FLOATS];
public:
    void run(input_pktstream* __restrict in, output_pktstream* __restrict out);
    static void registerKernelClass() { REGISTER_FUNCTION(WaGroupTile::run); }
};

#endif // AIE_WA_GROUP_KERNEL_H
