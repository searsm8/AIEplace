# REPORT #45 — density kernel: deposit → field (8-lane AIE FFT) → gather on the VCK5000 (2026-11-26)

Branch `claude/density-kernel-8afd20`, not pushed. Commits:
- `561d94f`: chain gate and card kit.
- `fa20864`: rename `bin_density_CU_top` → `density_CU_top` (Mark).
- `bc4eace`: gather deadlock fix.
- `06142cb`: `pblocks.tcl` reads the bank numbering from the netlist.

**Result: the whole density path runs on the card and matches sw_flat on mgc_fft_a, adaptec1 and bigblue4, 3 of 3,
3 runs each.**
- rho and the gather are bit-exact; field and force rel_rms are at most 2.9e-7.
- Chain time per call at grid 1024: 4.49 ms (fft_a), 6.59 ms (adaptec1), 22.36 ms (bigblue4).
- Both kernels close timing: `density_CU_top` WNS +0.016 ns at 250 MHz, `efield_CU_top` 0.000 ns at 300 MHz.

Getting there took a second build. The first build's gather deadlocked on every design with slow (macro) slots.
C simulation cannot show that, so the offline gate missed it; RTL co-sim reproduces it and verifies the fix.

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

## Routed: build 2 (`build/density_kernel/hw` on build02, with the fix)

Link 17:47 → 23:39 CET; xclbin packaged 23:56.

| kernel | clock | WNS | failing / near (<0.1 ns) | WHS | LUT | FF | DSP | BRAM36 | URAM |
|---|---|---|---|---|---|---|---|---|---|
| `density_CU_top_1` | `clkout1_primitive`, 4.000 ns (250 MHz) | +0.016 | 0 / 234 | 0.009 | 188.6 K | 219.1 K | 501 | 118 | 136 |
| `efield_CU_top_1` | `clkwiz_aclk_kernel_00`, 3.333 ns (300 MHz) | 0.000 | 0 / 3425 | 0.000 | 24.7 K | 50.6 K | 280 | 95 | 16 |
| device | | | | | 234.5 K (26 %) | 303.8 K (17 %) | 781 (40 %) | 245 (25 %) | 152 (33 %) |

- **Change from build 1**, from the four per-lane slow lists:
  - density: +8 URAM, −16 BRAM36, +0.9 K LUT.
  - WNS went from 0.000 to +0.016 ns, with near-critical endpoints falling from 2182 to 234.
- DSP: `density_CU_top` is 494 DSPFP32 + 7 DSP58; `efield_CU_top` is 280 DSPFP32.
- Congestion: global level 5, timing level 5 (build 1: 5 / 6).
- Worst paths:
  - density: the gmem0 read buffer's valid → `rho_URAM_13` enable;
  - efield: inside `load_and_send` (the pass's send side).

**A first attempt at build 2 stopped at place_design (fixed in `06142cb`):**
- HLS numbered the four new arrays first, so rho banks 1..9 became `rho_URAM_31..39_U` (they were `28..36`).
- `pblocks.tcl`'s count check stopped the build: it found 13 of 16 banks.
- The offset is now read from the netlist: the lowest plain number is bank 1. That was checked against the port
  order of `load_field` in the new Verilog: `rho_URAM_U`, `rho_URAM_31..39`, `p_ZZ14density_CU_topE8rho_URAM_10..63`.
- All 6 Pblocks then found their banks.

## Card: build 2 (vck, 0000:c1:00.1, XRT 2.18) — 3/3 PASS

`bash pl/synth/density_kernel/run_card.sh`: 3 runs per design, each checked against sw_flat after 30
iterations at grid 1024.

| check, every run | mgc_fft_a | adaptec1 | bigblue4 |
|---|---|---|---|
| movable slots / slow | 61,568 / 0 | 370,971 / 521 | 5,054,762 / 74 |
| rho, bit-exact (of 1,048,576 bins) | 0 differ | 0 | 0 |
| field rel_rms Ex/Ey (bound 2e-5) | 2.886e-7 / 2.008e-7 | 2.469e-7 / 2.339e-7 | 2.334e-7 / 2.481e-7 |
| gather x and y on the device's field, bit-exact | 0 differ | 0 | 0 |
| force rel_rms x/y vs sw_flat (bound 2e-5) | 2.535e-7 / 1.546e-7 | 1.577e-7 / 1.703e-7 | 1.545e-7 / 1.635e-7 |
| every launch finished | yes | yes | yes |

The accuracy numbers are identical on all 3 runs of each design.

**Time per stage, ms** (range over the 3 runs):

| stage | mgc_fft_a | adaptec1 | bigblue4 |
|---|---|---|---|
| deposit | 0.92–0.96 | 1.35–1.37 | 7.01–7.05 |
| field (AIE FFT) | 2.64–2.65 | 2.64–2.65 | 2.63–2.64 |
| gather x | 0.46–0.47 | 1.29–1.30 | 6.36 |
| gather y | 0.46–0.47 | 1.30–1.31 | 6.36–6.37 |
| **chain total** | **4.49–4.52** | **6.59–6.62** | **22.36–22.41** |

- The field takes the same time on every design: it depends only on the grid.
- The deposit and the gather scale with the number of slots: bigblue4 has 82× fft_a's slots and takes 7.6× the
  deposit time and 14× the gather time.
- The slow slots cost little at these counts: adaptec1 has 521 and still gathers in 1.3 ms.

## The gather deadlock (found on build 1, fixed in `bc4eace`)

**Build 1 on the card** (`build/density_kernel/hw_v1`, routed WNS 0.000 on both clocks):
- mgc_fft_a passed on all 3 runs, with the same accuracy as above; the chain took 4.40 ms warm.
- adaptec1: deposit 1.34 ms and field 2.63 ms finished; both gathers did not finish within 10 s.
- bigblue4: the same; the gathers hung.
  - Its deposit also looked hung in the first runs. That was fallout: a hung CU stays busy into the next process,
    because the same xclbin is not reloaded.
  - `xbutil reset` cleared it, and `density_chain.sh` now resets the card after a hang.

**The bug:**
- `slow_feeder` was a single process. It wrote the 4 per-lane slow-force FIFOs (depth 4) in slot order.
- One lane's FIFO could fill with slots the walk had not reached yet, while `gather_prepare` waited on another lane:
  - either for that lane's next entry,
  - or for an empty lane's first read, its sentinel, which the single feeder writes last.
- C simulation never fills a FIFO, so the offline gate passed; fft_a has no slow slots, so it passed on the card.

**The fix:**
- `slow_forces` (before the dataflow region) splits the forces into four per-lane lists, each in its own URAM array
  of SLOW_MAX entries.
- Four `slow_feeder` processes stream them, one per lane.
- A full lane can now only stall its own feeder.

**Evidence** (`pl/synth/density_force_CU/cosim/gather_cosim_tb.cpp`, which gains the pattern: 13 slow slots, a
lane-0 run, an empty lane):
- **Old feeder:** `DEADLOCK DETECTED at 15394000 ns`. `slow_lane_FIFO_0` is full; `gather_prepare` is blocked
  on an empty `slow_lane_FIFO_2`.
- **New feeders:** co-sim PASS, 0 of 512 forces differ, 13 of 13 slow slots walked.
- **Card, build 2:** adaptec1 and bigblue4 gather bit-exact, as above.

The bench's old 4 slow slots could never fill a lane's FIFO. That is why the earlier co-sim missed the bug.

## Regression, after the last change

- `make -C pl test`: 8/8.
- `make -C host/sw_flat check-density-chain`: 3/3.
- `vck5000 make test-regress`: PASS. It was run as `bash test/regress/run_regress.sh`, because this worktree's
  copy has lost its exec bit (a mode-only change that predates this work).

## Not covered

- **The overflow excess** is not checked on the card. It is an s_axilite output that XRT can't read on this
  platform; the deposit's rho is checked on the card, the excess only offline.
- **The density_CU co-sim bench** (`pl/synth/density_CU/cosim`) still declares the old top signature, without
  `mode` or the gather. That predates this work.
- **The chain is called once per check, not inside a placement loop.** The host moves positions in and forces out
  each call; per-iteration integration is the next stage of #45.
