#ifndef SW_FLAT_WA_MOVER_MODEL_HPP
#define SW_FLAT_WA_MOVER_MODEL_HPP

// wa_mover_model -- full_card.xclbin's hpwl_gradient_aie_CU_top in g++, its AIE tiles stood in by their bit-exact model.
// The xclbin links the .xo that passed on the card alone, built from commit af43960, whose headers are older than this
// tree's. So the model is compiled from af43960's own files (Makefile: build/wa_mover_src), in one unit of its own
// (wa_mover_model.cpp), and a host mistake about that kernel's formats shows offline. Meow.

#include <cstdint>

namespace sw_flat::placer_pl {

// af43960's pinrec::ChunkDesc: this tree's nine words, then two that were dropped on another branch (0909ed1). The
// kernel ignores them, but they set its stride: this tree's array would be misread from the second chunk on. Meow.
struct WaMoverChunkDesc {
    int32_t record_beat_offset, num_beats, slot_beat_offset, num_slot_beats, first_private_slot, first_borrowed_slot,
            first_fixed_slot, macro_beat_offset, num_macro_beats, first_borrowed_block, num_borrowers;
};

// The kernel's arguments in order, one axis a launch (the AIE streams are inside). Meow.
void wa_mover_model(const void* chunks, const void* group_ends, int num_chunks, const void* records, const void* pos,
                    const void* macro_beats, const void* macro_offsets, const void* offset_table, int offset_table_size,
                    const void* exp_lut, int lut_size, void* grad, int offset_bits, float inv_gamma, float inv_lut_step,
                    void* hpwl_total_fixed);

} // namespace sw_flat::placer_pl

#endif
