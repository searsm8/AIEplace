---
title: "Relevance of AIEplace as research and PhD: related-work scan 2026-11-18"
author: Searsm8
date: 2026-11-18
branch: pl_algo
touches:
  - host/sw_flat/placer/placer.hpp
  - host/sw_flat/placer/wirelength.cpp
  - vck5000/bring_up/dct_fft_aie/src/host/host.cpp
  - host/sw_flat/schedule_trace.csv
---

## Decided
- Verdict: still relevant; no close competitor found for ePlace placement on FPGA/Versal AIE. Closest precedents: Dhar FPL-2019 (in memory) and Zhang and Sapatnekar 2025 (arXiv 2510.21547, GPU FFT bottleneck in electrostatic placement).
- Motivation is the weak point: a 3090 does a bigblue4 step in 10 ms. Defensible theses are perf/watt, determinism/latency, or a characterization study (ops, precision, traffic). Not raw speed.
- Suggested a fallback thesis that needs no AIE FFT (PL FFT fallback) and an early on-card time and power measurement.

## Tried and ruled out
- Four web searches (standard and extended) found nothing on Versal AIE for placement or EDA. Search tool is shallow, so this is not proof of absence.

## Watch out
- Do a real Scholar/DAC/ICCAD/ISPD/FPGA/FPL 2024-2026 check before claiming novelty in a dissertation.
- The AIE FFT bug (wrong after frame 1 on the card) is the biggest risk to the thesis timeline (plan: PLAN_project_completion_20261110).
