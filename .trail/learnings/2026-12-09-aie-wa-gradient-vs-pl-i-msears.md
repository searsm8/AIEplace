---
title: "AIE WA gradient vs PL: I/O-bound, parity is the ceiling"
author: Msears
date: 2026-12-09
touches:
  - aie/wa_group/test/call_cycles.py
---

## Decided
- The AIE WA gradient (hpwl_gradient_aie_CU + wa_group) is I/O-bound, not compute-bound: in the cycle model (make -C host/sw_flat aie-pump-sim) tiles are 46 % busy on bigblue4, compute x2 moves the beat loop +0.6 %, 56 tiles do as well as 112. The answer path (one tile at a time per PLIO pktmerge, core-driven writeincr) sets the time.
- Ceiling: parity with the PL (~4.3 ms bigblue4 vs 4.26) with 8 PLIO pairs, rows depth 64, two records ports. Never better: both share the 16-lane URAM gather/scatter. 4 PLIO pairs cap at 1.30 c/beat (20.6 out words a beat).
- Tile cost per packet comes from aiesim --profile per-call cycles joined to input.dat packets (aie/wa_group/test/call_cycles.py); fit small = 196 + 3.41/word + 194/pv + 149/group, large = 399 + 410/span.
## Tried and ruled out
- More tiles, AIE-ML-style faster exp/reciprocal, per-net vs per-pin split: none is on the critical path.
- A +-20 % match of model to card at aiesim I/O rate: it explains 45 %. A tile I/O rate of 5.4 AIE cycles/word (not aiesim 2.0) reproduces the card; the cause of that 2.7x is unknown (AIE clock, PLIO width/clock at link, 28-way packet switching, hw stream stalls).
## Watch out
- aiesim input.dat puts TLAST BEFORE a packet's last beat line.
- aiesim output beats 6.4 ns apart = the tile writes ~2 AIE cycles a word, not 1.
- configure_tiles re-sends the constant exp LUT to all 112 tiles every call (~0.1 ms fixed per launch); sw_flat builds the LUT once in setup.cpp.
- Merging the AIE branch into pl_algo: load_pos_zero_grad moved to slot_passes.hpp (DATAFLOW with an internal FIFO: unbound the threaded stub around it), the AIE stub needs read_nb and burst_maxi, hpwl_gradient_CU takes the records twice.
- A worktree has no benchmark data: symlink host/benchmarks/{ispd2005,ispd2015,ispd2019,mms} from the main checkout (mms is not gitignored).
