---
title: "density_CU lower-left congestion is not gather width (#45)"
author: Msears
date: 2026-12-19
---

## Decided
- Gather cut to 2 lanes (f1fde35, Mark-authorized 2026-12-19); deposit keeps 4 producers. A 4x4 window reads each bank of the 8x8 at most once, so a pair of cells never exceeds a URAM's 2 ports: no conflict logic needed.
## Tried and ruled out
- Expecting the 2-lane gather to clear density's lower-left level-6 window (PSS X0Y17..X34Y158): full_card_9 freed 36.5 K FF / 23.4 K LUT but the 3 level-6 windows stayed, now led by density_region and the bank_column drain. Next lever is packing/drain, not gather width.
## Watch out
- cosim_dir_send.sh's dir argument is relative to pl/ (synth/density_CU/squeeze/cosim), and a wrong dir fails only as 'Could not read script'.
- Grid-64 co-sim latency (7169 cycles) is identical for 4 and 2 lanes; it cannot measure the gather slowdown.
