---
title: "AIE offload plan: stream cost decides what moves; AIE on the card unproven"
author: Searsm8
date: 2026-11-02
branch: pl_algo
touches:
  - pl/src/modules/bin_density_CU.hpp
  - pl/test/tier1_stub.hpp
  - host/sw_flat/schedule_trace.csv
  - host/sw_flat/test/ddr_bandwidth_xrt.cpp
  - pl/synth/bin_density_producer/impl_prj_div0/hls.app
  - pl/synth/bin_density_producer/impl_prj_div0/kernel.xml
  - pl/synth/bin_density_producer/impl_prj_div0/sol1/.autopilot/.automg_exit
  - pl/synth/bin_density_producer/impl_prj_div0/sol1/.autopilot/.autopilot_exit
  - pl/synth/bin_density_producer/impl_prj_div0/sol1/.autopilot/db/.message_impl.xml
  - pl/synth/bin_density_producer/impl_prj_div0/sol1/.autopilot/db/.message_syn.xml
---

## Decided
Plan only, nothing built, Mark has not approved it. Rank offload candidates by ops per float crossing the PL/AIE boundary: DCT pre/post and spectral first (data already crosses to the FFT), WA math next, gather and update stay on PL. This replaces the ordering in the same-day AIE offload learning.

## Tried and ruled out
Force gather on AIE: ~270 GB/s for bigblue4 (my arithmetic), about 68 128-bit streams. A one-lane aiesimulator FFT run in WSL stopped at 'AIE license not found', so the tile rate is still unmeasured; script is in .claude/2_ARTIFACTS/aie_fft_rate_20261102/.

## Watch out
No AIE xclbin has been seen running on the card. The August dct_fft_aie err -22 was blamed on the AIE partition format, but the same error on vck in October was xrt::device(0) picking a U55C, and run_hw.sh picks no device. Retry with an explicit BDF before trusting either story. All gather and pre/post DSP figures are hand counts at ~1 DSP per float op. wsl -e bash -c does not get the Xilinx license env, and detached background jobs there died with exit 15.
