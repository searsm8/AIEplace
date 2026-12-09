---
title: "w_u = 2*pi*u/M in the density solve is a global scale, not the DCT basis frequency"
author: Searsm8
date: 2026-12-04
branch: pl_algo
touches:
  - host/sw_flat/placer/placer.hpp
  - host/sw_flat/placer/wirelength.cpp
  - vck5000/bring_up/dct_fft_aie/src/host/host.cpp
  - ".manuscript/density_math"
  - aie/wa_group/Makefile
  - aie/wa_group/env.sh
  - aie/wa_group/remote_aiesim.sh
  - aie/wa_group/src/graph.cpp
  - aie/wa_group/src/wa_group_format.hpp
  - aie/wa_group/src/wa_group_kernel.cpp
---

## Decided
- The DCT basis waves are cos(pi*u*(j+1/2)/M), so their true frequency is pi*u/M. ePlace/DREAMPlace papers, DREAMPlace code (electric_potential.py:143) and our sw_only golden (Density.cpp:115) all use w_u = 2*pi*u/M in the multiplier only.
- That doubling scales psi by 1/4 and xi by 1/2 uniformly across all frequencies: field direction and shape are unchanged; magnitude is absorbed by lambda (ratio-initialized, so it cancels). Not a bug; do not 'fix' it without re-checking lambda init.

## Tried and ruled out
- Treating 2*pi*u/M as the basis frequency: on M bins the 2*pi family is only the even members of the pi family and cannot represent general densities. It is only harmless because it appears in the multiplier, not in the transform.

## Watch out
- For the manuscript, either write w_u = pi*u/M or footnote that 2*pi*u/M differs by a global constant absorbed by lambda.
- Worked 8-bin example + plot: .claude/2_ARTIFACTS/EXPLAINER_dct_waves_20261204.png (untracked).
