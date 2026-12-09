---
title: Pblocks in the repo and whether DFX fits AIEplace
author: Searsm8
date: 2026-11-19
branch: pl_algo
touches:
  - host/sw_flat/placer/placer.hpp
  - host/sw_flat/placer/wirelength.cpp
  - vck5000/bring_up/dct_fft_aie/src/host/host.cpp
  - host/sw_flat/schedule_trace.csv
  - pl/synth/bin_density_CU/pblocks.tcl
---

## Decided
- Only project-authored Pblocks (2026-11-19): pl/synth/bin_density_CU/pblocks.tcl, applied with PBLOCKS=1 via run.impl_1.STEPS.PLACE_DESIGN.TCL.PRE. Six pblock_bank_cols_XnYm, children of the platform's pblock_dynamic_region, URAM banks only.
- The VCK5000 shell is already a DFX design: pblock_dynamic_region is the reconfigurable partition and every xclbin load is a module swap. HDPR-18 and HDPR-23 are DFX DRCs.
- DFX has no good use during a placement run. Iteration steps are strictly dependent, so a per-iteration swap costs far more than the iteration. Only once-per-run swaps (GP to a future on-PL legalizer, or per-design variants) are plausible, and a different xclbin already does the second.
- Swap cost is an estimate only: partial PDI tens of MB, about 30-150 ms in hardware, about 1 s or more through XRT, plus a state re-upload.

## Tried and ruled out
- Adding the deposit units to the bank-column Pblocks: opt_design merged FIFO shift registers into carry chains that straddled a Pblock edge (Place 30-305). Pin only the URAMs.

## Watch out
- Grep over the whole repo times out on vck5000/build; scope searches to pl/ and .claude/.
- On a swap the RM's URAM/BRAM state resets; only DDR survives.
- Unverified: whether a PL-only partial load keeps a running AIE graph, and Versal reconfiguration frame granularity.
