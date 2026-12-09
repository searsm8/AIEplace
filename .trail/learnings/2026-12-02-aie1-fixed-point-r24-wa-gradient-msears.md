---
title: "AIE1: fixed-point (R24) WA gradient is not faster than float on the tile"
author: Msears
date: 2026-12-02
touches:
  - aie/wa_group/test/micro_fixed.cpp
---

## Decided
- Keep the AIE WA tile in float. Compile-only probe aie/wa_group/test/micro_fixed.cpp (GRAPH=micro_fixed_graph.cpp test/micro_pipe.sh); loop bundles per pin-vector vs the float kernel: exp+sums pass 236 (two per-side loops of 118) vs float 126; gradient pass 46 vs 34; per-group reciprocal 295-399 vs 127.
## Tried and ruled out
- R24's int32 recipe on the AIE1 vector unit, one loop for both sides: 160 bundles, unpipelined, register spills. Split per side: 118 each.
- Seed-table reciprocal (per-lane scalar gather): 399 a group. Linear seed + 3 Newton steps: 295 a group, unpipelined.
## Watch out
- AIE1 int32 x int32 is still 8 lanes (no width win over fp32), and every multiply goes through an acc80 plus UPS/SRS moves: shifts are accumulator conversions, not free.
- Both the float and the int pass are latency chains (store offsets -> scalar offset loads -> table loads -> multiply), mostly NOP slots: the lever is overlapping independent pin-vectors, not the number format.
