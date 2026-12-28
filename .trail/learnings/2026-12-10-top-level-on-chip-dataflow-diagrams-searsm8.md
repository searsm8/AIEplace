---
title: "Top-level on-chip dataflow diagrams (A flow, B floorplan, C animated)"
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
- Diagrams live in .claude/2_ARTIFACTS/diagrams/ (untracked): EXPLAINER_chip_dataflow_{A_flow,B_floorplan}_20261210.svg and C_animated_20261210.html.
- C is generated: build_animated.py inlines B's SVG and traj_full.js into animated_template.html. Edit B (keep its blk-*/e-* ids) and rerun; never hand-edit C.
- B/C draw the target v1 design: WA gradient on AIE (Mark 12-10), field solve on device (efield_CU + AIE FFT), gather/combine/step on PL, host does gamma/lambda + convergence from a few scalars.
- Animation data is real: sw_only regress run mgc_pci_bridge32_b (vck5000/test/regress/work/.../iterations.dat), 701 iterations; overflow < 0.07 at 672, +30 confirming iterations.

## Tried and ruled out
- Browser pane navigate rejects file:// and UNC paths; use a ./ relative path. SendUserFile also rejects UNC paths.

## Watch out
- Today's full top still solves the field on the host between two launches, and no full loop has run on the card; the diagrams show the plan, not the current build.
- Animation timing is illustrative, not measured stage times.
