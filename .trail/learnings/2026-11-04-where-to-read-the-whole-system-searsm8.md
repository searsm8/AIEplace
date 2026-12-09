---
title: Where to read the whole-system architecture for a diagram
author: Searsm8
date: 2026-11-04
branch: pl_algo
touches:
  - host/sw_flat/README.md
  - host/sw_flat/device_loop.hpp
  - CLAUDE.md
---

## Decided
- The bird's-eye view of the integrated design (#45) comes from four files: summary.md (pl_algo section), host/sw_flat/README.md, host/sw_flat/device_loop.hpp (per-iteration CU calls, DDR arrays, host<->device scalars) and .claude/1_REVIEW/reports/PLAN_45_aie_offload_20261102.md (AIE role, open card issue).
- Draw /pl + host/sw_flat, not vck5000/ (legacy). Per iteration: hpwl_gradient_CU, then bin_density_CU, then field pre/post (PL) around the AIE FFT (8 lanes x 1024-pt, 6 passes), then force gather, then iteration_update_CU (COMBINE/STEP). The gamma/lambda schedule and the stop test stay on the host.

## Tried and ruled out
- Reading pl/src/modules sources was not needed: device_loop.hpp's header comment holds the status of each call.

## Watch out
- Status as of 2026-11-04: field pre/post exists only in vck5000/ legacy and force gather is not built. The AIE FFT is correct only for the first frame on the card. PLAN_45_aie_offload would move the DCT pre/post onto the AIE, which reverses the 'AIE does only the FFT' rule in CLAUDE.md.
