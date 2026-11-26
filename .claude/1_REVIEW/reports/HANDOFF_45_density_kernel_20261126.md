# HANDOFF #45 — density kernel: deposit → field (8-lane AIE FFT) → gather on the VCK5000 (2026-11-26)

Branch `claude/density-kernel-8afd20`. Commits: `561d94f` (chain gate + card kit), `fa20864` (rename
`bin_density_CU_top` → `density_CU_top`, Mark), `bc4eace` (gather deadlock fix). **State: the first build ran on
the card. mgc_fft_a PASSES end to end; the gather hangs on adaptec1 and bigblue4 because of a FIFO deadlock that
C simulation can't show. The fix is verified in RTL co-sim. The rebuild with the fix is routing on build02; the
card run with it is still to do.**

## What was built

One xclbin with two kernels and the AIE graph (`pl/synth/density_kernel/`):
- `density_CU_top`: `mode` 0 = the deposit (`bin_density_CU`), `mode` 1 = one axis of the gather
  (`density_force_CU`), on one shared set of 64 URAM banks. 250 MHz on its own clock.
- `efield_CU_top` + the 8-lane AIE FFT graph (`efield_card/efield_graph.cpp`). 300 MHz on the platform's data
  clock.

**Why two kernels, not one:** both tops already routed on their own and are used unchanged. The AIE streams stay
on the one kernel that has them. Each kernel keeps the clock it closed at. The two share one DDR buffer: rho in
column order (efield's RHO region), and Ex/Ey in 32×32 tiles (EX/EY). No interface change was needed: the
offline check found the two sides consistent as they stood.

## Offline gate: `make -C host/sw_flat check-density-chain` — 3/3 PASS

Chain vs sw_flat at grid 1024, phase 1, 30 iterations:

| check | mgc_fft_a | adaptec1 | bigblue4 |
|---|---|---|---|
| rho, bit-exact | 0 bins differ | 0 | 0 |
| field rel_rms Ex/Ey (float FFT; bound 2e-5) | 2.84e-7 / 1.91e-7 | 2.16e-7 / 2.29e-7 | 2.19e-7 / 2.35e-7 |
| gather on the device's own field, bit-exact | 0 slots differ | 0 | 0 |
| force rel_rms x/y vs sw_flat (bound 2e-5) | 2.55e-7 / 1.56e-7 | 1.57e-7 / 1.75e-7 | 1.57e-7 / 1.55e-7 |
| slow slots / footprints | 0 / 5 | 521 / 33 | 74 / 48 |

Field with the FFT in double: 8.8e-8 to 1.4e-7 (bound 1e-6). The force bound of 2e-5 is about 80× the
observed 2.5e-7; a broken interface misses it by orders of magnitude.

Mutants, 9/9 caught:
- rho transposed in RHO: field rel_rms 0.38 to 0.74;
- each Ex tile transposed: 0.18 to 0.81;
- x gather reading EY: force rel_rms 1.1 to 1.45.

## Routed (first build, `build/density_kernel/hw_v1` on build02)

Link 08:00 → 14:08 CET; xclbin packaged 14:31.

| kernel | clock | WNS | failing / near (<0.1 ns) | WHS | LUT | FF | DSP | BRAM36 | URAM |
|---|---|---|---|---|---|---|---|---|---|
| `density_CU_top_1` | `clkout1_primitive`, 4.000 ns (250 MHz) | 0.000 | 0 / 2182 | 0.004 | 187.7 K | 218.3 K | 501 | 134 | 128 |
| `efield_CU_top_1` | `clkwiz_aclk_kernel_00`, 3.333 ns (300 MHz) | 0.000 | 0 / 1364 | 0.010 | 24.6 K | 50.5 K | 280 | 95 | 16 |
| device | | | | | 233.5 K (26 %) | 302.9 K | | 261 (27 %) | 144 (31 %) |

- DSP: `density_CU_top` is 494 DSPFP32 + 7 DSP58; `efield_CU_top` is 280 DSPFP32.
- Congestion: global level 5, timing level 6.
- Worst paths:
  - density: `rho_URAM_U` → `drain_banks`;
  - efield: the `efield_pass` start register → the `recv_bands` URAM.
- The URAM Pblocks (`pl/synth/density_CU/pblocks.tcl`) were checked against the renamed kernel's Verilog before
  the route: `rho_URAM_U`, `rho_URAM_28..36_U`, `p_ZZ14density_CU_topE8rho_URAM_10..63_U`.

## Card (vck, 0000:c1:00.1, XRT 2.18), first build

- **mgc_fft_a: PASS on all 3 runs.**
  - rho: 0 of 1,048,576 bins differ.
  - field rel_rms: Ex 2.886e-7, Ey 2.008e-7.
  - gather vs separable_force on the device's field: 0 of 61,568 slots differ, both axes.
  - force vs sw_flat: x 2.535e-7, y 1.546e-7.
  - Per stage, warm: deposit 0.895–0.901 ms (first run 10.2 ms, cold), field 2.625–2.670 ms, gather
    0.438–0.458 ms per axis; **chain total 4.40 ms**.
- **adaptec1:** deposit 1.34 ms and field 2.63 ms finished; both gathers did not finish within 10 s.
- **bigblue4:** after a card reset, deposit 7.01 ms and field 2.62 ms; both gathers hung.
  - In the first runs its deposit also looked hung. That was fallout: the adaptec1 gather had left the CU
    running, and a new process with the same xclbin does not reload it.
  - The logs are grouped alphabetically, not in run order (fft_a ran first). The fallout cost a bisect before
    it showed, which is why `density_chain.sh` now resets the card after a hang.

## The gather deadlock (fixed in `bc4eace`; RTL-verified, not yet on the card)

**The bug:** `slow_feeder` was a single process. It wrote the 4 per-lane slow-force FIFOs (depth 4) in slot
order. One lane's FIFO could fill with slots the walk had not reached yet, while `gather_prepare` waited on
another lane:
- either for that lane's next entry,
- or for an empty lane's first read, its sentinel, which the single feeder writes last.

C simulation never fills a FIFO, so the offline gate passes. fft_a has no slow slots, so it passed on the card.

**The fix:** `slow_forces` (which runs before the dataflow region) splits the forces into four per-lane lists,
each in its own URAM array of SLOW_MAX entries. Four `slow_feeder` processes stream them, one per lane. A full
lane can now only stall its own feeder.

**Evidence** (`pl/synth/density_force_CU/cosim/gather_cosim_tb.cpp`, which gains the pattern: 13 slow slots, a
lane-0 run, an empty lane):
- **Old feeder:** `DEADLOCK DETECTED at 15394000 ns`. `slow_lane_FIFO_0` is full; `gather_prepare` is blocked
  on an empty `slow_lane_FIFO_2`.
- **New feeders:** co-sim PASS, 0 of 512 forces differ, 13 of 13 slow slots walked.
- check-density-chain 3/3, pl tier-1 8/8 after the fix.

The bench's old 4 slow slots could never fill a lane's FIFO. That is why the earlier co-sim missed the bug.

## Next

1. **Rebuild with the fix**, on build02: `build/density_kernel/hw`, the AIE graph and efield .xo reused, log
   `~/density_kernel/build.log`. Expect ~7 h.
   - The first attempt (from 15:39 CET) stopped at place_design, 17:32. HLS numbered the four new slow-list arrays
     first, so rho banks 1..9 became `rho_URAM_31..39_U` (were 28..36), and `pblocks.tcl`'s count check stopped the
     build (13 of 16 banks found). Fixed in `06142cb`: the offset is read from the netlist, checked against the new
     Verilog's port order. Relaunched at 17:47 CET; the failed run is in `_x/link_failed_pblock` and
     `build_failed_pblock.log`.
   - Check the routed WNS of `density_CU_top_1` again: the slow lists move from ~15 BRAM36 to about 8 URAM.
2. **Card:** `ssh vck`, `cd ~/density_kernel && bash pl/synth/density_kernel/run_card.sh` (3 designs × 3 runs).
   - Done means 3/3 PASS, with times per stage.
3. **Not covered by the card check:** the overflow excess. It is an s_axilite output that XRT can't read on this
   platform. The deposit's rho is checked; the excess is checked offline only.
