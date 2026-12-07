---
title: "make report: resources, runtime and energy of the field solves on the card"
author: Searsm8
date: 2026-12-07
branch: pl_algo
touches:
  - host/sw_flat/placer/placer.hpp
  - host/sw_flat/placer/wirelength.cpp
  - host/sw_flat/test/efield_card.cpp
  - host/sw_flat/test/geert_card.cpp
  - vck5000/bring_up/dct_fft_aie/src/host/host.cpp
  - ".manuscript/density_math"
  - aie/wa_group/Makefile
  - aie/wa_group/env.sh
  - aie/wa_group/remote_aiesim.sh
  - aie/wa_group/src/graph.cpp
---

## Decided
- pl/card/Makefile is the manual entry point for the two field solves (DESIGN=geert|efield): run-vck, report, analyzer, log, runs. It auto-detects the cluster (hostname hacc-*) and otherwise goes over ssh; kits live at KIT_HOME=/home/msears/<kit>.
- Runtime: card_bench.hpp (shared by geert_card.cpp and efield_card.cpp). With LOOP_S>0 it runs back-to-back launches on data already on the card, then an idle window, and prints one [bench] line with epoch-ms windows.
- Energy: run.sh samples `xbutil examine -r electrical` into power.txt. report.py averages the samples over each window: mJ per solve = loop W x median kernel ms, plus an above-idle figure.
- Resources: kernel_util_routed.rpt "Used Resources" row (kernels only), DSP from full_util_routed.rpt, AIE cores and tiles from the unique CR(x,y)/MG(x,y) in *_mapping_analysis_report.txt.
- Missing _x/link/int (no --save-temps): the xclbin SYSTEM_METADATA section stands in for both systemDiagramModel*.json files.

## Tried and ruled out
- Tar over ssh for fetch: Geert's AIE guidance.pb3 is 88 MB, so it is rsync with --files-from instead.

## Watch out
- Unverified on the card: the "Power : N Watts" line format in XRT 2.18 on the VCK5000. The raw report is saved in each run's power_examine.txt.
- run-vck from WSL scp's this checkout's card hosts into the kit first. On the cluster the kit's own copies are used.
- A heredoc to `wsl -e bash -c` is eaten by the first ssh that reads stdin: use `ssh -n` for the others.
- build has no XRT: compile the XRT host locally in WSL, which has /opt/xilinx/xrt.
