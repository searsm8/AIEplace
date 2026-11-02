---
title: "Shared DDR ports in HLS: inferred bursts beat manual burst_maxi"
author: Searsm8
date: 2026-11-02
branch: pl_algo
---

## Decided
For iteration_update_CU's 7-port plan, each array gets a plain sequential loop per segment over a plain pointer, on its own channel= of a shared bundle. HLS infers the bursts. pl/synth/update_ports: RTL co-sim passes at 2.21 cycles per beat, HLS 1.825 ns against 2.5. Vivado not run yet; the CU is not changed.

## Tried and ruled out
Manual hls::burst_maxi: request and data in one pipeline reached 4.66 ns at best; with an in-flight count 6.39 ns and an RTL hang at transaction 0. x and y in one buffer on one channel hung the same way after passing C. One burst_maxi in two dataflow processes is rejected (XFORM 203-711).

## Watch out
C simulation passes all the hangs; only RTL co-sim shows them. A plain pointer read inside a loop over segments infers no burst and sets the rate for the whole dataflow region: put the sequential loop in its own function. Bundled burst_maxi arguments need distinct channel=. iteration_update_CU has no 512-bit bursts today.
