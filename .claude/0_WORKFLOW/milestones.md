# milestones.md — the landmarks

One line per milestone, most recent first. A milestone is a capability we did not have before, verified
against a golden, not a task closing. Each entry gives the date, what became true, the evidence
(commit + report), and the bar it cleared. The detail lives in the report. This file is the list
you show someone. Add an entry the day it lands. Never rewrite one; annotate it.

| date | milestone | verified by | evidence |
|---|---|---|---|
| 2026-11-16 | **The density map and force gather route as one kernel at 250 MHz**: `bin_density_CU` as bank-column units (4 lanes x 8 units, macro tiles) with the 4-lane `density_force_CU` folded in, alone: WNS 0.000 ns, 0 failing, congestion 5, 186.7 K LUT, 501 DSP, 128 URAM (the 8-producer crossbar was 275 K LUT / 687 DSP and did not route). Needs URAM Pblocks and post-route phys_opt | `check-bin-density` 44/44, RTL co-sim (depth 6 pass, depth 1 fail), routed build `bd_gather_pb4` | `f3ef767`, [[HANDOFF_48_bin_density_routed_20261112.md]] |
| 2026-11-13 | **`hpwl_gradient_CU` in fixed point (R24n36)**: bit-exact vs sw_flat's R24 model on 5 designs incl. bigblue4 (K=3), RTL co-sim bit for bit, routed alone at 250 MHz WNS +0.028 ns with 288 DSP (float 826) and 256 URAM | `check-record-stream-fixed`, `check-top-fixed`, 4 mutants, routed build `r24_C_250` | `4c68626`, [[REPORT_45_cu_r24_20261112.md]] |
| 2026-11-13 | **The partial top routes at 250 MHz with 0 failing endpoints** (WNS 0.000, 24 bundles, wiring fixes in COMBINE and STEP; -0.015 / 6 before). Not on the card | bit-exact 4/4, routed build `tp_w2` | `ceec898`, [[REPORT_45_top_ports_timing_20261110.md]] |
| 2026-11-10 | **The whole gradient + update iteration runs on the VCK5000 at 250 MHz, bit for bit**: `pl/src/top.cpp` with STEP and COMBINE split into `update_step_CU` / `update_combine_CU` (routed WNS -0.015 ns, 6 endpoints, from -0.561 / 35 K before the split), one launch per iteration, 4 launches on mgc_fft_a, mms/adaptec1, bigblue4 (K=3); bigblue4 22.2 ms per iteration | `make -C host/sw_flat top-xrt` (top_check's checks, launches through XRT) | `91efad1`, [[EXPLAINER_45_update_cu_congestion_20261109.md]] |
| 2026-11-05 | **One kernel runs a whole iteration's gradient and update**: `pl/src/top.cpp` = `hpwl_gradient_CU` + `iteration_update_CU` (no density path), one launch per iteration (STEP, HPWL x, y, COMBINE), 24 ports, 1,238 DSP; **bit-exact** vs sw_flat `field = "off"` over 4 launches on 5 designs incl. bigblue4 (K=3), and **in RTL** over two launches | `make -C host/sw_flat check-top`; RTL co-sim vs the C top | `0465451`, [[HANDOFF_45_partial_top_20261105.md]] |
| 2026-11-05 | **`hpwl_gradient_CU` streams records at one beat per cycle on the VCK5000**: two 512-bit ports on alternate 4 KB blocks, merged in order (build L, COUNTERS=1, 250 MHz). Beat loop 1.178 → 1.002 cycles/beat, DDR starved 112 K → 819 cycles; bigblue4 4.654 → 4.260 ms per axis; **bit for bit** on synthetic, mgc_fft_a, mms/adaptec1, bigblue4 | device grad image + int64 HPWL vs the g++ CU; owned slots vs sw_flat; tier 1 fetch check over 136 ranges | `ace2232`, `870c933`, [[REPORT_45_two_port_records_cu_20261105.md]] |
| 2026-11-01 | **`iteration_update_CU`: the placer's update in slot order on the PL, with the chunk exchange fused in**, **bit-exact** against sw_flat's `Placer::iteration_update` over whole iterations on 5 designs incl. bigblue4 (K=3); every loop II=1 in C-synth, 2.354 ns at 2.5 | `make -C host/sw_flat check-iteration-update`, tier 1 with mutants, C-synth (no Vivado or co-sim yet) | `643bb74` + the COMBINE closure, [[REPORT_45_iteration_update_CU_20261029.md]] |
| 2026-10-30 | **`hpwl_gradient_CU` without its borrowed passes on the VCK5000 at 250 MHz** (build I), routed WNS 0.000 ns, 4/4 on the card | device vs golden, card run | `674d729`, `f3831c2`, [[REPORT_47_pass_removal_20261029.md]] |
| 2026-10-29 | **`bin_density_CU` deposits 8 cells per cycle into 64 banks**, with the fixed base, the B' overflow barrier, fillers, slow path and a beat-per-cycle drain, **bit-exact on 44/44 designs** and in RTL (forwarding distance 4, depth 6 kept). csynth 2.571 ns at 3.33, 689 DSP / 128 URAM | `check-bin-density` (rho, excess, overflow, shuffled order); RTL co-sim vs a plain uint64 deposit | [[REPORT_48_fold_banked_into_cu_20261029.md]] |
| 2026-10-29 | **`hpwl_gradient_CU` on the VCK5000 at 250 MHz**, **bit for bit** on synthetic, mgc_fft_a, mms/adaptec1 and bigblue4 (bigblue4 7.8 → 7.6 ms per axis vs 230 MHz). Routed WNS 0.000 ns, 0 failing endpoints, after binding the `wa_*` float ops at the DSP's full latency | device grad image vs the g++ CU at `e9f798a`; owned slots vs sw_flat | `4b2461a` (build H), [[REPORT_45_build_H_250mhz_20261028.md]] |
| 2026-10-29 | **The 64-bank, 8-producer density deposit is bit-exact in RTL** (co-sim, grid 64 and 60): FIFO interleaving across producers, termination and the forwarding hold; the read→write distance is 4 (depths 1–3 fail, 4–6 pass; code keeps 6) | RTL co-sim vs a plain uint64 deposit, every word | [[REPORT_48_banked_cosim_20261029.md]] |
| 2026-10-28 | **Macro-pin refresh and fold at 16 pins per cycle, on the VCK5000 at 230 MHz**, still **bit for bit** on synthetic, mgc_fft_a, mms/adaptec1 and bigblue4. Macro-pin cycles ~11–14× fewer on MMS (adaptec1 16,265 → 1,203 per pass; kernel 0.8 → 0.7 ms per axis); routed WNS 0.000 ns | device grad image + int64 HPWL vs the g++ CU; owned slots vs sw_flat | `6d3961c` (build G), [[REPORT_45_macro_beats_20261027.md]] |
| 2026-10-27 | **`hpwl_gradient_CU` on the VCK5000 at 230 MHz** (from 200), still **bit for bit** on synthetic, mgc_fft_a, mms/adaptec1 and bigblue4 (~7.9 ms wall-clock per axis, from 8.4). Routed WNS +0.001 ns; HLS scheduled at 400 MHz + unshared fold/merge adders | device grad image + int64 HPWL vs the g++ CU; owned slots vs sw_flat | `b0e2290`, [[REPORT_45_hpwl_gradient_timing_20261027.md]] |
| 2026-10-20 | **First run on the real VCK5000.** `hpwl_gradient_CU` at 200 MHz, driven through XRT, matches the software golden **bit for bit** on synthetic (16 chunks), mgc_fft_a, mms/adaptec1 and bigblue4 (3 chunks, 2.17 M slots, ~8.4 ms wall-clock per axis) | device grad image + int64 HPWL vs the g++ CU; owned slots vs sw_flat | `4972a61`, [[REPORT_45_hpwl_gradient_hw_flow_20261019.md]] |
| 2026-10-19 | `hpwl_gradient_CU` passes RTL hardware emulation bit-exact (synthetic 16 chunks, pci_bridge32_b, fft_a); hw build closes timing at 200 MHz (WNS +0.031 ns) | hw_emu vs the g++ CU | `d2608bb`, `8c0405c`, same report |
| 2026-10-16 | The CPU placer `sw_flat` computes the PL's gradient arithmetic **bit-exact to `hpwl_gradient_CU`**, so the hardware has a software golden that matches it exactly, end to end | `make -C host/sw_flat check-record-stream`, 6 designs | `8323939`, [[REPORT_45_pl_arithmetic_20261016.md]] |
| 2026-10-09 | `sw_flat`, the new slot-order CPU placer, is **bit-identical to sw_only** on phase-1 GP | `make -C host/sw_flat check-placer` | `ec4d553`, [[REPORT_45_sw_flat_placer_20261009.md]] |
| 2026-10-06 | Native LEF/DEF/Bookshelf parser; Limbo out of the host; all 44 designs parse **5.3× faster**, bit-identical | `make test-parser` | `dbf1390` (#43, history.md) |
| 2026-08-25 | **sw_only at parity with XPlace**, legal-vs-legal over all 28 ISPD designs: median 1.0096, mean 1.0115 (MMS mean 1.0110). Frozen as the golden | dse.py suite vs XPlace references | `271d024` (#35), `GOLDEN_sw_only_frozen_20260825/` (superseded by `_20261019`, journal.md) |

## Speed ledger, per CU
One row per build that changes a CU's speed and passes **bit-exact on the card**. Every row uses the same
reference, so the column reads as a history: **bigblue4, axis 0, one call**. `ms` is the host timer around the
call; `cycles` is the kernel's own count from the `COUNTERS=1` build (none before build J). If a row changes
what the CU computes, say so in the change column, because then it is not a pure speedup. Meow.

### `hpwl_gradient_CU`
| date | build | clock | change | cycles | ms | evidence |
|---|---|---:|---|---:|---:|---|
| 2026-11-05 | L | 250 MHz | records over two ports, alternate 4 KB blocks (beat loop 1.178 → 1.002 c/beat; load +16 K, unexplained) | 1,044,136 | 4.260 | `ace2232`, [[REPORT_45_two_port_records_cu_20261105.md]] |
| 2026-11-04 | K | 250 MHz | NoC QoS overlay asks each stream's real rate (beat loop 1.218 → 1.178 c/beat) | 1,140,380 | 4.654 | `f28f15e`, [[REPORT_45_hpwl_ddr_speed_20261104.md]] |
| 2026-11-02 | J | 250 MHz | cycle counters only, same datapath as I (first cycle count) | 1,165,812 | 4.748 | `65ecc20`, [[REPORT_45_hpwl_gradient_cycles_20261102.md]] |
| 2026-10-30 | I | 250 MHz | **scope change:** borrowed exchange passes moved out to `iteration_update_CU` (#47) | – | 4.9 | `674d729`, [[REPORT_47_pass_removal_20261029.md]] |
| 2026-10-29 | H | 250 MHz | clock 230 → 250 MHz | – | 7.6 | `4b2461a`, [[REPORT_45_build_H_250mhz_20261028.md]] |
| 2026-10-28 | G | 230 MHz | macro pins 16 per cycle (helps MMS; bigblue4 has no movable macros) | – | 7.8 | `6d3961c`, [[REPORT_45_macro_beats_20261027.md]] |
| 2026-10-27 | – | 230 MHz | clock 200 → 230 MHz | – | 7.9 | `b0e2290`, [[REPORT_45_hpwl_gradient_timing_20261027.md]] |
| 2026-10-20 | – | 200 MHz | first card run | – | 8.4 | `4972a61`, [[REPORT_45_hpwl_gradient_hw_flow_20261019.md]] |

Meow.
