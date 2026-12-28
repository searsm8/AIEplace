---
title: "full_card host: old gradient mover, first-step rounding, fft_a at grid 1024"
author: Searsm8
date: 2026-12-23
branch: claude/full-card-host-907182
touches:
  - archive/python/AIEmath/fft_replace/run_fft.cpp
  - host/sw_flat/placer_pl_main.cpp
  - pl/synth/bin_density_banked/cosim/run_depths.sh
  - pl/synth/density_CU/route/group_near.py
  - pl/synth/density_CU/route/send.sh
  - pl/synth/density_CU/route/window_map.sh
  - pl/synth/efield_ddr_probe2/run_card.sh
  - pl/synth/full_card/run_card.sh
  - pl/synth/top/route/build.sh
  - pl/synth/top/route/send.sh
---

## Decided
- full_card.xclbin's gradient kernel is commit af43960: 11-word ChunkDesc, one axis a launch. The host (-DFULL_CARD) uploads its own chunk table; `slot_capacity` cuts a small design into chunks so cheap tests cover it.
- Smoke = lockstep: the g++ models run the loop, the device's buffers are overwritten before each launch and compared after it.
## Tried and ruled out
- Comparing HPWL drift from iteration 0: the first BB step divides by a tiny gradient change, so 1e-7 gradient rounding gives 2e-4 HPWL on mgc_fft_a. Share the two initialization gradients, then 2.4e-7.
- mgc_fft_a as a convergence test at grid 1024: sw_flat itself hits the divergence guard (823). Use adaptec1 (713).
## Watch out
- STEP writes stale ring values in EMPTY slots of borrowed rows: do not compare them.
- The deposit drains rho in 32x32 tiles since 61f83ed: read it with fieldtile::from_tiles.
- `timeout make` does not stop xargs children, and sw_flat's Makefile DESIGNS defaults to all 44.
