---
title: "Coyote on the Alveo V80: tool versions, no m_axi to HBM, JTAG access"
author: Msears
date: 2026-12-11
---

## Decided
- V80 pilot goes through Coyote (fpgasystems/Coyote, v0.3 adds V80), not AVED. Coyote V80 needs Vivado 2024.2-2026.1 with Vitis HLS; its static checkpoint is 2024.2.
- Base the bandwidth pilot on Coyote's examples/07_perf_fpga (FPGA-initiated DMA); card memory needs EN_MEM=1 and N_CARD_AXI.

## Tried and ruled out
- Expecting Vitis-style m_axi into HBM: a Coyote vFPGA has none. Memory access is only via sq_rd/sq_wr request queues (vaddr, len, strm HOST|CARD, LOCAL_READ/WRITE) plus 512-bit AXI4-Stream axis_card_recv/send[i], completions on cq_rd/cq_wr. Sequential m_axi streams need an address-generator wrapper; random gathers do not map directly.

## Watch out
- V80 hosts are hacc-gpu-v80-01..04 (HACC booking system). Loading a custom bitstream needs JTAG access via the vivado_developers group (request by email); programming uses util/program_hacc_local.sh, which needs hdev at /opt/hdev/cli and vivado on the node.
- 07_perf_fpga host hard-codes CLOCK_PERIOD_NS 4 (250 MHz); wrong if the vFPGA clock differs.
- In this worktree git only works from Git Bash (the .git file points at a UNC path); git show needs MSYS_NO_PATHCONV=1.
