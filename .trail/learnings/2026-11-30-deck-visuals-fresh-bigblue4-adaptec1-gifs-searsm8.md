---
title: "Deck visuals: fresh bigblue4/adaptec1 GIFs and algorithm-flow mp4"
author: Searsm8
date: 2026-11-30
branch: pl_algo
touches:
  - host/sw_flat/placer/placer.hpp
  - host/sw_flat/placer/wirelength.cpp
  - vck5000/bring_up/dct_fft_aie/src/host/host.cpp
  - aie/wa_group/Makefile
  - aie/wa_group/env.sh
  - aie/wa_group/remote_aiesim.sh
  - aie/wa_group/src/graph.cpp
  - aie/wa_group/src/wa_group_format.hpp
  - aie/wa_group/src/wa_group_kernel.cpp
  - aie/wa_group/src/wa_group_kernel.h
---

## Decided
- Old GIFs (newblue/adaptec2/bigblue4, Jul-Aug) predate several algorithm changes; fresh runs made with current sw_only: adaptec1 grid 512 cadence 5 (forces on), bigblue4 grid 2048 cadence 10 (forces/probe off, ~2 GB dump). Config copies + extract_run.py + flow_animation.py live in .claude/2_ARTIFACTS/deck_viz/.
- Run from repo root now (host/ moved out of vck5000/): config paths are host/benchmarks/..., results land in /AIEplace/results/single_runs. Exe still vck5000/build/hw/host/sw_only/aieplace_sw_only.exe.
- Flow animation is matplotlib driven by one run's npz (hists, rho, iterations.dat); field/potential panels recomputed from rho with a DCT Poisson solve; legalization panel is a labelled cartoon.

## Tried and ruled out
- Piping raw frames from WSL python into the Windows ffmpeg.exe (Jellyfin's, no ffmpeg in WSL) dies with BrokenPipe around frame 360-480, twice. Write PNG frames, then run ffmpeg.exe on the \wsl.localhost path from wslpath -w.

## Watch out
- Inside wsl -e bash -c ..., unescaped  is expanded by the outer shell (empty); escape as $VAR. pkill -f with a pattern also matches the bash -c command line itself and kills it.
- Killing ffmpeg.exe by name would hit other Windows apps' processes; use a new output filename instead.
