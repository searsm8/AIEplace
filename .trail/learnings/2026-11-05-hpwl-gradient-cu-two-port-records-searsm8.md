---
title: "hpwl_gradient_CU two-port records: reader, NoC overlay keyed by bundle, burst_maxi sim trap"
author: Searsm8
date: 2026-11-05
branch: pl_algo
touches:
  - pl/src/modules/hpwl_gradient/record_fetch.hpp
---

## Decided
- hpwl_gradient_CU reads records through two 512-bit ports (records gmem1, records_b gmem6, kernel arg 4) on alternate 4 KB blocks of the SAME buffer, merged in order (pl/src/modules/hpwl_gradient/record_fetch.hpp, commit ace2232). Both the normal and COUNTERS=1 builds use it; stage A (hpwl_CU) always takes a stream now.
- Blocks are 4 KB pages of the buffer, not of the chunk: a chunk's first/last block may be partial, each gets a 64-cycle slot anyway, and no burst crosses 4 KB.
- noc_qos.tcl keys each NoC request on the m_axi bundle (kernel pin -> intf net -> MODE == Slave NMU, as in two_port_records/pin_ini.tcl) and keeps v++'s INI.

## Tried and ruled out
- Hard-coding NoC slave numbers (S02/S03/S05): v++ numbers slaves in kernel ARGUMENT order (gmem0 S00, gmem9 S01, records S02, pos S03, ... counters last), so any new argument renumbers them.
- `vitis_hls -f x.tcl -tclargs a b`: argv inside the script starts with "-f", so lindex is wrong. Pass values by env vars ($::env(NAME)).

## Watch out
- Vitis's hls::burst_maxi C-sim model keys its request queue by POINTER: the same buffer on two ports mixes their requests in C-sim, co-sim and sw_emu. The co-sim testbench passes a copy for port B; tier-1 uses tier1_stub's per-object model. The card takes the same bo twice.
- From Git Bash, `wsl -e bash /home/...script` fails with 127 (MSYS rewrites the path); use `wsl -e bash -c "bash /home/...script"`.
- Records A + B + pos on one kernel INI could exceed its ~17,280 MB/s budget at link; read the QOS_OVERLAY lines early in each hw build.
