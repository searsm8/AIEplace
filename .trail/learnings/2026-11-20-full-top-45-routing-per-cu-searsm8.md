---
title: "Full top (#45) routing: per-CU Pblocks made it unroutable"
author: Searsm8
date: 2026-11-20
branch: claude/top-full-65b8c1
touches:
  - archive/python/AIEmath/fft_replace/run_fft.cpp
  - pl/synth/bin_density_banked/cosim/run_depths.sh
  - vck5000/aie/scripts/browse_aie.sh
  - vck5000/bring_up/add1_pl/run_hw.sh
  - vck5000/bring_up/fft_pl/run_hw.sh
  - vck5000/bring_up/field_solve_pl/run_hw.sh
  - vck5000/bring_up/hpwl_pl/run_hw.sh
  - vck5000/bring_up/hpwl_pl/run_hw_profile.sh
  - vck5000/bring_up/iteration_pl/run_hw.sh
  - vck5000/pl/hls_loops.sh
---

## Decided
- Best routed full top is ft_pb (density-bank URAM Pblocks only): WNS -0.551 at 250 MHz, Fmax ~220 MHz. Paths are ~91 % wire; every CU fails by the same amount.
## Tried and ruled out
- Lower clock (230 MHz) and place AltSpreadLogic_high: no Fmax gain (207.8 / 218.2 MHz).
- Per-CU Pblocks (pl/synth/top/pblocks_cu.tcl, PBLOCKS=cu) with the m_axi adapters, control and top-level logic left floating: CUs became compact but route_design refused (Route 35-3, global congestion 6). The floating logic sat between the CUs and filled combine's BRAM sites.
## Watch out
- A Pblock containing a whole HLS URAM wrapper fails HDPR-18 (the wrapper has LUTs too): add only PRIMITIVE_TYPE =~ BLOCKRAM.URAM.* cells. pblock_check.tcl runs HDPR-18 before a link.
- send.sh takes the kernel clock in Hz, not MHz.
- Next to try: pin each m_axi adapter in the Pblock of the CU it serves; HANDOFF_45_full_top 4.6 ranks the remedies.
