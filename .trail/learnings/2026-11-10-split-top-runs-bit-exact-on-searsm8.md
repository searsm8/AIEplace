---
title: Split top runs bit-exact on the VCK5000 at 250 MHz; top_xrt card host
author: Searsm8
date: 2026-11-10
branch: pl_algo
touches:
  - host/sw_flat/Makefile
  - host/sw_flat/placer/placer.hpp
  - host/sw_flat/placer/wirelength.cpp
  - host/sw_flat/test/top_check.cpp
  - host/sw_flat/test/top_check.sh
  - vck5000/bring_up/dct_fft_aie/src/host/host.cpp
  - host/sw_flat/schedule_trace.csv
---

## Decided
- The split top (91efad1 pl source: update_step_CU + update_combine_CU, no frp) routed at 250 MHz to WNS -0.015 ns, 6 failing endpoints (was -0.561 / 35 K), and runs BIT-EXACT on the VCK5000: mgc_fft_a, mms/adaptec1, bigblue4 (K=3), COMBINE launch + 4 full launches. bigblue4 22.2 ms per launch.
- Card host for top: top_check.cpp compiled with -DTOP_XRT -> build/top_xrt (`make -C host/sw_flat top-xrt XCLBIN=...`, or XCLBIN=... test/top_check.sh). Device buffers are refilled from the host vectors before each launch and read back after, so the cur/next swap stays a std::swap and every check is top_check's own.
- Running at 250 MHz with -15 ps was accepted because the bit-exact card check is the verdict; the link used skipTimingCheckAndFrequencyScaling=1, so v++ did not lower the clock.

## Tried and ruled out
- style=frp on step_beats: in the split top WNS -0.340, 29.6 K failing, congestion 6/7; removed.

## Watch out
- Run card tests from a clean staged tree (git archive HEAD + your files into vck:~/top_card, benchmarks and tabulate symlinked from ~/AIEplace), not the shared checkout: another session's uncommitted sw_flat edits would otherwise be in the golden.
- vck has fft_a, mms/adaptec1, bigblue4 benchmarks only; pci_bridge32_b and bigblue3 must be copied over.
- Long v++ steps over ssh die with the tunnel: launch them under nohup with a .done file.
- XRT_DEVICE_BDF=0000:c1:00.1 picks a VCK5000 on vck (device 0 is a U55C).
