---
title: "Milestone merge done: how to run the sw_flat gates offline"
author: Searsm8
date: 2026-12-28
branch: pl_algo
touches:
  - ".manuscript/density_math"
  - geert_a36dce8/EXTRACTED_FROM
  - geert_a36dce8/vck5000/aie/src/v2/makeflags.mk
  - geert_a36dce8/vck5000/aie/src/v2/src/DensityGraph.h
  - geert_a36dce8/vck5000/aie/src/v2/src/TopGraph.cpp
  - geert_a36dce8/vck5000/aie/src/v2/src/TopGraph.h
  - geert_a36dce8/vck5000/pl/src/v4_density_accelerator_96lanes/generate_link_cfg.py
  - geert_a36dce8/vck5000/pl/src/v4_density_accelerator_96lanes/include/gen_omega.py
  - geert_a36dce8/vck5000/pl/src/v4_density_accelerator_96lanes/include/gen_twiddle.py
  - geert_a36dce8/vck5000/pl/src/v4_density_accelerator_96lanes/include/include.h
---

## Decided
2026-12-28, Mark's go: full-card-host, aie-vs-pl-grad and iteration-animation merged into pl_algo with merge commits, tagged vck5000-full-iteration, pushed. main is untouched until Mark has talked to Geert. The U55C and V80 branches stay separate.

## Tried and ruled out
`make check-placer-pl` and `make check-device-loop` with no arguments fail with "no ...xclbin": they default to BACKEND=xrt and sw_emu. Not a regression.

## Watch out
- Offline: add BACKEND=model DESIGNS='ispd2015/mgc_fft_a ispd2005/adaptec1 ispd2005/bigblue4'. DESIGNS otherwise defaults to all 44.
- With three lanes in parallel on 8 cores: placer-pl took ~20 min and aie-gradient ~23 min; the others took under 5 min each.
- full_card pins its gradient sources at af43960 (4x28, one records port). The merged pump takes records_b as arg 4, so move host and xclbin together.
