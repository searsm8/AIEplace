---
title: "Moving hpwl_gradient_CU WA math to the AIE: design cut and whether it is still worth it"
author: Searsm8
date: 2026-11-20
branch: pl_algo
touches:
  - host/sw_flat/placer/placer.hpp
  - host/sw_flat/placer/wirelength.cpp
  - vck5000/bring_up/dct_fft_aie/src/host/host.cpp
  - host/sw_flat/schedule_trace.csv
---

## Decided
- Discussion only, nothing built. Best AIE cut is stages B+C math (exp terms, four sums, combiner). Fetch, position gather, bbox/HPWL and scatter-add stay in PL (random access into multi-MB arrays; AIE tile is 32 KB).
- The AIE side is a pin-stream coprocessor: PL sends x plus net max/min, AIE returns one float gradient per pin. A tile can hold a whole 96-pin net, which removes the PL beat-FIFO deadlock bound.
- Since R24n36 (288 DSP vs float 826) the DSP motivation is mostly gone. Remaining case: PL routing/timing slack (250 MHz closes by 1 ps, congestion 5) and a float, XPlace-faithful WA with no registered divergence.
- Cheapest next step needs no card: write the WA kernel in aiesimulator, replay recorded pin streams vs sw_flat float golden, get real tile/PLIO/exp cost.

## Tried and ruled out
- Speedup: not available. CU is bound by 1 beat/cycle and DDR record fetch (bigblue4 4.67 ms/axis vs 3.78 ms floor); the AIE cannot change that.
- Putting sums on PL and only per-pin math on AIE: doubles stream crossings and adds a round trip. Exp-only kernel is a probe, not a design.

## Watch out
- AIE on the card is unreliable (11-02): only the first frame after load is correct, xrt::graph refused on XRT 2.18. No bit-exact claim can be validated there until fixed.
- AIE1 has no cheap table gather, so the exp LUT cost is the unknown. Fixed-point R24 does not map to AIE1 integer multiplies, so an AIE path means float (third golden or reverting the R24n36 default).
- Plan said 16 PLIOs each way; my recount is 4-12 in, 4 out. PLIO count of the platform is unchecked. Tile count (~25) is a hand count.
