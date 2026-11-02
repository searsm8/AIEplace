---
title: "AIE offload of the gradient: area lever, not a time lever"
author: Searsm8
date: 2026-11-02
branch: pl_algo
touches:
  - pl/src/modules/bin_density_CU.hpp
  - pl/test/tier1_stub.hpp
  - host/sw_flat/schedule_trace.csv
  - host/sw_flat/test/ddr_bandwidth_xrt.cpp
  - pl/synth/bin_density_producer/impl_prj_div0/hls.app
  - pl/synth/bin_density_producer/impl_prj_div0/kernel.xml
  - pl/synth/bin_density_producer/impl_prj_div0/sol1/.autopilot/.automg_exit
  - pl/synth/bin_density_producer/impl_prj_div0/sol1/.autopilot/.autopilot_exit
  - pl/synth/bin_density_producer/impl_prj_div0/sol1/.autopilot/db/.message_impl.xml
  - pl/synth/bin_density_producer/impl_prj_div0/sol1/.autopilot/db/.message_syn.xml
---

## Decided
Nothing decided yet; this is analysis for Mark (2026-11-02). Recommendation: AIE offload is justified by the DSP limit (3 CUs 1,923 of 1,968 DSP, before force gather and field-solve pre/post), not by iteration time. Candidate order: DCT pre/post + spectral scaling, force-gather arithmetic, update math, WA gradient last. The first reverses the CLAUDE.md rule that the AIE does only the FFT, so it needs Mark's call.

## Tried and ruled out
No AIE measurement was run. Moving the WA math to AIE is not expected to shorten the iteration: the cycle report shows the compute pipeline never stalls, time is 81% beat count, and the PL keeps record reads, URAM lookups and the gradient merge.

## Watch out
The scatter + gather dominance on bigblue4 is an XPlace GPU result, largely cache misses; do not apply it to the VCK. On the VCK the gradient is the largest piece (9.3 ms both axes, measured). Update moves about 630 MB per iteration vs about 120 MB for the gradient, so DDR alone gives a floor near 10 ms at peak (my arithmetic, sustained rate unmeasured). Full AIE utilization looks unreachable: DDR supplies roughly one float per 20 tile-cycles across 400 tiles. The ~25-tile gradient figure is a hand count, not a simulation.
