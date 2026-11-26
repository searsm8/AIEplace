---
title: "density kernel: deposit -> efield -> gather chain gate and two-kernel card build"
author: Msears
date: 2026-11-26
---

## Decided
- Density path deposit -> field -> gather: no interface mismatch. bin_density_CU drains rho column order (bin = col*1024 + row), which is efield_CU's RHO region; density_force_CU::load_field already reads efield_CU's 32x32 tiles (7757f6b). Nothing changed on either side.
- Offline chain gate: `make -C host/sw_flat check-density-chain` (test/density_chain.cpp). Both kernel tops run in g++, with the AIE replaced by efield_aie_standin. Checks: rho bit-exact, gather bit-exact on the device's own field, force rel_rms vs sw_flat < 2e-5 (observed <= 2.5e-7), plus 3 interface mutants. The same source built with -DCHAIN_XRT is the card host.
- Card build = two kernels in one xclbin (pl/synth/density_kernel): bin_density_CU_top (deposit + gather share the URAM) and efield_CU_top (owns the AIE streams), both unchanged. rho/Ex/Ey stay in one 16 MB buffer; the host passes sub-buffers.

## Tried and ruled out
- Nothing yet; the routed result is pending (build02, 2026-11-26).

## Watch out
- The xclbin_info and v++ "selected frequencies" lines show the platform DATA clock (~300 MHz) even when --clock.freqHz asks for 250. In bd_gather_pb4 the kernel ran on a separate fixed *clkout1* clock; in efield_card (with the AIE) it ran on clkwiz_aclk_kernel_00 at 300. Read the routed report_clocks, not the v++ banner.
- `~/AIEplace/host/benchmarks` on the shared build/vck home was missing adaptec1; stage.sh copies it.
- In -DCHAIN_XRT mode, include modules/density_force_CU.hpp directly (SLOW_MAX); the offline build gets it through bin_density_CU_top.cpp.
- XRT cannot read bin_density_CU_top's s_axilite overflow_excess pointer, so the overflow is unchecked on the card.
