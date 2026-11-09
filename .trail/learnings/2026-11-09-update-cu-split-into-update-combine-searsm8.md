---
title: update CU split into update_combine_CU and update_step_CU; frp routed result
author: Searsm8
date: 2026-11-09
branch: pl_algo
touches:
  - host/sw_flat/placer/placer.hpp
  - host/sw_flat/placer/wirelength.cpp
  - vck5000/bring_up/dct_fft_aie/src/host/host.cpp
  - host/sw_flat/schedule_trace.csv
---

## Decided
- iteration_update_CU is split (ece777a) into update_combine_CU.hpp and update_step_CU.hpp, shared code in iteration_update/update_streams.hpp. Each owns its own ring_BRAM; top.cpp calls both directly. iteration_update_CU.hpp is now only a mode dispatcher kept for the harnesses (iteration_update_CU_test, iteration_update_check, standalone synth/cosim top).
- The only hardware the two modes shared was the ring; their DATAFLOW stages were already separate instances, and m_axi adapters are top-level bundles shared either way. Top C-synth A/B 3fabc66 -> ece777a: Multiplexer LUT 14,466 -> 1,666, BRAM_18K memory 256 -> 512 (+128 tiles), DSP unchanged.

## Tried and ruled out
- style=frp on step_beats, update CU routed alone at 250 MHz: congestion level 5 -> 6, endpoints within 0.1 ns 22 -> 1,116. No help. The big near-critical source stays gmem1 dout_vld (merge_beats), which frp cannot touch (HLS refuses frp with m_axi reads in the loop).
- Congestion directives (AltSpreadLogic_high / AggressiveExplore / AlternateCLBRouting) on the CU alone: no help either.

## Watch out
- Splitting into separate Vitis kernels (not functions inside top) would need a host launch per kernel or k2k stream tokens; keep both CUs as functions in the one top kernel.
- Endpoint counts within 0.1 ns inflate when a run lands at exactly 0 slack; compare congestion levels too.
- In Bash-tool heredocs wrapped in wsl -e bash -c "...", backticks run on Windows bash: write markdown with backticks from a script file, never inline.
