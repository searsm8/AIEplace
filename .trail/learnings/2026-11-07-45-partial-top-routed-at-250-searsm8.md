---
title: "#45 partial top routed at 250 MHz: congestion, shared ring_BRAM"
author: Searsm8
date: 2026-11-07
branch: pl_algo
touches:
  - pl/src/top.cpp
  - pl/synth/top/no_bufg.tcl
---

## Decided
- The partial top (hpwl_gradient_CU + iteration_update_CU, pl/src/top.cpp) was linked for hw at 250 MHz with pl/synth/top/no_bufg.tcl (instance top_1) and without noc_qos.tcl (keyed to hpwl_gradient_CU_top's bundles). Script: .claude/2_ARTIFACTS/scratch_45/link_top_20261106.sh, ~7 h on the build server.
- Result 2026-11-07: WNS -0.561 ns, 35 K failing endpoints, at only 35 % LUT: congestion-limited (router level 6/7), not area-limited.

## Watch out
- Vivado OOC synth said 3.203 ns (312 MHz) for the same sources; post-synth CP does not predict routed closure for this design.
- ring_BRAM lands at the top instance (top_1/inst/ring_BRAM_*), outside both combine_pass and step_pass, so its ports mux the two passes; it is the largest single update-CU failure group (~4 K endpoints).
- An m_axi write buffer's full_n fans out to every LUTRAM write enable of step_pass's table_BRAM_die_* (~2.5 K endpoints).
- iteration_update_CU has never been routed alone, so its failures in the top cannot yet be split into CU vs integration.
- Classify with build:~/timing_tools (classify_paths.tcl + group_paths.py) on _x/link/vivado/vpl/prj/prj.runs/impl_1/top_wrapper_routed.dcp; needs --save-temps and skipTimingCheckAndFrequencyScaling=1 at link.
