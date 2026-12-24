---
title: "full_card on the VCK5000: first run matches, 97 ms an iteration"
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
full_card_12 runs bit-exact vs sw_flat on the card (fft_a, adaptec1, 10 iterations). bigblue4 takes 97.4 ms an iteration at 200 MHz, grid 1024, against 60.7-68.6 estimated.

## Tried and ruled out
DDR contention between kernels as the cause of the miss: STEP, the gathers and COMBINE run alone and still take 1.7-2.7x their estimates. The gradient, deposit and field match theirs.

## Watch out
vck can come up with no XRT driver (0 devices) when a Coyote user was on it; the daily 06:57 reboot restored it. xbutil exits 0 even when it finds no device, so test /sys/bus/pci/devices/<bdf>/driver instead. The gradient time printed by the check program includes golden readbacks; use the timing run.
