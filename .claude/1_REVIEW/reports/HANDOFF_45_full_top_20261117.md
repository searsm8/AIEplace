# HANDOFF #45 — the full top: three compute units in one kernel (2026-11-17)

Running draft; becomes `REPORT_45_full_top_<date>.md` when the work closes. Branch `claude/top-full-65b8c1`
(fast-forwarded to `pl_algo` c536949). Not pushed, not merged. Meow.

Parents: [[REPORT_45_top_ports_timing_20261110.md]] (the partial top: 24 bundles, routed 0 failing),
[[REPORT_45_cu_r24_20261112.md]] (R24n36 gradient CU), [[HANDOFF_48_bin_density_routed_20261112.md]] (deposit + gather,
routed with Pblocks), [[REPORT_45_xrt_host_loop_20261110.md]] (device_loop).

## Brief, in order
1. Plan the top (this section 1): call sequence, bundles, scalars, resource sum, float vs R24n36.
2. Model-level integration: `top.cpp` + `check-top` bit-exact with the field ON vs sw_flat's device-arithmetic golden on
   mgc_fft_a, mgc_pci_bridge32_b, adaptec1, bigblue3, bigblue4, >= 30 iterations incl. initialization, mutants caught;
   field-off gates still pass.
3. Host loop: `device_loop` sends the fixed tables and scalars, drives deposit / overflow / gather, field on the host;
   `check-device-loop BACKEND=model` bit-exact; struct arguments split into scalars; sw_emu if the server answers.
4. C-synth the top; route at 250 MHz on build02 with the bank-column Pblocks and post-route phys_opt.
5. If it does not close: which CU boundary or shared structure, and the cheapest remedies, one per build.

## 1. The plan

### 1.1 One iteration on the device
sw_flat's iteration (`Placer::run`, field on): gradient, deposit + field solve, then `iteration_update` (record,
schedule, stop test, borrowed merge, combine with the lambda the force was formed with, BB step), then the next step.
The field solve is on the host until the AI Engine FFT lands, so an iteration is **two launches**:

| launch | phases (top's `phase_mask`) | reads | writes | golden it replaces |
|---|---|---|---|---|
| A | STEP, HPWL x, HPWL y, DEPOSIT | cur state, records, tables, fixed base | next state (node, probe, WL gradient), rho, excess, HPWL totals, STEP norms | `take_step`, `compute_hpwl_partials`, `deposit_fixed_point` |
| (host) | | rho (4 MB at grid 1024) | field x, y (8 MB) | `field_solve`; meanwhile record / schedule / stop test from HPWL + excess |
| B | GATHER x, COMBINE x, GATHER y, COMBINE y | field, next probe, next gradient | force x / y, combined gradient, COMBINE norms | `separable_force` inside `combine_gradients(force_lambda)` |

Order inside B follows Mark's 2026-11-06 decision (COMBINE one axis per call, so each axis's gather precedes it). GATHER
uses `force_lambda` = density_weight **before** `update_schedule` moves it, which the host knows after launch A.
Phase order is fixed (STEP < HPWL x < HPWL y < DEPOSIT < GATHER x < COMBINE x < GATHER y < COMBINE y); the mask picks
which run, so the field-off loop keeps its one launch (STEP, HPWL, COMBINE, no density) and initialization can run
GATHER alone (below).

**Initialization** (golden `Placer::initialization`): I1 = HPWL x, y + DEPOSIT; host field; then lambda_0. The golden's
`initialize_density_weight` sums |gx| + |gy| per slot (and |Fx| + |Fy| at lambda = 1), while COMBINE sums each axis
separately, so COMBINE's norms cannot give lambda_0's bits. **Conservative choice (no golden change):** once, at
initialization, the host reads back the merged WL gradient (a COMBINE with a zero force into a scratch buffer) and the
lambda = 1 forces (GATHER x, y alone) and runs the golden's own sum. Then GATHER + COMBINE at lambda_0 is
`estimate_initial_step`'s first `combine_gradients`. *Open question for Mark:* make lambda_0's L1s per-axis under
`combine = "per_axis"` (a golden change), which would let the device's norms give lambda_0 and drop the one-time read-back.

### 1.2 Ports: 24 bundles, none added
The ports report ruled out cutting bundles (fewer, shared adapters raised congestion). The density CU's arrays ride
bundles that are idle in its phases; one burst-critical stream per bundle per phase, as in `bin_density_CU_top`.

| bundle | partial top | added for DEPOSIT / GATHER | width |
|---|---|---|---|
| gmem0 | chunks, owners | slow_slots, footprints (small tables, read once per region) | narrow |
| gmem3 / gmem4 | force_x, records / force_y, records_b | force_x / force_y now **written** by GATHER x / y (slot-addressed, COMBINE's walk) | 512 |
| gmem11 | next_node_x (W, STEP) | fixed_base (R, load), rho (W, drain), field x then y (R, load) | 512 |
| gmem13 / gmem14 | next_probe_x / y | DEPOSIT's and GATHER's positions (same arguments, no alias) | 512 |
| gmem18 | slot_words (STEP) | footprint_idx (R, the walk's third stream) | 512 |
| gmem22 | norms, hpwl_totals | overflow_excess (uint64) | narrow |

Traffic added per iteration, bigblue4 (5.50 M slots = 344 K beats x 64 B = 22 MB per slot array): DEPOSIT 3 x 22 MB
(x, y, idx) + 4 MB base + 4 MB rho; GATHER per axis 3 x 22 MB + 4 MB field + ~20 MB forces; host link 4 MB down, 8 MB up.

### 1.3 Scalar interface: no struct arguments
sw_emu (2022.2) cannot pass a by-value struct (REPORT_45_xrt_host_loop), and the interface is changing anyway, so:
- `step_scalars` -> `step_length, momentum_coeff, lambda_area_coef, precond_enabled, step_from_norms`; the unread
  `combine_scalars` is dropped. top builds the `UpdateScalars` for `update_step_CU` itself.
- `-DPL_WA_FIXED`: `wa_scalars` -> `lut_mult_lo, lut_shift, d_sat, d_shift, pos_frac`, likewise.
- `first_phase, end_phase` -> `phase_mask`.
- density: `grid_bins, bin_w, bin_h, inv_bin_w, inv_bin_h, fixed_scale, rho_unit, overflow_cap, num_slot_beats,
  num_cell_beats, num_slow_cells, num_slow, num_footprints, force_lambda`.
All design-fixed except `force_lambda` (per launch B) and the existing per-iteration gamma / step scalars.

### 1.4 Resource sum from the measured per-CU builds (routed, kernel cells)
| CU (build) | LUT | FF | DSP | URAM | BRAM (RAMB36 eq.) | source |
|---|---:|---:|---:|---:|---:|---|
| hpwl_gradient_CU R24n36 (r24_C_250) | 140.7 K | 142.9 K | 288 | 256 | 198 (162 + 73/2) | REPORT_45_cu_r24 §4 |
| update_step + update_combine (partial top w2 minus float V5b) | ~141 K | ~244 K | ~410 | 0 | ~315 | ports report w2 (281.8 K / 443.2 K / 490 tiles) − V5b; DSP from the partial top's Vivado split |
| bin_density_CU + density_force_CU (bd_gather_pb4) | 186.7 K | 218.3 K | 501 | 128 | 134 | HANDOFF_48 §6 |
| **sum** | **~468 K** | **~605 K** | **~1,200** | **384** | **~647** | |
| VC1902 | 899,840 | 1,799,680 | 1,968 | 463 | 967 | |
| **share** | **52 %** | **34 %** | **61 %** | **83 %** | **67 %** | |

Reading: no resource is over, but **URAM at 83 % is the tightest**, and it interacts with the floorplan: the density
Pblocks hold its 128 URAMs to six clock regions, while the gradient CU's 256 URAMs must fit around them. LUT at 52 % is
well above anything routed so far (the partial top was 31 %, failing until w2); every CU alone sits at congestion 5 with
~0 slack. Expect the full top to be congestion-limited, not area-limited.

### 1.5 Float or R24n36
**R24n36** for the routed top: 538 fewer DSP than float and the same 256 URAM; float would put DSP at ~88 %.
**Decided by Mark 2026-11-19: R24n36 is the default build** (flipped on this branch, section 5). Float is the opt-in:
`make -C pl xclbin WA_FLOAT=1` (into `build/..._float/`) and the `-float` check targets. Until that flip the default
was float and R24n36 was `WA_FIXED=1` / the `-fixed` targets, the names the progress log below uses.

## 2. Model-level integration (g++)
**Code.**
- `pl/src/top.cpp`: the four CUs, `phase_mask`, every scalar its own argument (1.3), 24 bundles (1.2). One static
  `rho_URAM` (64 banks) shared by DEPOSIT and GATHER, as `bin_density_CU_top`.
- `pl/src/modules/density_force_CU.hpp`: `density_force_slots` = the gather writing each force beat at its own slot
  (COMBINE reads force_x / force_y with its other slot arrays). The walk's segments are read once before the region
  (`chunks` may have one reader inside it); `GATHER_CHUNKS_MAX` = 32, hosts refuse more (bigblue4 has 3).
- `pl/src/modules/bin_density_CU.hpp`: its `hls::stream` shim stands aside under `PL_TIER1_STUB` (the g++ hosts
  include both). No datapath change in either density file.
- `host/sw_flat/placer`: `field_solve(density, field) const` and `initialize_density_weight(forces)`, extract-only
  refactors so a host can feed the device's rho and forces into the golden's own code.
- `pl/Makefile`: the sw_emu struct-flattening `sed` is gone (no struct arguments left).

**Gate: `make -C host/sw_flat check-top-full`** (R24n36; `check-top-full-float` the float CU): `top_check.sh` with
`FIELD=on`. Per iteration, both launches and the host's field solve between them, from iteration 1, 30 launches:
[S] STEP, [H] HPWL, **[R] rho every bin + the overflow excess**, **[F] the field solved from the device's rho equal to
the placer's efield**, **[G] every movable slot's force, both axes**, [C] COMBINE gradients and norms. Host mutants
(`TOP_MUTANT`): `stale_field` (last iteration's field left in the buffer), `lambda_after_schedule` (the gather's
lambda taken after `update_schedule`), `swap_field_axes`.

## 3. Host loop
`host/sw_flat/device_loop.{hpp,cpp}`: field on = PHASES_A, host field solve (rho back, E down), schedule, PHASES_B;
field off = the partial top's one launch, unchanged. R24n36 built as `device_loop_check_fixed` / `_fixed_xrt`
(fixed tables and five scalars per launch from `wa_fixed_device.hpp`). Initialization with the field on: HPWL + DEPOSIT,
field, lambda_0 by the one-time read-back (1.1), GATHER + COMBINE at lambda_0, the trial step (A, field, B), restore,
step 1. Positions come back only when a best-solution snapshot can fire (overflow < 5 x threshold, a superset of
`record_iteration_results`' conditions); the host deposit is gone with the field on. New mutant `lambda_after_schedule`.
`make check-device-loop BACKEND=model WA_ARITH=fixed FIELD=on DESIGNS=...`.

## 4. C-synthesis and the routed link
**C-synth, R24n36, 2.5 ns (local WSL, a00cb53, 62 min; `pl/synth/top/synth_check.tcl` with `WA_FIXED=1`):** estimate
**3.004 ns** (the gradient CU's own figure, as alone), 24 m_axi bundles. Totals: BRAM18 700, DSP **1,054**, FF 895 K,
LUT **972 K (108 %)**, URAM 256. The LUT figure is C-synth's, which ran ~2x the routed value on every CU measured
(density 517 K -> 258 K, partial top 595 K -> 282 K), consistent with the ~468 K routed estimate in 1.4; the URAM count
undercounts the gradient CU's slot arrays (HLS 64 for Vivado's 256, as in the partial top), so ~384 is expected after
Vivado. II: every datapath loop II = 1; only table loads miss it (`deal_table`, `gather_table`, `load_table`,
`read_segments`, `segment_source_loop` x 4: narrow struct reads once per region or per segment, tens to hundreds of
cycles) and `slow_tiles` (as alone).

**Pblocks for the top:** `pl/synth/top/pblocks.tcl`, the density kernel's regions and URAM-only rule, with the top's
bank instance names (bank 0 `rho_URAM_U`, 1..9 `rho_URAM_39_U`..`_47_U`, 10..63 `p_ZZ3topE8rho_URAM_<b>_U`, from top.v);
it stops the build if a region finds the wrong count. **Link flow:** `pl/synth/top/route/send.sh <run>` (from the
worktree root, `GIT_DIR` set) -> `build.sh` on build02: `make -C pl xclbin KERNEL=top WA_FIXED=1 TARGET=hw`, HLS 400 MHz,
link 250 MHz, `no_bufg.tcl`, no frequency scaling; `PBLOCKS=1`, `POST_PHYS_OPT=1`; then bin_density_CU's `analyze.tcl`
on the kernel `top_1`.

### 4.1 Routed at 250 MHz: does not close (9328774, R24n36, HLS 400 MHz, post-route phys_opt AggressiveExplore)

| run | Pblocks | WNS (ns) | failing endpoints | TNS (ns) | endpoints < 0.1 ns | WHS | xclbin |
|---|---|---|---|---|---|---|---|
| `ft_pb` | density URAM banks | **-0.551** (~220 MHz) | 88,960 | -17,741 | 122,151 | 0.000 | written (no timing check) |
| `ft_nopb` | none | -1.004 | | | | | **none: one unrouted net** (`reset_controllers/pipereg_kernel0` Q[0], DRC RTSTAT-5 partial antenna) |

Both: placer "highly congested"; router initial estimate global/short level 6 (64x64), timing level 7 (128x128),
"congestion is preventing the router from routing all nets" (routability put before timing). `ft_pb` initial-route WNS
was -0.112; rip-up and reroute for routability took it to -0.551. Slices 99,981 / 112,480 (**88.9 %**) for 52.98 % LUT
and 35.5 % FF: the die is full by slice, not by LUT. Run time ~13 h each (place 2 h 42, route ~9 h).

**Utilization by CU (`ft_pb`, routed kernel cells):**

| CU | LUT | FF | RAMB36 | RAMB18 | URAM | DSP |
|---|---|---|---|---|---|---|
| hpwl_gradient_CU (R24n36) | 129,554 | 132,809 | 120 | 67 | 256 | 288 |
| bin_density (deposit) | 115,760 | 153,439 | 0 | 71 | 0 | 238 |
| step_pass | 70,842 | 117,317 | 4 | 0 | 0 | 160 |
| gather_region_slots | 63,141 | 89,413 | 12 | 64 | 0 | 220 |
| combine_pass | 35,629 | 62,538 | 4 | 0 | 0 | 120 |
| slow_forces | 7,927 | 12,855 | 0 | 0 | 0 | 18 |
| 24 m_axi adapters | ~40 K (1.0..2.5 K each) | ~55 K | 207 (read+write 15, read-only 7, write-only 8, narrow 0..1) | 17 | | |
| kernel total | 476,750 (53.0 %) | 638,370 (35.5 %) | 427 | 348 | 384 (bank URAMs: rho 128) | 1,052 |

The sum is close to the plan in 1.4 (~468 K LUT, ~605 K FF, 384 URAM); DSP 1,052 against ~1,200 planned.

**Failing endpoints by CU (endpoint's CU, `near.csv`):** gather_region_slots 26,342 (worst -0.551), step_pass 23,230
(-0.551), hpwl_gradient_CU 11,469 (-0.550), bin_density 10,990 (-0.551), combine_pass 5,433 (-0.550), slow_forces 1,744,
m_axi adapters and control a few hundred each, all near -0.53. Every CU fails by the same amount: no one CU or
boundary is responsible. 28 K of 122 K near paths cross a CU boundary, nearly all m_axi adapter -> CU (gmem19 -> step
4,605, gmem0 -> combine 2,273, gmem1 -> step 2,034, control -> step 1,534). Worst path: inside the gather
(`gather_columns` lane register -> fmadd DSP, 3 levels, 79 % route delay).

**Congestion windows (placer final, `worst.txt.congestion`):** gather's `gather_passes` pipeline is the largest share in
every level-6 global window (31..40 %) and in the level-5 West window (68 %); then bin_density's `drain` (11..15 %),
deposit `deal_slots`/`drain_banks`, step's `send_beats` (East level 5, 35 %), combine. The windows centre on the URAM
column region (URAM 100 %, RAMB 81..100 % in the window), i.e. where the Pblocks hold the density banks.

**Verdict:** the full top does not route at 250 MHz (best -0.551 ns, ~220 MHz). The cause is die-wide congestion,
largest at the density banks' URAM columns where the gather and the deposit drain meet, not one CU's internal path.
The bank Pblocks are necessary (without them: -1.004 and an unrouted net) but not sufficient.

### 4.2 Die view of `ft_pb`: each CU is stretched across the die

Image: `.claude/2_ARTIFACTS/die_45_full_top_ft_pb_20261118.png` (untracked). Tools: `pl/synth/top/route/die_dump.{sh,tcl}`
(one checkpoint open on build02: placement, congestion windows, the worst 5,000 failing paths with start and end
sites) and `die_view.py` (reduce on the server, plot locally). Panels: (a) primitives by CU, (b) primitives per die
cell, (c) the worst 5,000 failing paths drawn start to end.

- **The failing paths are wire.** Of 88,960, median 3 logic levels (2,183 have none); routing is a median 91 % of
  path delay (p10 81 %, p90 95 %), the same in every CU. Worst 5,000: route 3.65 of 3.97 ns median.
- **They are long, and mostly inside one CU.** 3,652 of the worst 5,000 start and end in the same CU; median Manhattan
  length 8,263 RPM units (the kernel spans ~7,400 x ~26,000). Gather -> gather 1,452 paths, median 4,503; gradient ->
  gradient 639, 9,343; deposit -> deposit 429, 10,477; step -> step 570, 8,213; m_axi -> step 608, 9,297.
- **Every CU is smeared over most of the die** (p5..p95 of its cells, RPM): step x 1,921..7,830, y 9,152..26,304;
  combine y 1,600..26,560 (full height); deposit x 1,636..7,320; gradient x 3,601..8,010, y 9,088..26,304. The
  placer interleaved the CUs in vertical strips along the URAM/DSP/BRAM columns rather than giving each a region.
- **Crowding is even** (panel b): no hot spot, just a full die (slices 88.9 %). The level 5..6 windows sit over the
  rho bank Pblocks and the gather beside them.

Reading: a CU that closes alone in a compact region is pulled apart here by the competition for hard-block columns
(URAM 83 %; RAMB36-equivalent ~601 of 967, 62 %, of which ~215 are in the 24 m_axi adapters; DSP 53 %) and by its m_axi NMUs, and its internal
paths become cross-die wires. The fix is placement (one region per CU) or fewer hard blocks, not CU-internal timing.

### 4.3 Remedy: per-CU Pblocks + smaller table adapters (`ft_cu`)

- **m_axi adapters.** Measured per bundle in `ft_pb`: a 512-bit read-only adapter is 7 RAMB36 + 1 RAMB18, write-only 8,
  read+write 15 + 1; the count is set by the 512-bit width (15 RAMB18 per direction), so fewer outstanding reads save
  nothing until the buffer fits LUTRAM (<= 64 deep), which would starve a streamed port (REPORT_45_hpwl_ddr_speed:
  one port gets 12.5..13.6 GB/s with the default 256 beats in flight). Only the table/scalar bundles shrink: gmem0
  (chunks, owners, slow_slots, footprints), gmem19 (slot_table), gmem22 (norms, hpwl_totals, overflow_excess) to
  2 outstanding x 8 beats; expected ~14 RAMB36 freed (C-synth does not count adapter FIFOs: it shows LUT 972 K ->
  964 K only; the routed count is the check). Correction: the adapters total ~207 RAMB36 + 17 RAMB18, not 360.
- **Per-CU Pblocks** (`pl/synth/top/pblocks_cu.tcl`, `PBLOCKS=cu`), split by site type because the gradient's 256
  URAMs plus the 128 banks are 384 of 463 and DSPs exist only in X2..X7 (`route/region_map.tcl` on `ft_pb`):
  banks own their regions' URAM sites; the gradient owns every right-side URAM column (X5/X7/X9, all rows) plus X3Y4
  and X1Y4; each CU owns the logic sites of its rectangle (table in the script). Fit checked before the link with
  `route/pblock_check.tcl` on `ft_pb`'s checkpoint: own-cell LUT gradient 40 %, step 56 %, deposit 66 %, combine 45 %,
  gather 41 %; URAM 256 / 283; DSP worst gather 238 / 332. m_axi adapters, control and top-level float ops float.
- **`ft_cu` (dd9d483) failed at place_design after ~4.5 h: HDPR-18, 200+ cells.** Each density bank's HLS wrapper
  (`rho_URAM_*_U`) holds address-mux LUTs as well as its URAM, and a URAM-only Pblock cannot range a SLICE cell. The
  fit check reported utilization only, so it passed. Fix: the bank Pblocks take only the URAM primitive (the wrapper's
  LUTs float), and `pblock_check.tcl` now runs `report_drc -checks HDPR-18` and exits 1 on any violation.

### 4.4 One-change remedies from `ft_pb`: neither closes

Same source as `ft_pb` (9328774, bank Pblocks, post-route phys_opt AggressiveExplore); one change each. Fmax here is
1 / (period - WNS), the clock the routed netlist would meet; the xclbins were linked with
`skipTimingCheckAndFrequencyScaling=1`, so none is timing-safe at its target.

| run | change | target | WNS (ns) | TNS (ns) | failing endpoints | Fmax |
|---|---|---|---|---|---|---|
| `ft_pb` | (reference) | 250 MHz | -0.551 | -17,741 | 88,960 | 219.7 MHz |
| `ft_pb230` | clock 230 MHz | 230 MHz | -0.465 | -5,613 | 33,079 | 207.8 MHz |
| `ft_pb_spread` | place AltSpreadLogic_high | 250 MHz | -0.583 | -16,585 | 79,558 | 218.2 MHz |

All three report the same congestion (global level 6, timing level 7, Place 46-14 "highly congested"). Lowering the
target 20 MHz bought 0.086 ns of WNS and lost 12 MHz of Fmax: the placer relaxes with the clock, so the netlist is
wire-bound, not clock-bound. Spreading logic is no better. Both point at placement structure, which is what the
per-CU Pblocks (`ft_cu2`, section 4.3) change. `ft_pb230`'s worst path is load_field -> a rho bank's address
register (crosses CUs); `ft_pb_spread`'s is inside bin_density's drain (a CE fanout).

### 4.5 Per-CU Pblocks (`ft_cu2`): placed, router refused (014c877)

`ft_cu2` = `ft_cu` with the bank Pblocks taking only the URAM primitive (HDPR-18 fixed; the fit check now runs it).
R24n36, 250 MHz, HLS 400 MHz. Place completed (Place 46-14 "highly congested"); post-place phys_opt WNS **-0.814**
(estimated, against `ft_pb`'s initial-route -0.112); route_design stopped after 1 h 31 in initial routing:
**`[Route 35-3] Design is not routable as its global congestion level is 6`**; no xclbin, only
`top_wrapper_routed_error.dcp`. Router initial estimate: global SOUTH 128x128 (20.8 % of tiles), long NORTH/SOUTH
128x128 (22.7 / 27.5 %), against 64x64 global in `ft_pb`. Analysis of the checkpoint (build02
`/pub/scratch/msears/ft_cu2/die/`; tools `route/pblock_report.tcl`, `die_dump`, `die_view.py`); image
`.claude/2_ARTIFACTS/die_45_full_top_ft_cu2_20261120.png` (untracked).

- **The Pblocks did what they were meant to.** Each CU is now compact (p5..p95, RPM): combine y 8,512..15,360 (was the
  full height), step y 1,088..7,680, deposit y 1,216..14,592, gather y 16,576..25,984. No CU Pblock is full: own+foreign
  LUT gradient 51 %, step 59 %, deposit 69 %, combine 57 %, gather 49 %; URAM gradient 256 / 283, banks 67..89 %.
- **What did not route is the logic between them.** The level-7 windows (router initial, global SOUTH and long
  NORTH/SOUTH) span INT X13..90, Y70..271: the middle and right of the die, over combine, the gradient and the floating
  logic. Their cells: combine_pass 22 %, the kernel's own top-level cells (`top_1/inst`, not in any CU) 16..17 %,
  deposit 12..21 %. The floating logic (24 m_axi adapters + control: 132,599 primitives; top-level: 23,549) spreads
  over y 7,232..25,472 between CUs that now sit in the corners. Of the worst 2,000 estimated paths (placed, -0.84
  .. -0.43 ns), **1,047 start or end in the m_axi/control/top-level logic** (top-level -> m_axi 489, m_axi -> m_axi
  368, gradient -> m_axi 140, deposit -> m_axi 50); step -> step 602 (the step Pblock X5Y1:X9Y1 is one clock-region
  row, 5 wide); gradient -> gradient 165.
- **Combine's Pblock BRAM is 120 / 120, 116 of them foreign**: floating adapter FIFOs filled the BRAM sites of the
  only Pblock in the middle of the die. Foreign cells in all CU Pblocks: 65 K LUT, 392 RAMB.

**Verdict:** per-CU Pblocks in this layout are worse than `ft_pb` (bank Pblocks only): `ft_pb` routes at -0.551
(219.7 MHz); `ft_cu2` does not route. Pinning the CUs moved the congestion from inside the CUs to between them, where
the unpinned adapters, control and top-level logic, and every CU-to-CU stream, have to cross the die.

### 4.6 What limits the full top, ranked (as of `ft_cu2`)

Best routed result so far: `ft_pb`, -0.551 ns at 250 MHz, **Fmax 219.7 MHz**; not timing-safe (no frequency scaling).
Neither 250 nor 230 MHz is met.

**By CU / structure** (evidence: `ft_pb` failing endpoints and die view, `ft_cu2` congestion and paths):
1. **Die-wide wire length, not one CU.** In `ft_pb` every CU fails by the same -0.55 ns, paths are ~91 % route delay,
   median 3 levels. No CU is the critical one; the die is full by slice (88.9 %) at 53 % LUT.
2. **The shared, unplaced logic: 24 m_axi adapters + control + top-level** (~40 K LUT, ~207 RAMB36 + 17 RAMB18,
   ~156 K primitives). It talks to every CU; it is half of `ft_cu2`'s worst paths and fills combine's BRAM sites.
3. **gather_region_slots** (largest share of `ft_pb`'s level-6 windows, 31..40 %, and the most failing endpoints,
   26,342) and **step_pass** (23,230; in `ft_cu2` its flat one-row Pblock carries 602 of the worst 2,000 paths).
4. **combine_pass as a hub**: smallest CU (36 K LUT) but connected to the gradient, density and step; 22 % of the cells
   in `ft_cu2`'s level-7 windows.
5. hpwl_gradient_CU and bin_density: fail by the same amount but are not the largest share anywhere.

**By hard-block column** (VC1902, `region_map.tcl`):
- **URAM 384 / 463 (83 %)**: gradient 256 + rho banks 128. The gradient alone takes every right-side URAM column (X5,
  X7, X9, all rows), so its Pblock (or its cells, without one) is the full height of the die; the banks hold the
  left URAM columns X1/X3. The tightest resource and the reason no CU can be compact *and* near its URAMs.
- **RAMB ~601 / 967 RAMB36 eq. (62 %)**, ~215 of them in the m_axi adapters (set by the 512-bit width).
- **DSP 1,052 / 1,968 (53 %)**, in columns X2..X7 only; gather's 238 / 332 in its Pblock is the fullest.
- **Slices 88.9 %**: the binding total.

**Remaining remedies, estimated gain** (estimates, not measured unless stated; one build each, ~5..13 h):

| # | remedy | estimated gain | basis / risk |
|---|---|---|---|
| A | **Re-link `ft_pb` at 200 MHz** (no other change) | likely closes at 200 (`ft_pb230` Fmax 207.8 MHz) | measured trend: the netlist relaxes with the clock; below the 230 floor Mark set |
| B | **Per-CU Pblocks + each m_axi adapter pinned in the Pblock of the CU it serves**, combine's Pblock grown | turns `ft_cu2` routable; if CU-internal paths stay compact, better than -0.551, maybe 230..250 | the `ft_cu2` failure is the floating logic (2 above); untested, the CU-to-CU streams still cross |
| C | **Bank-only Pblocks (`ft_pb`) + soft placement of gather/step only** (two Pblocks, the rest free) | 0..0.2 ns over `ft_pb` | gather and step carry most of `ft_pb`'s failing endpoints; fewer constraints than B |
| D | **Fix #3: share step and combine hardware** (restricted files; Mark's call) | frees ~36 K LUT, 120 DSP, removes the hub; ~3..4 % of slices | relieves the slice total (1) and the hub (4); does not touch URAM |
| E | Fewer RAMBs in adapters | ~14 RAMB36 (table bundles, done in `ft_cu2`); more needs LUTRAM-depth buffers that starve streamed ports | small |
| F | Lower the clock target, or AltSpreadLogic | **measured: none** (`ft_pb230` 207.8 MHz, `ft_pb_spread` 218.2) | |

Order to try, cheapest first: A (a safe fallback xclbin now), then B (the one structural fix the data points at),
then D if Mark opens the restricted files.
 (Mark, 2026-11-19)

- `pl/Makefile`: `-DPL_WA_FIXED` unless `WA_FLOAT=1`; default directories `build/$(TARGET)[_top]/`, float
  `build/$(TARGET)[_top]_float/`. `COUNTERS=1` stays float (the counters exist only on the float CU). A `defines.txt`
  stamp in each build directory rebuilds the .xo when the defines change, so a directory built float before the flip
  is not reused as fixed. `WA_FIXED` is gone (was the opt-in).
- `host/sw_flat`: `check-top`, `check-record-stream`, `check-device-loop` (`WA_ARITH ?= fixed`) and `check-top-full`
  run R24n36; `check-top-float`, `check-record-stream-float`, `check-device-loop-float`, `check-top-full-float` the
  float CU. The scripts default to `WA_ARITH=fixed`; `device_loop_check.sh` takes the xclbin from
  `pl/build/$TARGET_top[_float]/`.
- `vck5000/tools/dse.py --placer sw_flat_device`: `wa_arith = "fixed"` at the R24n36 widths (from
  `wa_fixed_quality.R24N36`); `--set sw_flat.wa_arith=float` gets the float CU.
- `pl/synth/top/synth_check.tcl` and `route/build.sh` follow (`WA_FLOAT` / `FLOAT=1` opt in to float).
- **Not changed:** sw_flat's own `wa_arith` default in `setup.cpp` (float; check-placer pins sw_flat to sw_only).
- Gates: see the progress log.

## Progress log
- 2026-11-17 00:00: plan written; baseline `check-top` (field off) 5/5 PASS on c536949.
- 01:30: `top_check` field on, R24n36, mgc_fft_a: PASS 30 launches first try ([R] 65,536 bins, [F] 131,072 values,
  [G] 123,136 forces per iteration, 0 differ). A stray all-44-design run (Makefile `DESIGNS` default) also passed
  adaptec1, adaptec2, adaptec3 before it was stopped. `device_loop` field on, R24n36, mgc_fft_a, 12 iterations incl.
  initialization: PASS. Full gate suite running.
- 03:40 gate suite, all PASS (logs /tmp/tf/gates, WSL): pl test; check-top-full 5/5 + 3 mutants (R24n36) and
  check-top-full-float 5/5 + 3 mutants; check-top / check-top-fixed (field off) 5/5; **check-device-loop BACKEND=model
  WA_ARITH=fixed FIELD=on, 32 iterations incl. initialization: 5/5 bit-exact (fft_a, pci_bridge32_b, adaptec1, bigblue3,
  bigblue4), trace text identical + full device state; mutants no_restore, stale_momentum, skip_swap,
  lambda_after_schedule caught**; float field on (fft_a, bigblue3) PASS; float field off PASS; check-placer 2/2
  bit-identical to sw_only (the placer refactors are extract-only); check-density-force 44/44; check-bin-density 44/44.
- 04:30 **sw_emu through XRT** (`make -C pl xclbin KERNEL=top TARGET=sw_emu WA_FIXED=1`, same source as hw: no struct
  workaround; `check-device-loop BACKEND=xrt TARGET=sw_emu WA_ARITH=fixed FIELD=on`), mgc_fft_a, 12 iterations incl.
  initialization: **PASS bit-exact, 4 mutants caught** (median sw_emu iteration 3.6 s; host field solve 12.5 ms at grid 256).
  Needs PLATFORM_REPO_PATHS=~/xilinx_local/opt/xilinx/platforms and Vitis + XRT sourced (not in a non-login shell).
- 2026-11-19 16:15 `ft_pb230` WNS -0.465 @ 230 MHz, `ft_pb_spread` WNS -0.583 @ 250: section 4.4. `ft_cu2` (014c877)
  first launch failed create_bd at 03:44 (I passed 250 for the Hz argument); relaunched 16:20 at 250 MHz.
- 2026-11-19 01:07 `ft_cu` failed place_design (HDPR-18: bank wrapper LUTs in URAM-only Pblocks). Fixed; section 4.3.
- 2026-11-18 ~20:30 `ft_cu` launched (dd9d483: per-CU Pblocks + small table adapters), 250 MHz, post-route
  phys_opt. Section 4.3.
- 2026-11-18 12:34 `ft_pb` routed: WNS -0.551, 88,960 failing, xclbin written; `ft_nopb` failed DRC (one unrouted net),
  WNS -1.004. Section 4.1. Remedies launched one change each from `ft_pb`: `ft_pb230` (230 MHz) and `ft_pb_spread`
  (place directive AltSpreadLogic_high).
- 04:00 links launched on build02 from 9328774 (250 MHz, HLS 400 MHz, post-route phys_opt): `ft_pb` (Pblocks) and
  `ft_nopb` (no Pblocks, control), /pub/scratch/msears/<run>.
- build02 unreachable (ssh banner timeout) 00:00 .. ~04:00; asked for the tunnel. Local C-synth (R24n36, 2.5 ns) running:
  only small-table loops miss II = 1 (read_segments, gather_table: struct reads on narrow gmem0; slow_tiles as before).
- 2026-11-19/20: R24n36 default flip (section 5), gates (logs /tmp/tf/gates_flip/): PASS `make -C pl test`, `check-top`
  / `-float`, `check-top-full` / `-float`, `check-record-stream` / `-float`, `check-device-loop` model field on (5
  designs, 32 it), `check-device-loop-float` model field on (44), `check-placer`, `check-density-force`,
  `check-bin-density`; `make -C pl xclbin KERNEL=top TARGET=sw_emu` builds `build/sw_emu_top/` with `-DPL_WA_FIXED`;
  `check-device-loop-float BACKEND=xrt` without the float xclbin stops naming `WA_FLOAT=1`. **43/44, not 44:**
  `check-device-loop` model field off and XRT sw_emu field on (all mutants caught) both fail only **mms/newblue3**,
  every state bit-exact device vs sw_flat, on the R24 range check `[W] slot words saturated 0, at risk 15` (a slot
  word's |lane| sum exceeds the word, so a different summation order could saturate). An R24n36 range margin on parked
  MMS, independent of the flip (the old `WA_ARITH=fixed` runs the same arithmetic); widths unchanged (open question 3).
- 2026-11-20: `ft_cu2` (014c877, per-CU Pblocks): placed, post-place WNS -0.814, route_design refused after 1 h 31
  (`Route 35-3`, global congestion 6). Analysis and ranked bottleneck list: sections 4.5, 4.6.

## Open questions for Mark
1. lambda_0 per-axis under `combine = "per_axis"` (golden change) vs the one-time read-back this branch uses.
2. ~~Flip the default build to R24n36?~~ Answered 2026-11-19 (Mark): yes; done in section 5. sw_flat's own `wa_arith`
   default stays float (check-placer pins sw_flat to sw_only).
3. mms/newblue3 has 15 R24n36 slot words "at risk" (no saturation, all state bit-exact). Widen the slot word, or accept
   it while MMS is parked? This branch accepts it.
