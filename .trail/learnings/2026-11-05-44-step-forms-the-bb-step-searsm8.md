---
title: "#44: STEP forms the BB step on the device; sw_flat schedule before COMBINE"
author: Searsm8
date: 2026-11-05
branch: pl_algo
touches:
  - pl/src/modules/iteration_update/bb_step.hpp
---

## Decided
- #44 (2026-11-05): iteration_update_CU's STEP forms the BB step itself (`UpdateScalars.step_from_norms`) from one 8-word norms buffer: COMBINE writes [0,4), STEP writes [4,8), with [7] = the step taken. Both sides call `plalgo::bb_step_length` (pl/src/modules/iteration_update/bb_step.hpp). HLS fsqrt/fdiv matched g++ bit for bit in RTL co-sim. Cost +1 DSP, +0.5 K LUT.
- sw_flat's iteration_update runs record/schedule/stop BEFORE merge/combine (the device host's order); check-placer stays bit-identical to sw_only.

## Tried and ruled out
- A plain reorder of schedule before combine: `electrostatic_force` read the live `density_weight`, so combine would get the NEW lambda. Fixed by `combine_gradients(force_lambda)` with lambda captured before update_schedule (what the device's force gather sees).

## Watch out
- schedule_trace's stop_reason column is the value BEFORE the stop test (sw_only's order); dump_schedule_trace takes it as an argument now.
- Tier-1 STEP mutants must get the seeded norms too: with step_from_norms and NaN norms every position is NaN and a mutant "differs" for the wrong reason.
- Co-sim copies m_axi buffers back after each call, so a single TB norms array persists across COMBINE then STEP like DDR does.
