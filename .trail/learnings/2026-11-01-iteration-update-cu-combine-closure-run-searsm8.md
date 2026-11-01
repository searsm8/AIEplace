---
title: "iteration_update_CU COMBINE closure: run-time indices, two arguments on one buffer, DSP budget"
author: Searsm8
date: 2026-11-01
branch: pl_algo
touches:
  - host/sw_flat/test/iteration_update_check.cpp
  - pl/src/modules/bin_density_CU.hpp
  - pl/src/modules/iteration_update/borrowed_exchange.hpp
  - pl/src/modules/iteration_update_CU.hpp
  - pl/synth/iteration_update_CU/iteration_update_CU_top.cpp
  - pl/test/iteration_update_CU_test.cpp
  - pl/test/tier1_stub.hpp
  - host/sw_flat/schedule_trace.csv
  - pl/synth/bin_density_producer/impl_prj_div0/hls.app
  - pl/synth/bin_density_producer/impl_prj_div0/kernel.xml
---

## Decided
- UPDATE_COMBINE is two DATAFLOW stages, merge_stage -> combine_stage. The write goes through combined_x/y, kernel arguments the host points at next_grad's buffers: two arguments on one buffer pass HLS's dataflow check.
- Merge op steps use static loops over borrower, bank and lane, not run-time indices.

## Tried and ruled out
- Splitting COMBINE into stages alone: merge_beats stalled in the scheduler just as combine_beats had, so the float math was never the problem.
- Run-time-indexed writes into completely partitioned register arrays (addend_REG[s][axis][lane] from 4 entries): the scheduler did not finish in 75 min. The static form schedules in about 5 min at II=1.

## Watch out
- This overturns the 2026-10-29 note "not stream processes: HLS rejects it" for merge.
- The three CUs sum to 2,379 of 1,968 DSP (826 + 689 + 864), before the field solve and force gather. COMBINE and STEP share no float units though they never run together.
- Synthesize a stuck mode alone (combine_top.cpp): the loop that hangs shows up in minutes.
