---
title: How the PL combines WA gradient and density force (COMBINE walkthrough)
author: Searsm8
date: 2026-12-10
branch: pl_algo
touches:
  - ".manuscript/density_math"
  - aie/wa_group/Makefile
  - aie/wa_group/env.sh
  - aie/wa_group/remote_aiesim.sh
  - aie/wa_group/src/graph.cpp
  - aie/wa_group/src/wa_group_format.hpp
  - aie/wa_group/src/wa_group_kernel.cpp
  - aie/wa_group/src/wa_group_kernel.h
  - aie/wa_group/src/wa_group_model.hpp
  - aie/wa_group/test/compare_streams.py
---

## Decided
- No grid-level combine: the field becomes a per-slot force first. density_force_CU (GATHER phase) bakes lambda*weight into force_{x,y}; update_combine_CU then does per lane g = wl - force (non-movable lanes keep wl).
- combine_pass DATAFLOW: segment_source + readers -> merge_read_stage -> merge_stage (borrowed partial WA gradients merged into owner lanes via ring_BRAM) -> combine_stage (subtract + 3 norms) -> write_axis_owned_beats.
- Launch B order in pl/src/top.cpp: GATHER_X, COMBINE_X, GATHER_Y, COMBINE_Y; host field solve sits between launch A and B.

## Tried and ruled out
- Nothing tried; this was a read-only explanation.

## Watch out
- combined_* and next_grad_* are the SAME DDR buffer (in-place rewrite of owned rows).
- Preconditioner is NOT applied in COMBINE; inv_precond is only used in the Lipschitz norm. STEP applies it: probe - step*ipw*g.
- Gather->combine still goes through DDR force_x/force_y in top.cpp, despite the per-axis split being meant for streaming. update_combine_CU.hpp's header line "density force is an input until a force gather produces it" is stale wording.
