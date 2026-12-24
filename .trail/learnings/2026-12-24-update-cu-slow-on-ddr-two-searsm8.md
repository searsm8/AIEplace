---
title: "update_CU slow on DDR: two single-beat streams at 4 requests in flight"
author: Searsm8
date: 2026-12-24
branch: claude/full-card-host-907182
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
On the card, STEP costs 7.7 cycles per next_probe write and COMBINE 7.9 per next_grad read (200 MHz). Both accesses sit in a conditional branch, so HLS does not burst them, and placer_hls_pre.tcl allows only 4 requests in flight. Fix proposed, not built: private and filler beats in plain loops that burst, or 16 in flight on gmem3 and gmem4.

## Tried and ruled out
The borrowed-copy exchange ops as the cause: a fit by ops is off by 9 percent, by single-beat writes 0.7 percent. DDR contention between kernels: STEP and COMBINE run alone.

## Watch out
RTL co-sim has near-ideal memory and does not show this (14,105 vs 14,216 cycles). Check csynth.rpt's "Inferred Bursts and Widening Missed" before lowering the outstanding count. A 2-lane density gather takes 8 cycles a beat, twice the 4-lane one.
