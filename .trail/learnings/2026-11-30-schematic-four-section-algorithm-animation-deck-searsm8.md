---
title: Schematic four-section algorithm animation (deck_viz/schematic_flow.py)
author: Searsm8
date: 2026-11-30
branch: pl_algo
touches:
  - host/sw_flat/placer/placer.hpp
  - host/sw_flat/placer/wirelength.cpp
  - vck5000/bring_up/dct_fft_aie/src/host/host.cpp
  - aie/wa_group/Makefile
  - aie/wa_group/env.sh
  - aie/wa_group/remote_aiesim.sh
  - aie/wa_group/src/graph.cpp
  - aie/wa_group/src/wa_group_format.hpp
  - aie/wa_group/src/wa_group_kernel.cpp
  - aie/wa_group/src/wa_group_kernel.h
---

## Decided
- schematic_flow.py <1..4> renders overview / HPWL / density / update sections (26/28/28/24 s) from pl/src/modules block structure; only the section-1 thumbnail is real adaptec1 data. Outputs algorithm_schematic_N.mp4 in .claude/2_ARTIFACTS/deck_viz/.
- XPlace bigblue4 refs (benchmarks.py): GP masked 7.232e8, GP final 7.257e8 (ovfl 0.1126), LG 7.482e8, DP 7.426e8; our run 7.388e8 masked / 7.416e8 exact (~+2%).

## Tried and ruled out
- matplotlib mathtext has no \tfrac; and sed with \f in a replacement writes a formfeed. Patch files with a python script instead.

## Watch out
- Schematic shows HPWL and density as parallel branches; on the card top.cpp runs them as separate launches. Describe it as data-independent, not simultaneous hardware.
