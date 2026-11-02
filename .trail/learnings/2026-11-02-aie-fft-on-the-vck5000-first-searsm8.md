---
title: "AIE FFT on the VCK5000: first frame exact, then drifts"
author: Searsm8
date: 2026-11-02
branch: pl_algo
---

## Decided
Nothing fixed. dct_fft_aie loads on both VCK5000s. FFT_FREE_RUN=1 skips xrt::graph, because XRT 2.18 on vck throws open_graph_handle: Operation not supported even through hw_context. The graph then starts by itself at load.

## Tried and ruled out
Not one bad card (c1 and e1 identical). Not the PL input and not a beat shift: inverse DCT recovers no input row. aiesimulator does not reproduce it: ~1e-7 on 8 frames, 1 lane and lane 0 of 8. The September hw_context note in history.md does not hold on this XRT.

## Watch out
Reprogram before every run (xbutil program with add1_pl, then the FFT xclbin): the error follows frames since load, so a second run has frame 0 wrong as well. Only batch 0 after a load is exact; a later-frame twiddle fit drifts steadily while k=0 and k=512 stay correct. The missing graph.init/run is a suspect, not a finding. One pass is 2.76 ms wall clock on the card against 0.6 ms FFT-only in simulation.
