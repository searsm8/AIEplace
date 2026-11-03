---
title: "iteration_update_CU RTL co-sim: ring race fixed, COMBINE norms open"
author: Searsm8
date: 2026-11-03
branch: pl_algo
---

## Decided
iteration_update_CU is dataflow in both calls: segment_source, one reader per array, merge -> combine, step -> send. All sequential reads and writes burst; next_grad reads and next_probe writes stay single-beat when chunked.
send_beats has no DEPENDENCE on ring_BRAM: a BEAT op can read the row the op before it wrote. Removing it kept II=1.
pl/synth/iteration_update_CU/cosim/ is the first RTL co-sim of this CU, with a real 4-chunk fixture.

## Tried and ruled out
For COMBINE's wrong grad and gwl norms in RTL: a counted loop instead of a break, a non-in-place lane_tree, and the sums in their own process. The device numbers stayed identical to the last digit each time. Dropped, doubled or swapped beats and partials do not reproduce them.

## Watch out
Tier 1 and check-iteration-update cannot see these: both ran bit-exact while RTL was wrong. COMBINE grad and gwl norms are still wrong in RTL, and every term matches C on every lane, so test SlotReducer alone next. merge_beats keeps inter false on the ring and passes on one fixture only.
