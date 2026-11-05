---
title: "two_port_records test kernel: strided two-port reads need burst_maxi lookahead"
author: Searsm8
date: 2026-11-05
branch: pl_algo
---

## Decided
- pl/synth/two_port_records reads even/odd 4 KB blocks of one buffer through two 512-bit ports with hls::burst_maxi, issuing read_request BLOCKS_AHEAD=3 blocks before the data in the same II=1 loop (pattern from pl/synth/port_pair). 3 ahead + 1 being read = 256 beats = the adapter buffer at default 16 bursts x 16 beats; more risks a stall where unread data blocks new requests.
- INI pinning overlay (pin_ini.tcl) finds each NMU from the kernel pin m_axi_gmemK via get_bd_intf_nets, so it does not depend on v++'s S0x numbering. Requests 8500 MB/s per port so two on one INI stay under the platform's 17,280 MB/s per kernel INI.

## Tried and ruled out
- A plain pointer with nested block loops for strided reads: automatic burst inference gives no request lookahead across blocks, so each port would pay DDR latency per 4 KB block.

## Watch out
- vitis_hls csim_design fails to link in WSL (cannot find -lpthread/-lm); compile the tb with plain g++ -I/tools/Xilinx/Vitis_HLS/2022.2/include instead, csynth works (NO_CSIM=1).
- Writing heredocs inside wsl -e bash -c "..." mangles quotes and $@; write files with the editor tool instead.
- Card results for this kernel: see REPORT_45_two_port_records_*.md once written.
