---
title: "placer_pl: 3-kernel xclbin, buffer layout and the field-injected bit-exact gate"
author: Msears
date: 2026-11-27
touches:
  - pl/src/placer_pl.cpp
  - host/sw_flat/efield_model.cpp
---

## Decided
- placer_pl = 3 kernels in one xclbin: placer_pl (pl/src/placer_pl.cpp: STEP, HPWL x/y, COMBINE x/y), density_CU_top, efield_CU_top + AIE graph. Six launches per iteration; host keeps schedule and stop test (host/sw_flat/placer_pl_loop.*).
- No host copies: rho and Ex/Ey live in efield's 16 MB field buffer (XRT sub-buffer views); density_CU_top's gather now writes forces AT THEIR SLOTS (density_force_slots, 4-lane slow lists) so COMBINE reads them directly; the overflow excess moved from s_axilite to m_axi (gmem2), because XRT can't read an s_axilite output.
- Offline gate (make -C host/sw_flat check-placer-pl): the device runs first and records rho and field per solve; the golden Placer then runs with Placer::field_source injecting the device field, so everything except the float FFT is bit-exact. The field is checked by rel_rms vs field_solve; drift vs pure sw_flat is [X].

## Tried and ruled out
- Including efield_CU.hpp in the tier1_stub translation unit: it needs real HLS ap_uint streams; it lives in its own TU (host/sw_flat/efield_model.cpp).

## Watch out
- At bc370d4, top.cpp and device_loop did not compile: density_force_slots was stale after the gather-deadlock fix (bc4eace). Fixed here.
- The worktree's .git is a UNC path: WSL git needs GIT_DIR=/home/msears/phd/AIEplace/.git/worktrees/<wt> GIT_WORK_TREE=$PWD (stage.sh sets this).
- The grid row cap is not a TOML key: placer_pl_check and placer_pl_host force bins_per_row=1024 and grid_row_cap=false in code.
- The worktree has no benchmarks: symlink host/benchmarks/{ispd2005,ispd2015,mms} to the main checkout's. Don't commit the mms link.
- The namespace sw_flat::placer_pl shadows the extern "C" placer_pl kernel: call it as ::placer_pl.
- The pblocks.tcl boxes are guesses until capacity.tcl has run on a routed checkpoint; efield's 280 DSPs may not fit in X0Y4:X4Y4.
