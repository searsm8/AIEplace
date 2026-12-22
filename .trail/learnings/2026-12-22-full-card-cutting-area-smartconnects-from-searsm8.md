---
title: "full_card: cutting area, SmartConnects from too many m_axi ports"
author: Searsm8
date: 2026-12-22
branch: claude/cut-the-fat-423901
touches:
  - archive/python/AIEmath/fft_replace/run_fft.cpp
  - pl/synth/bin_density_banked/cosim/run_depths.sh
  - pl/synth/density_CU/route/group_near.py
  - pl/synth/density_CU/route/send.sh
  - pl/synth/density_CU/route/window_map.sh
  - pl/synth/efield_ddr_probe2/run_card.sh
  - pl/synth/top/route/build.sh
  - pl/synth/top/route/send.sh
  - pl/synth/two_port_records/build.sh
  - vck5000/aie/scripts/browse_aie.sh
---

## Decided
- full_card's hidden fat is 15 SmartConnects v++ adds because the four kernels have 38 m_axi ports and the VCK5000 NoC has 23 kernel slots: 18.3 K slices, 135 K FF on full_card_10. Cut 1 (fd9d801) takes update_CU from 23 bundles to 8 with `channel=`, so 8+4+4+7 = 23 ports. That the SmartConnects are gone is NOT confirmed yet: check for `axi_ic_axi_noc_kernel0_*` in full_card_11's dr.bd.tcl.
- Cut 2 (c8411bf): density 4 lanes -> 2. Deposit takes 8 cycles a beat, gather is unchanged. Both cuts are bit-exact and pass RTL co-sim.
- 8 bundles cost +0.8 % cycles in co-sim (14,216 vs 14,105) on ideal memory; DDR may cost more.
- Area table, ranked cuts and diagrams: REPORT_45_cut_the_fat_20261222.md.

## Tried and ruled out
- Pricing PL_UPDATE_BEAT_II=4 with the iteration_update_CU co-sim: II 2 and II 4 take the same cycles, the vectors are too short.

## Watch out
- HLS bursts an array only if it is as wide as its bundle's bus: movable (16 b) and fused_ops (64 b) need their own bundles.
- "PASS: iteration_update_CU co-sim" in the log is also printed by C simulation. Only "[COSIM 212-1000] C/RTL co-simulation finished: PASS" means the RTL passed.
- Changing PRODUCERS / GATHER_LANES can break the co-sim benches: the deposit bench indexed producer 3, the gather bench demanded conflicts two lanes cannot cause.
- Kernel utilization reports do not list the SmartConnects; count placed cells by hierarchy (axi_ic_*).
