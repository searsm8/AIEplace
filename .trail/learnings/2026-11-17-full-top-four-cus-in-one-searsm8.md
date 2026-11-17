---
title: "Full top: four CUs in one kernel, field on host between two launches"
author: Searsm8
date: 2026-11-17
branch: claude/top-full-65b8c1
touches:
  - archive/python/AIEmath/fft_replace/run_fft.cpp
  - host/sw_flat/Makefile
  - host/sw_flat/device_loop.cpp
  - host/sw_flat/device_loop.hpp
  - host/sw_flat/device_main.cpp
  - host/sw_flat/placer/density.cpp
  - host/sw_flat/placer/placer.hpp
  - host/sw_flat/placer/setup.cpp
  - host/sw_flat/test/device_loop_check.cpp
  - host/sw_flat/test/device_loop_check.sh
---

## Decided
- Full top (pl/src/top.cpp, #45, 2026-11-17): 8 phases selected by `phase_mask` (STEP, HPWL x/y, DEPOSIT, GATHER x, COMBINE x, GATHER y, COMBINE y). Field on = two launches per iteration (PHASES_A, host field solve from the device's rho, PHASES_B). No struct kernel arguments (sw_emu cannot pass them); 24 bundles kept, density arrays ride bundles idle in their phases.
- The gather writes forces at their own slots (`density_force_slots`); segments read before the dataflow region because chunks may have only one reader inside it.
- lambda_0: golden sums |gx|+|gy| per slot, COMBINE per axis, so the host reads forces + merged WL gradient back once at initialization and calls `Placer::initialize_density_weight(forces)` (no golden change; per-axis lambda_0 is an open question for Mark).

## Tried and ruled out
- Nothing failed at model level: field-on top_check and device_loop were bit-exact first try on mgc_fft_a.

## Watch out
- sw_flat Makefile `DESIGNS` defaults to all 44 designs; new targets use `TOP_DESIGNS`. Pass DESIGNS= explicitly to check-device-loop.
- bin_density_CU.hpp's hls::stream shim collides with pl/test/tier1_stub.hpp: it now stands aside under PL_TIER1_STUB.
- In `wsl -e bash -c "..."` heredocs, backticks in comments get command-substituted; write files with the Write tool.
- The density Pblock script hard-codes HLS bank instance names for bin_density_CU_top; inside top() they change, so the top needs its own pblocks.tcl with names read from the RTL.
