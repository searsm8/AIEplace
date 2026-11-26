---
title: "efield_CU: field solve pre/post on the PL, structure and traps"
author: Searsm8
date: 2026-11-19
branch: claude/field-pl-eefc22
touches:
  - archive/python/AIEmath/fft_replace/run_fft.cpp
  - pl/synth/bin_density_CU/route/group_near.py
  - pl/synth/bin_density_CU/route/window_map.sh
  - pl/synth/bin_density_banked/cosim/run_depths.sh
  - pl/synth/efield_CU/route/build.sh
  - pl/synth/efield_CU/route/send.sh
  - pl/synth/two_port_records/build.sh
  - vck5000/aie/scripts/browse_aie.sh
  - vck5000/bring_up/add1_pl/run_hw.sh
  - vck5000/bring_up/fft_pl/run_hw.sh
---

## Decided
- efield_CU (pl/src/modules/efield_CU.hpp): one pass datapath time-shared by all six field passes; one 16 MB field_DDR buffer (RHO | SCRATCH | EX | EY) behind one read and one write m_axi port, so passes differ only by offsets. A (a_uv) is parked in EY between passes 2 and 5.
- Spectral scaling is fused into the LOAD of passes 3 and 5 (Ex, Ey), not into pass 2's write: one divider set, no second write port, A written once. dct_normalize's 1/N per forward DCT moved into forward_scale = 1/N^2 there: a power of two commutes with float rounding, so the scaling step rounds exactly as field_solve.
- Twiddle and omega ROMs are generated hex-float constants (efield/gen_efield_tables.py), not cosf/sinf init loops.
- Real-design check lives in host/sw_flat (make check-efield, golden = Placer::field_solve in process), the synthetic + mutant check in pl/test.

## Tried and ruled out
- recv_beat with a store pair in each transform branch: C-synth II=2 (four stores on a two-port bank). Compute dst/value with muxes and issue exactly two stores.

## Watch out
- sw_flat caps the grid at the row count (adaptec1, mgc_fft_a -> 512). PlacerConfig::grid_row_cap = false (no TOML key) lifts it; needed for grid 1024 everywhere.
- g++ runs a band's dataflow processes in order, so the AIE stand-in is a hook (efield::aie_standin) called at the top of recv_band, absent under __SYNTHESIS__.
- WSL git cannot follow worktree .git files with Windows paths: export GIT_DIR=/home/msears/phd/AIEplace/.git/worktrees/<name> GIT_WORK_TREE=$PWD (pl/synth/efield_CU/route/send.sh does).
- The 3.6 ns "estimated clock" on dataflow_in_loop_bands in C-synth is the wrapper's alloca+call, not a datapath.
