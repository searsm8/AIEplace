---
title: "iteration_update_CU congestion: where the stalls really come from"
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
- Read the partial top's failing paths (build:~/timing_tools/top4440.csv) by source cell before choosing a fix. The 2026-11-09 re-read changed three proposed fixes; see .claude/1_REVIEW/reports/EXPLAINER_45_update_cu_congestion_20261109.md.
- Directives-only A/B of iteration_update_CU alone: same .xo (copied from update_link_4440bf9), only place AltSpreadLogic_high, phys_opt AggressiveExplore, route AlternateCLBRouting. Run: build:/pub/scratch/msears/update_link_4440bf9_cong. Script: .claude/2_ARTIFACTS/scratch_45/link_update_cu_cong_20261109.sh.

## Tried and ruled out
- "dout_vld comes from the 6-9 FIFO beat loops": no. 7,032 endpoints are gmem1 (fused_ops) read-data valid into merge_beats (II=1, about 105 stages). combine_beats, which reads 7 FIFOs, has only 53 failing endpoints.
- "Burst then replicate fixes STEP's die table": no. table_BRAM is single-port LUTRAM (RAMS64), so load_table and step_beats share its address port. Its sources are step_beats' output full_n (new_probes FIFO + gmem12 next_node_y write buffer, 2,024) and load_table's pipeline registers. Try BIND_STORAGE ram_s2p impl=lutram.

## Watch out
- On Versal (Vivado 2022.2), Congestion_SpreadLogic_high is a STRATEGY, not a place_design directive. List the valid values with list_property_value STEPS.PLACE_DESIGN.ARGS.DIRECTIVE [get_runs impl_1] in a throwaway xcvc1902 project.
- ring_BRAM: 61 % of its failing endpoints start at top-level mode state (step_reg, ap_CS_fsm). That is the pass-select mux.
- SendUserFile rejects \wsl.localhost UNC paths. Copy the file to a Windows-local folder first.
