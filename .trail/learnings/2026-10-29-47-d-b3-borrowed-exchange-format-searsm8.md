---
title: "#47 D: B3 borrowed-exchange format removed from pin_record and the packer"
author: Searsm8
date: 2026-10-29
branch: pl_algo
touches:
  - host/sw_flat/model/cycle_model.hpp
  - host/sw_flat/packer/beat_packer.hpp
  - pl/src/format/density_footprint.hpp
  - pl/src/format/pin_record.hpp
  - pl/src/modules/bin_density_CU.hpp
  - pl/synth/bin_density_CU/cosim/cosim.tcl
  - pl/synth/bin_density_CU/cosim/cosim_tb.cpp
  - pl/synth/bin_density_CU/cosim/cosim_top.cpp
  - pl/synth/bin_density_CU/cosim/run_depths.sh
  - pl/synth/bin_density_CU/synth_check.tcl
---

## Decided
- 2026-10-29: B3's device format is gone: BorrowedBlockDesc, BORROWED_BEAT_OP, BORROWED_OP_BANK_SHIFT, make_borrowed_entry, borrowed_entry_slot/bank; ChunkDesc first_borrowed_block/num_borrowers (no reader; 44 -> 36 B); the packer's BorrowedOps/borrowed_block_ops/block_ops/borrowed_ops_deliver and ChunkedDevice borrowed_blocks/borrowed_ops; check_chunked's B3 ring check and replay.
- Kept: BORROWED_BUFFER_ROWS (fused ring size), owner_slots_of, Chunk::borrowed_blocks (fusion, record_stream, cycle model).
- cycle_model TODAY layer kept as the baseline: b3_op_counts gives B3's list lengths in closed form (send = count + rows*BANKS/LANES; merge = count + last needed half-row + 1). It was held equal to the deleted generator on 20 blocks of 4 chunked designs, and chunk_model output is byte-identical.
## Tried and ruled out
- Waiting for iteration_update_CU C-synth to finish: combine_beats never finishes scheduling (the pre-existing COMBINE hang, REPORT_45). step_beats reaches II=1 at depth 207 regardless.
## Watch out
- Ring feasibility per block is now checked only in borrowed_fusion.hpp (fused_device_ops exits), not in check_chunked.
- The send/merge beat rules are now documented only in borrowed_fusion.hpp, whose comments still call them B3's.
