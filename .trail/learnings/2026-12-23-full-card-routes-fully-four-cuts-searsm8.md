---
title: "full_card routes fully: four cuts, 200 MHz, and what did not fix the last net"
author: Searsm8
date: 2026-12-23
branch: claude/cut-the-fat-423901
touches:
  - archive/python/AIEmath/fft_replace/run_fft.cpp
  - pl/synth/bin_density_banked/cosim/run_depths.sh
  - pl/synth/density_CU/route/group_near.py
  - pl/synth/density_CU/route/send.sh
  - pl/synth/density_CU/route/window_map.sh
  - pl/synth/efield_ddr_probe2/run_card.sh
  - pl/synth/full_card/build.sh
  - pl/synth/top/route/build.sh
  - pl/synth/top/route/send.sh
  - pl/synth/two_port_records/build.sh
---

## Decided
- full_card_12 is the first complete route: 834,438 of 834,438 nets, 200 MHz, setup +0.005 / hold 0.000 ns signoff, xclbin written. Cuts: update_CU 23 -> 8 bundles, density 4 -> 2 lanes, 250 -> 200 MHz, update HLS clock 250 not 400 MHz, PLACE_DIRECTIVE Default. These are now pl/synth/full_card/build.sh's defaults.
- Confirmed: 8+4+4+7 = 23 m_axi ports leaves no axi_ic_axi_noc_kernel0_* SmartConnect in dr.bd.tcl.
- Going 4 -> 2 density lanes saves 43.3 K LUT, 37.4 K FF, 108 DSP (Vivado OOC). It is the dearest cut to undo.
- Order for getting speed back: REPORT_45_cut_the_fat_20261222.md section 6 (clock first, lanes last).

## Tried and ruled out
- Routing from a reopened placed checkpoint (route_placed.tcl): the same .xo files and settings left one platform net (s_axi_ctrl_user awaddr) unrouted, while the in-flow v++ route finished. Cause unknown. Judge routability with the full build.
- Moving that net's crossing tile: another awaddr bit or tile failed instead (full_card_10 and _11).

## Watch out
- The slowest paths are 3-5 ns of wire and under 1 ns of logic; faster HLS schedules do not fix them.
- "CRITICAL WARNING [Vivado 12-4430] ... HDPR-5 ... board damage" comes from v++'s own _vpl_pre_place.tcl; the card-tested combined_card build has it too.
- build02 can run out of memory: the route stalled for hours at 373 of 376 GB. route_design saves nothing until it ends.
- An old copied Kerberos ticket expires even while krenew runs (it renews a private copy): copy the current login ticket at each launch.
