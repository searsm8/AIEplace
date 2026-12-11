---
title: "Coyote V80 builds: 200 MHz block mode closes, 250 does not"
author: Msears
date: 2026-12-11
---

## Decided
- The pilot (pl/v80_pilot) has the host issue LOCAL_READ/LOCAL_WRITE (STRM_CARD, dest=i); the HLS core only consumes and produces the streams. This supersedes the earlier note that it is based on 07_perf_fpga. That kernel-issued sq_rd/sq_wr pattern is what a full port needs, and it is not built yet.
- Run Coyote V80 shells at ACLK_F=200 with 16 HBM channels and HBM_IMPL=block. That closes timing (WNS +0.001, 3h35 on build02). 512 bit at 200 MHz is 12.8 GB/s, one NMU's peak.

## Tried and ruled out
- ACLK_F=250 with 16 channels misses timing (WNS -0.47 unified, -0.38 block). 95-99 % of the failing endpoints are in Coyote's shell (cdma, mmu, stripe, card_axis_reg, user_wrapper credits), not user logic.
- HBM_IMPL=unified at 200 MHz still fails, on the 400 MHz HBM clock (clkout1_primitive_2, WNS -0.131).

## Watch out
- Coyote Tcl calls tput, so export TERM under nohup. make bitgen returns 0 after a Tcl error, so grep the logs for CERR. Run Vivado steps under nohup setsid, because an ssh timeout kills them.
- An SV error in vfpga_top surfaces only after the ~40 min shell synth. The shell checkpoint is kept, so patch the generated copy in build_*/.../user_c0_0/hdl and rerun bitgen.
- Vitis HLS renames a C argument named port to port_r. Drive an interface's tid with always_comb, not assign.
- set -u breaks Xilinx settings64.sh.
