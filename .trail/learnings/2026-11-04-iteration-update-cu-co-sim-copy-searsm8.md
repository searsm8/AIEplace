---
title: "iteration_update_CU: co-sim copy-back hid a wrong COMBINE; merge ring pragma removed"
author: Searsm8
date: 2026-11-04
branch: pl_algo
---

## Decided
merge_beats has no DEPENDENCE on ring_BRAM, like send_beats: with it, 166 of 801 beats merged wrong in RTL. Without it, still II=1, same resources. The CU now passes RTL co-sim bit for bit in both calls (pl/synth/iteration_update_CU/cosim/).

## Tried and ruled out
SlotReducer is not the cause of COMBINE's wrong grad/gwl norms: alone it passes RTL on the recorded terms, with stalls, 5 segments and a 139-deep pipeline (pl/synth/iteration_update_CU/reduce_cosim/). Computing totals in the loop or in a separate process changed nothing.

## Watch out
Vitis co-sim copies every m_axi buffer back after each call, so a later call overwrites an earlier call's RTL output with the C value. With COMBINE then STEP, STEP hid 166 wrong combined beats for 3 days. Check each call's outputs right after that call. The 2026-11-03 learning's "every term matches C" and "merge_beats passes" rested on this artifact.
