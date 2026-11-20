# REPORT #45: the field solve's pre/post-processing on the PL, `efield_CU` (2026-11-19)

Branch `claude/field-pl-eefc22` (from `pl_algo` c2522b8). Not pushed, not merged. `top.cpp`, `tasks.md`, `summary.md`
untouched. The AIE interface spec for Geert is [[EXPLAINER_45_aie_fft_interface_20261119.md]].

## Answer
**It routes alone at 250 MHz with margin, but it does not fit beside the other three CUs.** Alone, `efield_CU`
is 44.1 K LUT, 41.0 K FF, 120 DSP, 248.5 BRAM tiles and 0 URAM, in **11,547 slices**. The full one-kernel top
(`ft_pb`, HANDOFF_45_full_top_20261117 §4.1) already uses 99,981 of 112,480 slices and misses 250 MHz by
0.551 ns at congestion level 6 to 7. That leaves **12,499 slices**: adding the field solve would put the die at
**98.9 % of slices**, so it would not route there. By count, the other resources would fit: BRAM 248.5 of
~366 RAMB36 left (68 % of the remainder, tight), DSP 120 of 916 left, URAM 0 of 79 left. The binding resource is
slices (routing area), the same one that already stops the top.

**Budget assumed** (VC1902 minus the routed `ft_pb` kernel): 12,499 slices, ~423 K LUT by count but slice-bound,
916 DSP, 79 URAM, ~366 RAMB36-eq (967 − the kernel's 427 RAMB36 + 348 RAMB18; shell BRAM not subtracted, so this
is an upper bound).

**Smallest version, and what it costs** (estimates from the per-process split below; none built):

| change | saves (est.) | cost |
|---|---|---|
| A. spectral scaling's 16 float dividers → reciprocal on DSP (seed table + Newton), or the scaling moved to the AIE | most of load_band's ~28 K LUT synth (16 `fdiv` cores): ~15-20 K LUT, ~2-3 K slices; +~50 DSP for A on PL | no longer rounds exactly as field_solve (tolerance anyway); AIE option needs Geert |
| B. row buffer packed (256-deep banks sit in 512-deep RAMB18: pack two frames per bank) | ~128 RAMB18 = 64 RAMB36 | none in time; more address muxing |
| C. band of 16 rows instead of 32 | ~half the BRAM (~120 tiles) | transposed writes become one 64-byte beat per column instead of two |
| D. 4 lanes instead of 8 | send/recv ~half: ~2 K LUT, 36 DSP | PL floor per pass doubles (send 4,096 cycles per band); AIE-bound time doubles: **3.6 → 7.2 ms** at cascade 1 |
| E. one pass type at a time | nothing | the module already time-shares one datapath across all six passes |

**Built (8885f8d, Mark 2026-11-19): A as "8 shared dividers", not reciprocal.** Passes 3 and 5 take two cycles a
beat in `load_band` with 8 `fdiv` cores instead of 16; the other four passes are unchanged. The DDR read moved into
its own process `read_band` (a conditional read lost the 2,048-beat burst, HLS 214-232; restored). Still
bit-identical to `field_solve`'s rounding (`make -C pl test` 8/8 with a 4th mutant on the half-beat index;
`check-efield` 3/3, rel_rms unchanged). Vivado OOC synth (`build02:/pub/scratch/msears/ef_v3`):

| | LUT | FF | DSP | RAMB18 | OOC period |
|---|---|---|---|---|---|
| before (`ef_v2`) | 48,792 | 37,173 | 120 | 497 | 3.485 ns |
| **8 dividers (`ef_v3`)** | **37,765** | 31,742 | **96** | 469 | 3.485 ns |
| `load_band` alone | 27,652 → 15,142 | | 48 → 24 | 56 → 16 | |

−11.0 K LUT (−23 %). **Routed alone at 250 MHz (`build02:/pub/scratch/msears/ef_v3r`, 2026-11-20): WNS +0.034 ns,
WHS +0.011 ns, 0 failing endpoints (21 within 0.1 ns, worst in `load_band`'s pipeline control), 35,733 LUT, 33,628 FF,
96 DSP, 234.5 BRAM tiles, 0 URAM, 9,347 slices** (`ef_v2`: 11,547 slices, +0.072 ns), no congestion window above
level 5. Meow. Time: the two scaling
passes now cost 4,096 cycles a band, PL per iteration 1.70 → ~2.24 ms; free against the AIE at cascade 1
(0.60 ms per pass), +~0.35 ms per iteration at cascade 3 (0.39 ms per pass). Separately, C-synth reports **no burst
on the transposed write** (`write_beats`, 214-229, also before this change); its DDR efficiency is unmeasured.
Meow.

A + B is the smallest version worth building: roughly 25-30 K LUT and ~180 RAMB36, perhaps ~8-9 K slices, at no
time cost. It still does not fit a top at 88.9 % of slices; the field solve needs the top to shrink first (the
top's own routing problem), or a second kernel / time-shared region. **Decision for Mark** (open question).

## Time per iteration (six passes)
| bound | per pass | six passes | basis |
|---|---|---|---|
| PL datapath (C-synth, AIE as an ideal stream) | 70,925 cycles | **1.70 ms** | 32 bands × ~2,050 cycles + fill; every process II = 1 |
| DDR | ~0.32 ms read + overlapped write | ~2.0 ms | 4 MB read at the measured 13.1-13.6 GB/s per port; write is 2-beat bursts at a 4 KB stride, efficiency not measured |
| AIE FFT, cascade 1 | 128 frames per lane × 4.68 µs | **3.6 ms** | aiesimulator 2026-11-02, AIE clock unconfirmed |
| AIE FFT, cascade 3 (Geert's) | 128 × 3.03 µs | 2.3 ms | same |

So the field solve is **AIE-bound at 2.3-3.6 ms per iteration**, DDR next at ~2 ms. For scale, on bigblue4:
`hpwl_gradient_CU` 4.67 ms per axis on the card; the update's DDR floor ~8.6 ms
(REPORT_45_ddr_bandwidth_20261102). The field solve does not depend on the design size (grid 1024 always).

## Measured size next to the other CUs
| CU | LUT | FF | DSP | RAMB36 / RAMB18 | URAM | WNS at 250 MHz | source |
|---|---|---|---|---|---|---|---|
| **efield_CU, routed alone** (`ef_v2`) | **44,147** | **40,964** | **120** | 92 / 313 (248.5 tiles) | **0** | **+0.072 ns**, 0 failing, 4 under 0.1 ns, WHS +0.014 | this report |
| efield_CU, Vivado OOC synth | 48,792 | 37,173 | 120 | 497 RAMB18 | 0 | post-synth 3.485 ns | `ef_v2` export_syn.rpt |
| hpwl_gradient_CU (R24n36) | 129,554 | 132,809 | 288 | 120 / 67 | 256 | in full top | `ft_pb` |
| bin_density (deposit) | 115,760 | 153,439 | 238 | 0 / 71 | (rho 128) | in full top | `ft_pb` |
| gather (density_force) | 63,141 + 7,927 slow | 89,413 + 12,855 | 220 + 18 | 12 / 64 | | in full top | `ft_pb` |
| update step + combine | 70,842 + 35,629 | 117,317 + 62,538 | 160 + 120 | 8 / 0 | 0 | in full top | `ft_pb` |
| **full top kernel** | 476,750 | 638,370 | 1,052 | 427 / 348 | 384 | **−0.551 ns**, 88,960 failing | `ft_pb` |

**efield_CU routed alone:** 11,547 slices (10.3 %); congestion: router initial estimate global 16×16 north
(0.84 % of tiles), long 16×16 (1.79 %), i.e. level 4 in a few tiles, against level 6 to 7 for the full top. Worst
path: `load_band` clock-enable replica → a `rows_BRAM` bank's data input, 4 levels, 86 % route delay.
Per process (Vivado synth): load_band 27.7 K LUT / 48 DSP / 56 RAMB18 (the 16 dividers, the reorder muxes, ω
ROMs); send_band 3.2 K / 40; recv_band 0.5 K / 32; write_band 0.3 K / 0; buffers 384 RAMB18 (rows 256, band 128);
m_axi 3.5 K LUT, 45 RAMB18.

Run: `build02:/pub/scratch/msears/ef_v2` (source 3ce182d): `ef.txt`, `ef.util`, `ef.hier`, `ef.timing`,
`ef.congestion`, `export_syn.rpt`, `efield_CU_top_csynth.rpt`. The link carries a 16-stream `fft_loopback` kernel in
place of the AIE (not counted above).

## The module
`pl/src/modules/efield_CU.hpp`, `efield_CU` (the primary output is the electric field; sw_flat calls it `efield`).
One datapath, time-shared by six passes:

| pass | reads | transform along rows | writes (transposed) |
|---|---|---|---|
| 1 | RHO | DCT | SCRATCH |
| 2 | SCRATCH | DCT | EY (holds A = a_uv until pass 5) |
| 3 | EY, scaled by w_u / (w_u² + w_v²) on load | IDCT | SCRATCH |
| 4 | SCRATCH | IDXST | EX |
| 5 | EY, scaled by w_v / (w_u² + w_v²) on load | IDXST | SCRATCH |
| 6 | SCRATCH | IDCT | EY |

- **DDR in / out:** one 16 MB buffer `field_DDR` = RHO | SCRATCH | EX | EY, each 1024 × 1024 float in
  `bin_density_CU`'s `rho_DDR` / `density_force_CU`'s field layout ([col][row], 16 rows a beat). One read and one
  write m_axi port on that buffer, so the passes differ only in offsets. The AIE lanes are 16 AXI streams.
- **Per band of 32 rows**, a DATAFLOW of four processes at one beat per cycle: `load_band` (DDR → rows in frame
  order, the Makhoul shuffle / IDXST reversal done here, scaling on passes 3 / 5), `send_band` (twiddles, one beat
  to each of 8 lanes per cycle), `recv_band` (twiddle + real part / unshuffle / sign flip), `write_band` (corner turn,
  one 512-bit beat per cycle). Both buffers ping-pong.
- **Spectral scaling** is field_solve's own float sequence `(a·fs·w)/(w_u·w_u + w_v·w_v)`, the forward DCTs' 1/N
  each moved into `fs = 1/N²`: a power of two commutes with float rounding, so this step rounds as the golden.
- ROMs (twiddles, ω, ω²) are generated decimal constants (`efield/gen_efield_tables.py`), bit-checked in the harness.

**Kept from the legacy `dct_transpose_pass`** (verified there): the DCT / IDCT / IDXST pre/post recipes, the fused
corner turn, 8 lanes interleaved per beat, one twiddle lookup per beat shared by the lanes. **Changed:** send and recv
are separate processes (legacy sent 8 frames, then read them back, idling the AIE); the row buffer holds a band, in
frame order (load does the reorder, so every bank is simple dual port, 32-bit); constant ROMs instead of
`cosf`/`sinf` cores; 1/N moved into the scaling; the spectral scaling fused into the inverse passes' load (legacy had a
separate MODE_SPECTRAL pass over DDR); the transposed write is a 512-bit beat per cycle; recv issues exactly two
stores per lane per beat.

## What is verified
| gate | what | result |
|---|---|---|
| `make -C pl test` → `efield_CU_test` | ROMs bit-exact; Ex, Ey vs field_solve's sequence of sw_only's own `DCT_fft`/`IDCT_fft`/`IDXST_fft` (DCT.cpp, linked) on 2 synthetic maps; stream protocol (768 frames per lane, TKEEP, TLAST = 0, nothing left over) | double FFT stand-in rel_rms **7.0e-8 .. 1.08e-7** (bound 1e-6); float stand-in **2.2e-7 .. 1.67e-6** (bound 2e-5) |
| `make -C pl test` → `efield_mutants` | DCT twiddle sign flipped; IDXST sign flip removed; transpose one column off | all 3 caught (rel_rms 0.48, 1.41, 780) |
| `make -C host/sw_flat check-efield` | vs **`Placer::field_solve` itself**, rho from `deposit_fixed_point` after 30 iterations at grid 1024 | 3 / 3 PASS, below |
| `make -C host/sw_flat check-placer` | after adding `grid_row_cap` (default on) | bit-identical, 2 / 2 |
| C-synth (250 MHz) | every loop | II = 1, 1.70 ms per iteration |
| Vivado OOC synth / routed alone | timing at 250 MHz | met: 3.485 ns / WNS +0.072 ns |

| design (grid 1024, 30 iterations) | double FFT: Ex / Ey | float FFT: Ex / Ey |
|---|---|---|
| mgc_fft_a | 1.07e-7 / 8.7e-8 | 1.82e-7 / 1.85e-7 |
| adaptec1 | 9.4e-8 / 1.18e-7 | 2.03e-7 / 2.15e-7 |
| bigblue4 | 7.9e-8 / 7.5e-8 | 2.26e-7 / 2.28e-7 |

The double stand-in measures the PL's own error (float twiddles and intermediates); the float stand-in is a radix-2
cfloat FFT, an approximation of what a single-precision AIE adds (DSPLib's radix and twiddles differ). Both are ~4
orders under the 1e-3 the legacy card test used. The rho maps come from sw_flat in the same process, not from dump
files, so the golden is the real `Placer::field_solve` (the `check-density-force` pattern).

**Not verified:** anything with the real AIE (no card, no Geert graph; the first-frame failure stands); RTL co-sim
and sw_emu of `efield_CU`; the DDR rate of the 2-beat transposed writes; integration with `top.cpp` (not touched,
by design); the error of DSPLib's own float FFT.

## Deviations and things to know
- **sw_flat caps the grid at the row count** (adaptec1 and mgc_fft_a get 512). Added `PlacerConfig::grid_row_cap`
  (default true, no TOML key) so `check-efield` can run at 1024. Mark's "grid 1024 for every design" will need it off
  in the integrated flow.
- **First version's BRAM:** Vivado put the first row buffer at 778 RAMB18 (64-bit pair banks read twice per cycle are
  true dual port, max 36 bits a port, 25 % depth). Fixed by doing the reorder in load (3ce182d): 497 RAMB18.
- **Standalone link:** v++ refuses a stream_connect from an instance to itself (CFGEN 83-2202), so the routed build has
  a `fft_loopback` kernel; `*.cfg` is gitignored, so the link config is `loopback.ini`. The repo's `analyze.tcl`
  looks for a `*clkout1*` clock this link lacks; `analyze_efield.tcl` reports by kernel cell.
- C-synth's estimate (14.7 K LUT datapath, 392 RAMB18) was low by 3× LUT and ~0.6× BRAM against Vivado: quote the
  routed numbers.

## Open questions
- **Mark:** where the field solve goes, given the top has no slices left: shrink the top first, a separate kernel, or
  the A + B small version (and whether dropping exact spectral rounding for DSP reciprocals is acceptable).
- **Mark / Geert:** the EXPLAINER's Q1-Q6 (TLAST, buffering, run model under XRT 2.18, FFT rate and cascade, the
  first-frame failure, two real rows per FFT).
