#ifndef AIE_WA_GROUP_KERNEL_H
#define AIE_WA_GROUP_KERNEL_H

#include <adf.h>
#include "aie_api/aie.hpp"
#include "aie_api/aie_adf.hpp"
#include "format/wa_group_format.hpp"

// One wa_group tile. A kernel class, not a free function, so every tile owns its buffers: the
// x86 simulator runs all tiles in one process and shared file-scope arrays crashed it. Meow.
class WaGroupTile {
public:
    static constexpr int MAX_VECTORS = wagroup::MAX_BLOCK_WORDS / wagroup::VEC;   // 16 pin-vectors a packet
    static constexpr int MAX_GROUPS  = wagroup::VEC;                              // 8 groups (degree 2)
    static constexpr int DUMP        = wagroup::MAX_BLOCK_WORDS;                  // x/grad slot for lanes with no net
    static constexpr int BUF_FLOATS  = wagroup::MAX_BLOCK_WORDS + wagroup::VEC;

private:
    alignas(32) float x_buf   [BUF_FLOATS];
    alignas(32) float ap_buf  [BUF_FLOATS];
    alignas(32) float am_buf  [BUF_FLOATS];
    alignas(32) float grad_buf[BUF_FLOATS];
    alignas(32) int32 offset_buf[MAX_VECTORS][2 * wagroup::VEC];   // per pin-vector: a+ lanes, then a- lanes
    // per group of a small block: bbox, the four sums, then the combiner's per-net terms
    alignas(32) float group_max[MAX_GROUPS][wagroup::VEC], group_min[MAX_GROUPS][wagroup::VEC];
    alignas(32) float group_bp[MAX_GROUPS][wagroup::VEC], group_cp[MAX_GROUPS][wagroup::VEC];
    alignas(32) float group_bm[MAX_GROUPS][wagroup::VEC], group_cm[MAX_GROUPS][wagroup::VEC];
    alignas(32) float group_inv_bp2[MAX_GROUPS][wagroup::VEC], group_inv_bm2[MAX_GROUPS][wagroup::VEC];
    alignas(32) float group_neg_cpg[MAX_GROUPS][wagroup::VEC], group_cmg[MAX_GROUPS][wagroup::VEC];
    alignas(32) int32 large_mask[MAX_VECTORS];
    alignas(32) int16 word_index[wagroup::MAX_SMALL + 1][wagroup::MAX_BLOCK_WORDS];
    int32 nets_per_beat_table[wagroup::MAX_SMALL + 1];
    alignas(32) float pair_table[(wagroup::LUT_MAX + 1) * wagroup::PAIR_FLOATS];
    float inv_gamma = 0.0f, inv_lut_step = 0.0f, last_index = 0.0f;

    void configure(input_pktstream* in, int lut_size);
    void small_block(input_pktstream* in, output_pktstream* out, int degree, int beats, int tag, int out_id);
    void large_net(input_pktstream* in, output_pktstream* out, int span, int tag, int out_id);

public:
    WaGroupTile();
    void run(input_pktstream* __restrict in, output_pktstream* __restrict out);
    static void registerKernelClass() { REGISTER_FUNCTION(WaGroupTile::run); }
};

#endif // AIE_WA_GROUP_KERNEL_H
