// wa_mover_model.cpp -- wa_mover_model.hpp. Compiled against build/wa_mover_src (af43960), never this tree's pl/. The
// renames keep its older structs and inline functions apart from this tree's in one binary. Meow.

#include "wa_mover_model.hpp"

#define pinrec  pinrec_af43960
#define plalgo  plalgo_af43960
#define wagroup wagroup_af43960
#define hls     hls_af43960

#include "aie_tier1_stub.hpp"   // threaded hls::stream, BEFORE the modules
#include "hpwl_gradient_aie_CU_top.cpp"
#include "wa_aie_model.hpp"

#include <cstddef>

namespace sw_flat::placer_pl {

static_assert(sizeof(WaMoverChunkDesc) == sizeof(pinrec::ChunkDesc) &&
              offsetof(WaMoverChunkDesc, first_fixed_slot) == offsetof(pinrec::ChunkDesc, first_fixed_slot) &&
              offsetof(WaMoverChunkDesc, num_macro_beats) == offsetof(pinrec::ChunkDesc, num_macro_beats), "af43960's ChunkDesc");

namespace { template <class T> const T* in(const void* data) { return static_cast<const T*>(data); } }

void wa_mover_model(const void* chunks, const void* group_ends, int num_chunks, const void* records, const void* pos,
                    const void* macro_beats, const void* macro_offsets, const void* offset_table, int offset_table_size,
                    const void* exp_lut, int lut_size, void* grad, int offset_bits, float inv_gamma, float inv_lut_step,
                    void* hpwl_total_fixed)
{
    static hls::stream<plalgo::PlioBeat> to_aie[plalgo::AIE_PLIOS], from_aie[plalgo::AIE_PLIOS];
    std::atomic<bool> stop(false);
    waaie::AieStats stats;
    std::thread tiles([&] { waaie::aie_model(to_aie, from_aie, stop, 1, stats); });
    hpwl_gradient_aie_CU_top(in<pinrec::ChunkDesc>(chunks), in<int32_t>(group_ends), num_chunks, in<pinrec::RecordBeat>(records),
                             in<pinrec::SlotBeat>(pos), in<pinrec::MacroBeat>(macro_beats), in<pinrec::SlotBeat>(macro_offsets),
                             in<float>(offset_table), offset_table_size, in<float>(exp_lut), lut_size,
                             static_cast<pinrec::SlotBeat*>(grad), offset_bits, inv_gamma, inv_lut_step,
                             static_cast<int64_t*>(hpwl_total_fixed),
                             to_aie[0], to_aie[1], to_aie[2], to_aie[3], from_aie[0], from_aie[1], from_aie[2], from_aie[3]);
    stop = true;
    tiles.join();
}

} // namespace sw_flat::placer_pl
