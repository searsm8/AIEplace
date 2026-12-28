# journal.md — the dated narrative

Append-only, most-recent-first. This is the **story** of the project: superseded status
snapshots (the retraction trail `summary.md` sheds under its soft cap) and dated notes on how
the numbers and state evolved. Read it chronologically.

Boundary with its neighbours — don't let this become a second history.md:
- **[[summary.md]]** holds only CURRENT state, soft-capped. When a snapshot there is superseded,
  it moves **here** rather than growing a `<details>` inside summary forever.
- **[[history.md]]** is the **task-indexed archive** — full completed-task sections, looked up by
  `#n`. journal.md is **chronological and cross-cutting**; a closed task's formal record still
  goes to history.md, but the day's status-level narration (headline numbers, "we thought X, now
  Y") belongs here.

Nothing here is injected into sessions — it's the archive you consult, not the always-loaded
status. **Never rewrite an entry; annotate.** The retraction trail is the point.

---

## 2026-12-28 — the 12-09 #45 snapshot, shed when the milestone branches merged

Superseded by the first full iterations on the card (12-24) and Mark's AIE gradient decision (12-10). Verbatim. Meow.

### summary.md

- **Not done: a placement loop on the card.**
  - One kernel (`ft_pb`) peaks at ~220 MHz with slices at 89 % ([[HANDOFF_45_full_top_20261117.md]] §4.6).
  - Multi-kernel `placer_pl`: 3-4 kernels and a host loop. Its model gate `check-placer-pl` is bit-exact with
    the device field injected. It went through 10 link tries, and the outcome of try 10 is not recorded.
- **Gradient: PL or AIE?**
  - The AIE WA gradient takes 133 DSP and 76 K LUT, against 826 and 141 K for the float CU.
  - It is 3.7× slower: bigblue4 15.7 ms per axis vs 4.26 ms.
  - Session `aie-vs-pl-grad` (12-09) is explaining the gap.
  - The gather stays on the PL (Mark 12-03; the AIE was ~5× too slow).
- **Unmerged branches (12-09):**
  - `claude/aie-hpwl-grad-38318e`;
  - `claude/aie-field-math-38c272`;
  - `claude/density-squeeze-2caff9`, which carries `claude/placer-pl-8832fa` (its session is running);
  - `claude/aie-gather-math-e0fbf2`, a report only;
  - stale: `claude/bin-density-cu-4fbfc0` and `claude/update-margin-ed7d28`.

  Per-branch status lives in `.claude/0_WORKFLOW/inbox/`.
- **Iteration time, estimated from the measured stage times (bigblue4):** ~40 ms with the PL gradient and
  ~63 ms with the AIE gradient, vs XPlace's 10 ms on a 3090. The plan to take the density chain to 10 ms is
  parked ([[PLAN_45_density_chain_10ms_20261126.md]]). Energy is the likelier thesis claim; XPlace's GPU joules
  per iteration have not been measured yet.
- **Waiting on Mark:**
  - PL vs AIE gradient in the integrated build;
  - a 200 MHz floor for the first full-loop build;
  - the thesis claim: speed, energy or characterization.


### tasks.md

**Active Task (2026-12-09): #45 — a placement loop on the card.** The full state is in summary.md under
"Where pl_algo stands". What is left, in order: [[REPORT_project_status_and_workflow_20261208.md]] §4.
- **Now:**
  - Session `aie-vs-pl-grad` (branch `claude/aie-vs-pl-grad-*`): why the AIE WA gradient is 3.7× slower than
    the PL CU. It feeds the PL-vs-AIE gradient choice.
  - Session `density-squeeze` (`claude/density-squeeze-2caff9`): route the density kernel in the full design's
    footprint.
- **Next:**
  1. Merge aie-hpwl-grad, aie-field-math and density-squeeze/placer-pl into `pl_algo`, then run the gates.
  2. One xclbin holding every stage.
  3. The `placer_pl` loop on the card, checked against `check-placer-pl`.
  4. Full GP, then `dse.py` legal-vs-legal vs XPlace.
  5. Time and energy against XPlace on the GPU.
- **Waiting on Mark:**
  - PL vs AIE gradient;
  - a 200 MHz floor for the first full loop;
  - the thesis claim (speed, energy or characterization);
  - a card booking;
  - the talk with Geert before the merge to `main`.
- **Card queue:** none open. Sessions list theirs in their inbox file. To run a card job by hand, use
  `pl/card/Makefile` (`make run-vck|report|analyzer DESIGN=geert|efield`, 12-07).
- **Branch status:** `.claude/0_WORKFLOW/inbox/<branch>.md`. Fold it in here when the branch merges, then
  delete the file.

## 2026-12-28 — paragraphs the milestone branch had added to the old #45 status

Written on `claude/density-squeeze-2caff9` and `claude/aie-field-math-38c272` before the 12-09 refresh, and superseded
since: full_card_12 routes at 200 MHz (12-23) and runs on the card (12-24). Kept verbatim. Meow.

**Density squeeze (12-14):** `density_CU_top` meets 250 MHz alone in its full-design footprint (WNS 0.000, congestion 5, whole bank columns per clock region), next a combined link with the AIE card kit ([[REPORT_45_density_squeeze_20261214.md]]).
**12-14, density squeezed into its full-design footprint (branch `claude/density-squeeze-2caff9`, not merged):**
- Box X0..X3 Y1..Y2 + X1..X3 Y3 + X4 Y1..Y2 (40.3 K slices, 156 URAM); shared slot front end (option 1, −11 K LUT, −32 BRAM).
- **S6 routed at 250 MHz: WNS 0.000, TNS 0, 0 failing (after post-route phys_opt), congestion 5 (target 4 missed).** The fix was whole bank columns per clock region (`squeeze/try_whole_cols.tcl`); same code split them in S5: −0.151.
- Gather RTL co-sim PASS (0 of 512 differ) after a lane deadlock fix; the chained-quad option deadlocked in RTL and was reverted.
- **12-16, full design in one link (`pl/synth/full_card/`): does NOT route.** full_card_1 router quit at global congestion 6; placer level 6 in runs 2..4 with the default placer, AltSpreadLogic_high, and density given X0Y3's slices. The level-6 cells are density's gather (`density_region`, bank-column gather passes) and the field mover's send_bands: wiring demand, not area. 12-17: quad relays per region (ec00dc9, bit-exact incl. RTL co-sim) take density's level-6 windows 4 → 3 but full_card_6 stays at level 6; the field mover's send_bands holds the other 4. Density alone still 250 MHz at level 5. 12-18: send_bands reworked into 128-bit lane links (Mark) and rho drained in 32x32 tiles (61f83ed, field-math branch merged in at ce250cd); bit-exact offline and in RTL co-sim (mover + deposit). full_card_7: field mover leads 1 level-6 window (was 4), but placer still level 6, now density (gather + slow_forces 6 of 8); WNS -1.209. 12-19: slow_forces reads its field tiles from field_DDR, not the 64 banks (260ed20, 45ce39b; bit-exact offline and in gather RTL co-sim). full_card_8: slow_forces out of every window, density level-6 windows 6 -> 3 (all the lower-left gather window), but the field mover's send_bands refilled the freed area (4), still 8 level-6; WNS -1.209 -> -0.925. Gather cut to 2 lanes (f1fde35, Mark-authorized; deposit keeps 4): bit-exact offline, gather + deposit RTL co-sim PASS; density -36.5 K FF / -23.4 K LUT. full_card_9: 7 level-6 windows (density 3, the same lower-left window, now led by density_region and the bank_column_3 drain; field mover 4; NoC gone); WNS -0.942. Gather up to 2x slower (bigblue4 chain <= ~35 ms, an estimate). 12-20: S8 shifts every kernel right one step (density + X4Y3..Y4, update_CU + X7 slices, WA mover logic to X8..X9, keeps X7 DSP/RAM; 1180c23, 6c94ff1). full_card_10: level-6 windows 7 -> 3 (lower-left density window now level 5; new density window over its X1..X3 Y3 bank columns; field mover send_bands 2 on the top edge), WNS -0.942 -> -1.292 (path not examined). Next: density's top-left bank columns and the mover at the shim, or a full route of full_card_10. Not on a card. [[REPORT_45_density_squeeze_20261214.md]] §8a-8e. Meow.
**AIE field math (2026-12-01, branch `claude/aie-field-math-38c272`, not merged):** efield_CU's pre/post + spectral math on 72 AIE tiles (cols 0-11, rows 0-5; 8+8 PLIOs, 64-bit); PL `efield_aie_CU` only moves data. Routed alone at 300 MHz: 0 DSP (was 280), 11.7 K LUT (24.5 K), 3,149 slices (8,537), WNS +0.153 (today -0.088), congestion 5 -> 4. x86sim vs field_solve <= 3.0e-7 on 3 designs; PL bit-identical to efield_CU; lane 3.03 us/frame = today's. **Next: card run (needs vck booking).** -> [[REPORT_45_aie_field_math_20261201.md]]

## 2026-12-09 — status refresh: #45 snapshots shed from summary.md and the tasks.md header

summary.md and the Active Task had stood at 11-16 for three weeks while the December work landed on branches
([[REPORT_project_status_and_workflow_20261208.md]] P1). Both were rewritten to current state; the text they
held is kept here verbatim. Meow.

### summary.md, #45 bullet as of 11-16 (verbatim)

- **#45 — integration in `/AIEplace/pl` (ACTIVE, opened 2026-10-06).** The native parser (#43),
  FM partitioning (#42) and the chunked record-stream gradient (#41) each verify alone; none feeds a
  placer. **Mark's decisions:** slot order (beat_packer format) for every per-node array; one parse
  feeds both the software route and the PL; one chunk-capable `hpwl_gradient_CU` (from
  `hpwl_gradient_computer_v2`; `hpwl_computer*` retired); FM and bare cut both kept behind
  `partition_fm_passes`; start fresh in `/AIEplace/pl` and delete `/vck5000` once moved; timing after
  integration. Gradient `max_rel` bound relaxed to 1e-3 (rel_rms 1e-5 unchanged) — done.
  **Second round (same day):** mailbox option A now, C later, B fallback; module suffix `_CU` (rule
  amended in `CLAUDE.md`); all software in `host/sw_flat/`, built new with sw_only's high-level
  structure (likely the final host); control on the CPU, a few scalars per iteration (#44 arm B);
  **no caching** — every run treats the design as unseen; netless nodes + fillers go in a
  density-only slot tail; #20 / #40 closed as superseded; `origin/geert` stays separate.
  **Steps 1–3 done** (skeleton; `hpwl_gradient_CU`; `FlatDatabase`, the one parse, bit-exact vs
  DataBase on all 44, [[REPORT_45_flat_sink_20261007.md]]) and **step 4** (slot layout: chunks
  back to back + filler tail, fillers bit-equal to sw_only's, 44/44; netless nodes stay in their
  chunks — plan deviation, [[REPORT_45_slot_layout_20261009.md]]) and **step 5** (`sw_flat_place`,
  CPU phase-1 GP on the slot layout, **bit-identical to sw_only** under D6: sums in sw_only's orders,
  `make -C host/sw_flat check-placer`, [[REPORT_45_sw_flat_placer_20261009.md]]). **Step 5b:** slot-order
  sums and the PL's exp table are `[sw_flat]` switches, off by default; their drift is within 2-ULP
  noise on 28/30 runs, so slot order hides no semantic difference
  ([[REPORT_45_slot_order_sums_20261014.md]]). **Step 5b part 2 (10-16):** `wa_sums`/`grad_merge`/`hpwl`
  switches make sw_flat's gradient + int64 HPWL **bit-exact to `hpwl_gradient_CU`** on 6/6 (chunked, macros);
  drift within noise apart from one best-solution flip. **Step 6's golden = sw_flat `pl+Bprime`.** It also found
  sw_only's float HPWL error, fixed by #49 ([[REPORT_45_pl_arithmetic_20261016.md]]). **Step 8 brought forward
(10-19):** `hpwl_gradient_CU` is a Vitis kernel at 250 MHz (`make -C pl xclbin`). Through XRT
(`make -C host/sw_flat hpwl-gradient-xrt`), sw_emu 4/4 and hw_emu 3/3 (synthetic with 16 chunks, pci_bridge32_b, fft_a) are bit-exact vs the g++ CU.
hw xclbin built at **200 MHz** (WNS +0.031 ns). **Clock work (10-27):** **230 MHz PASSES bit-exact on the card** (4 designs, bigblue4 7.9 ms/axis; WNS +0.001 ns; HLS at
400 MHz + unshared adders); on vck set XRT_DEVICE_BDF=0000:c1:00.1; 250 MHz best −0.178 ns ([[REPORT_45_hpwl_gradient_timing_20261027.md]]).
**Macro beats (10-27):** refresh/fold 16 pins per cycle, ~11–14× fewer macro-pin cycles on MMS, bit-exact in sw_emu and hw_emu; routed (build G) 230 MHz still closes and 250 MHz WNS is −0.119 ns, now limited by the `wa_*` DSP inputs; on the card at 230 MHz 4/4 bit-exact, adaptec1 0.8 → 0.7 ms per axis ([[REPORT_45_macro_beats_20261027.md]]). **Build H (10-29): 250 MHz closes routed** (WNS 0.000, 0 failing, thin margin) with the `wa_*` float ops at full DSP latency, and **passes on the card 4/4 bit for bit**; `KERNEL_FREQ_HZ` = 250 MHz ([[REPORT_45_build_H_250mhz_20261028.md]]).
**On the VCK5000 (2026-10-20, host `vck`): PASS bit-exact** on synthetic, fft_a, mms/adaptec1 and bigblue4 (3 chunks,
~8.4 ms wall-clock per axis) ([[REPORT_45_hpwl_gradient_hw_flow_20261019.md]]).
**Step 6, update piece (10-29): `iteration_update_CU`** — two calls per iteration (COMBINE: merge + combine + BB/L1
norms; STEP: precond + Nesterov step + clamp + send), #47's borrowed exchange fused in (B4 = A). **Bit-exact vs
`Placer::iteration_update`** on 5 designs incl. bigblue3 (K=2) and bigblue4 (K=3) under sw_flat's new `reductions = "lanes"`
**AIE offload plan (11-02, nothing built):** field pre/post moves to the AIE; gather stays on PL at ~500 DSP (hand count), leaving a ~450 DSP gap. On the card (11-02) the AIE FFT is exact for the first frame after load, then wrong on both VCK5000s (cause open; simulation clean); XRT 2.18 refuses graph control. [[PLAN_45_aie_offload_20261102.md]]
(default off); force gather still an input. **C-synth closed 11-01: merge II=1, math II=2 (Mark), 408 DSP; the 3 CUs total 1,923 of 1,968 DSP (1,915 since 11-02), before force gather and field solve** ([[REPORT_45_iteration_update_CU_20261029.md]]). **DDR measured 11-02: 47-55 GB/s sustained; the update's floor is ~8.6 ms on bigblue4 at 425 MB, ~35% of an iteration without the field solve** ([[REPORT_45_ddr_bandwidth_20261102.md]]). **Passes out of `hpwl_gradient_CU` (10-29, #47 D):**
compute pass only, bit-exact with M2's exchange around it; on the VCK5000 at 250 MHz (build I) 4/4 PASS incl. bigblue4,
WNS 0.000, near-critical endpoints 556 → 247 ([[REPORT_47_pass_removal_20261029.md]]). **Measured on the card (11-02, build J with counters):
bigblue4 4.67 ms per axis: 81 % beats at 1/cycle, 19 % DDR waits, pipeline never blocks; floor 3.78 ms; one port sustains 13.1-13.6 GB/s read, 11.9 write** ([[REPORT_45_hpwl_gradient_cycles_20261102.md]]). **Then:** density path. **Update traffic (11-02):** 3 reductions built, 31 -> 21 streams, bigblue4 627 -> 425 MB per iteration, 23 ports, 400 DSP, bit-exact 5/5; ⚠️ 3 CUs 37 of 30 ports, 1,915 of 1,968 DSP ([[REPORT_45_update_traffic_20261102.md]]). ⚠️ The CU has no 512-bit bursts yet: every slot access is single-beat. 7-port prototype with stand-in math: RTL PASS, Vivado synth 3.596 ns (fits 250 MHz, unrouted), 95 BRAM tiles. CU now bursts all sequential reads and writes and **passes RTL co-sim bit for bit** (two ring DEPENDENCE pragmas were wrong in RTL) ([[PLAN_45_update_ports_20261102.md]]).
**State 11-16: every CU routes alone at 250 MHz, with almost no slack and congestion level 5; the one-kernel link is in progress.** `hpwl_gradient_CU` on fixed point (R24n36, `PL_WA_FIXED`; registered divergence): +0.028 ns, 140.7 K LUT, 288 DSP (float 826), 256 URAM, bit-exact vs the R24 model 5/5, RTL co-sim ([[REPORT_45_cu_r24_20261112.md]]); float V5 stays the default. Partial top (float gradient + `update_combine_CU` + `update_step_CU`, 24 bundles): 0.000 ns, 0 failing; cutting bundles raises congestion, ruled out ([[REPORT_45_top_ports_timing_20261110.md]]). `bin_density_CU` as bank-column units (4 lanes, macro tiles) + 4-lane gather: 0.000 ns, 186.7 K LUT, 501 DSP, 128 URAM, needs URAM Pblocks ([[HANDOFF_48_bin_density_routed_20261112.md]]). Device-resident host loop: bit-exact vs sw_flat field off (g++ and sw_emu), not on the card. R24 vs float on 44 designs: post-DP within ±0.5 % on 41 of 43; **MMS parked (Mark, 11-12)**. **11-26: the density path (deposit → 8-lane AIE field → gather) runs on the card in one xclbin, 3/3 PASS vs sw_flat (rho and gather bit-exact), 22.4 ms per call on bigblue4, both clocks close** (branch `claude/density-kernel-8afd20`, [[REPORT_45_density_kernel_20261126.md]]). Not done: all CUs in one link, the chain inside a placement loop on the card. Status and running sessions: tasks.md Active Task.
  → [[PLAN_45_integration_20261006.md]]; everything left, in order: [[PLAN_project_completion_20261110.md]]

### summary.md, #23 bullet (closed 2026-08-10; evicted under the cap, verbatim)

- **#23 — FIXED 2026-08-10: `init_step_seed` is in SITE WIDTHS, not raw DBU.** Committed `ba0ce6a`.
  **4 of the 5 dead ISPD2015 designs now converge** (`mgc_superblue11_a` 842 it, `12` 921, `14` 782,
  `16_a` 772 — all previously frozen at ~2135 iterations of `nan_metrics`). The 5th,
  `mgc_des_perf_b`, **places but does not converge** — `divergence_guard` at 889. XPlace prescales
  all coordinates by site width, so its `args.lr = 0.01` always meant 0.01 *sites*; ours meant
  0.01 DBU and underflowed. **Bookshelf `Sitewidth = 1` ⇒ the whole MMS suite is bit-unchanged**;
  only the two ISPD2015 regress baselines were regenerated.
  ⚠️ Units, **not** precision — scaling coordinates buys nothing in float32; shifts do (that is #15).
  ⚠️ Rising HPWL on the recovered designs is **not** a regression: the old number was the untouched
  initial placement (cells stacked at centre, overflow 0.9998).
  → [[REPORT_23_site_width_seed_20260810.md]]. Re-run + re-score **DONE 2026-08-10**
  → [[_NEW_REPORT_performance_snapshot_20260810.md]]
  <details><summary>Superseded: "`mgc_des_perf_b` converges in 825 iters, `mgc_superblue11_a` in 849"</summary>

  `mgc_des_perf_b` **does not reproduce** as converging: under the manifest's own config
  (`gen_suite_configs.py`, seed 42) it reaches `divergence_guard` at 889 iterations. Verified twice
  — standalone and in the 28-design suite. Which config produced the 825-iteration claim is
  unknown. `mgc_superblue11_a`'s iteration count also differs (842, not 849).
  </details>

### tasks.md header, Active Task through the 10-29 #48 paragraph (verbatim)

**Active Task (2026-11-16): #45 — one kernel.** Every CU now routes ALONE at 250 MHz, each with almost no slack and congestion level 5 (routed alone, kernel-cell utilization):

| CU | WNS (ns) | LUT | DSP | URAM | evidence |
|---|---|---|---|---|---|
| `hpwl_gradient_CU`, fixed point R24n36 (`PL_WA_FIXED`, 36-bit slot words) | +0.028 | 140.7 K | 288 | 256 | [[REPORT_45_cu_r24_20261112.md]] |
| partial top = float gradient CU + `update_combine_CU` + `update_step_CU`, 24 bundles | 0.000 | – | – | 256 | [[REPORT_45_top_ports_timing_20261110.md]] |
| `bin_density_CU` (bank-column units, 4 lanes, macro tiles) + 4-lane gather, with URAM Pblocks and post-route phys_opt | 0.000 | 186.7 K | 501 | 128 | [[HANDOFF_48_bin_density_routed_20261112.md]] |

All merged to `pl_algo` (`c536949`), gates re-run there. Float gradient CU V5 (826 DSP, +0.008) is still the default build ([[REPORT_45_hpwl_cu_congestion_20261110.md]]). Ruled out: cutting the top's m_axi bundles (9 and 11 both raise congestion). 44-design suite float vs R24: post-DP within ±0.5 % on 41 of 43; mms/adaptec5 is the overflow-plateau stop (#49, confirmed, **MMS parked by Mark 11-12**) ([[REPORT_45_wa_fixed_quality_20261110.md]]). **11-19 state, session branches not merged:** `top-full` (`claude/top-full-65b8c1`): all five CUs in `top.cpp`, R24n36, field from the host; **model bit-exact field on 5/5 over 32 iterations incl. initialization, sw_emu PASS on mgc_fft_a; routed at 250 MHz does NOT close: WNS -0.551 ns (~220 MHz), 88,960 failing, congestion 6/7, 89 % of slices, every CU failing by the same amount; 230 MHz target gives -0.465, spread placement -0.583; die view: each CU smeared across the die along the hard-block columns.** Per-CU Pblocks build `ft_cu2` running ([[HANDOFF_45_full_top_20261117.md]]). `update-margin` (`claude/update-margin-ed7d28`): update CUs routed ALONE meet +0.146 ns, congestion 4, at baseline; none of five changes beats it; DSP 281, no bit-exact cut ([[REPORT_45_update_cu_margin_20261117.md]]). `bin-density`: margin without post-route phys_opt, waiting on routes. `field-pl` (new): field pre/post on the PL, built and sized standalone, plus the AIE interface spec for Geert.
**Mark's decisions 11-19:** (1) **R24n36 is the intended build and the default** (CLAUDE.md divergence amended; `top-full` flips the device defaults; sw_flat's own default stays float for `check-placer`). (2) Field pre/post on the PL if it fits: build it now standalone and size it. (3) **8 deposit lanes on hold** until the full top's bottlenecks are understood. **Not done:** routing closure of the full top, field on the device, any card run of the new work (booking deferred). Meow.
**11-26, density kernel on the card (branch `claude/density-kernel-8afd20`, not merged):**
- `density_CU_top` (deposit + gather, renamed from `bin_density_CU_top` by Mark) + `efield_CU_top` with the 8-lane AIE FFT, in one xclbin.
- Routed: 250 MHz WNS +0.016 ns, 300 MHz WNS 0.000 ns.
- **Card: 3/3 PASS vs sw_flat on mgc_fft_a, adaptec1 and bigblue4.** rho and gather bit-exact, force rel_rms ≤ 2.6e-7. Chain 4.49 / 6.59 / 22.36 ms per call.
- The first build's gather deadlocked on slow slots, which C sim can't show; fixed in `bc4eace` and RTL-verified.
- Not covered: the overflow excess on the card; the chain inside a placement loop.
- [[REPORT_45_density_kernel_20261126.md]]. Meow.
- **Next, parked until integration (Mark):** the chain to 10 ms on bigblue4, in order: cycle counters → one x/y gather pass → 8 lanes → streams between kernels. [[PLAN_45_density_chain_10ms_20261126.md]]. Meow.

**12-07, manual card runs for Mark and Geert (field solves):** `pl/card/Makefile`: `make run-vck|report|analyzer|log|runs DESIGN=geert|efield`. Runs directly on the cluster (hostname `hacc-*`), over ssh from WSL; report/analyzer copy what they read to `build/card/<design>/` (analyzer opens in WSLg, no X forwarding). Each run goes to `<kit>/runs/<ts>/`. `make report`: resources (routed kernel util, DSP, AIE cores/tiles) + runtime (`[bench]`: LOOP_S s of back-to-back launches, `card_bench.hpp` in both card hosts) + energy (xbutil power samples over the loop vs an idle window; mJ = W x median ms). Resources today: Geert 387 K LUT / 768 DSP / 288 AIE cores; efield_CU 36.8 K LUT / 96 DSP / 24 AIE cores. Tested offline: both hosts (g++ + XRT compile), fetch, analyzer, cluster branch, run.sh + report with stub card and stub xbutil. **Card, 12-07 (LOOP_S=10, card c1):** Geert 4.640 ms median (2,134 launches), 41.2 W, **191 mJ/solve**; efield_CU 8820653 (kit `~/efield_card_v7`) 2.655 ms (3,742), 26.8 W, **71 mJ/solve**; both PASS. Power = sum of the three 12 V rails (V x A); xbutil's "Power" line is whole watts; one sample every 0.4-3.2 s, so ~12 per 10 s loop. "Above idle" is noise at this sample count, and Geert's AIE graph free-runs, so his idle is not idle. `~/efield_card`'s default xclbin is the older 2-port build: the 4-port host segfaults in XRT `set_arg` there, so DESIGN=efield points at `efield_card_v7`. Not checked: the run_summary in analyzer 2022.2. Both builds lost `_x/link/int` (no `--save-temps`): the System Diagram json is recovered from the xclbin's SYSTEM_METADATA. Meow.

**Completion plan (2026-11-10):** what is left across all tasks, in order, with estimates -> [[PLAN_project_completion_20261110.md]]. **Mark's decisions (11-10):** target phase-1 GP on the card; improve `hpwl_gradient_CU` timing/congestion (230 MHz acceptable, clock matters); gather 4 lanes; all AIEs do FFTs, wait for Geert; explore fixed-point WA in depth with a cost/benefit analysis; grid 1024 for all designs; aim for one kernel. Step 1 + step 4 run as five parallel worktree sessions (branches `hpwl-cu-timing`, `top-ports-timing`, `xrt-host-loop`, `wa-fixed-hw`, `wa-fixed-quality`; branch names carry a `claude/` prefix and a suffix) -> [[PLAN_45_partial_top_closure_20261110.md]]. **11-11 results, all on session branches, none merged:** B done short of the card: device-resident loop bit-exact vs sw_flat (`field = "off"`) in g++ (re-run here, 10+ designs incl. bigblue4) and by its report in sw_emu on fft_a + bigblue3; `claude/xrt-host-loop-988a33`, card script ready. C1 + C2 done: fixed-point WA frees ~425 of 826 DSP (fx24, Vivado OOC) for +33 K LUT and no clock gain; quality inside float's band on 7 designs (R24). **Gap: hardware measured the 11-06 die-frame model, quality recommends the gamma-frame R24, not yet built in hardware** -> [[REPORT_45_wa_fixed_cost_benefit_20261111.md]]. **11-12: R24 built in hardware (288 DSP, 102.8 K LUT beat loop vs float 794 / 136.0 K; routed alone 250 MHz WNS +0.015) and REGISTERED as a divergence by Mark (CLAUDE.md list).** Both fixed-point branches merged to `pl_algo` (`87fdecb`), gates pass (check-placer, check-wa-fixed, check-record-stream, pl tier-1, hpwl_fixed check). **11-16: all five pieces finished and merged; see the Active Task at the top.**

**AIE offload plan (2026-11-02):** DCT pre/post + spectral move first, gather and update stay on PL; ~450 DSP gap remains after that (gather ~500, hand count). Blocked: on the card the FFT is exact for the first frame after load, then drifts (cause open, sim clean); XRT 2.18 refuses graph control. Awaiting Mark on the "AIE does only the FFT" rule. -> [[PLAN_45_aie_offload_20261102.md]]
**11-20, Mark: prototype the WA math of `hpwl_gradient_CU` on the AIE, float, net-per-lane groups, goal PL routing congestion.** `aie/wa_group/`: tile kernel bit-exact vs a scalar float model in the x86 simulator (adaptec1 sample, degrees to 77); model vs double golden 7.6e-7. **aiesimulator (on build02, `./remote_aiesim.sh`) is bit-exact vs the model too, but costs 471 cycles per pin-vector (`lut_exp8` 63 %) = ~190 tiles for 16 pins/beat: not viable until ~8x faster.** Found on the way: tile stack 1024 B overflowed by the kernel's frames (x86sim cannot see it) -> `--stacksize=4096`, also needed in the hw build; aiesim cannot load ELF maps from the NFS home, build in `/pub/scratch`. Next: speed up the tile, then the congestion stand-in. **Congestion gain unmeasured:** the 11-10 report says the URAM-column wiring (which stays in PL) is the structural part; a stage-B/C stand-in route decides it. Card frame drift reads as a circular input shift of 8 samples per frame (inference). -> [[HANDOFF_45_aie_wa_group_20261120.md]]

**Previous active task (2026-10-29, superseded 11-16 by the line at the top): #48 — on-chip density path.** Bank address at a fixed pitch landed 2026-10-28
(the 64 per-producer multiplies gone: banked deposit 1,168 -> 656 DSP, 69 % of the chip beside
`hpwl_gradient_CU`; bit-exact, forwarding distance still 5) -> [[REPORT_48_bank_address_multiplies_20261028.md]].
Drain timing closed 2026-10-29 in **Vivado synthesis: 2.93 ns at 3.33 (WNS +0.40)**, bit-exact; the write-back
moved one iteration later, so the 64-bank co-sim must sweep the forwarding depth -> [[REPORT_48_drain_timing_20261028.md]].
**64-bank RTL co-sim done 2026-10-29: forwarding distance 4** (depths 1-3 FAIL, 4-6 PASS; code keeps 6), termination
and deadlock clean -> [[REPORT_48_banked_cosim_20261029.md]]. **Folded into `bin_density_CU` 2026-10-29: the real CU is now
8 producers × 64 banks** — 44/44 bit-equal, csynth 2.571 ns / 689 DSP / 517 K LUT (57 %) / 128 URAM, RTL co-sim of the CU
distance 4 (depth 6 kept) -> [[REPORT_48_fold_banked_into_cu_20261029.md]]. **Vivado synth of the folded CU (10-30):
NOT met, 4.062 ns, WNS −0.732, 504 endpoints, all one path:** `drain_banks`' stall logic → the CU's shared URAM
port mux → URAM `EN_A` (294 K LUT / 687 DSP / 128 URAM). `style=frp` is impossible here (HLS 200-1964: the `empty()`
checks). Cause (both checkpoints): the never-true FIFO stall on the URAM enable, which Vivado removed in `banked_top`
(13 startpoints, +0.65) but left 168 `empty_n` of in the CU. **Closed 11-04 with `read_nb`: Vivado synth met, 2.883 ns at 3.33 (WNS +0.447).** **Now:** macro tiles
([[HANDOFF_48_macro_tiles_20261022.md]]; `slow_rows` is II = 7).
`hpwl_gradient_CU` passes on the VCK5000 at **250 MHz** (build H, 2026-10-29, [[REPORT_45_build_H_250mhz_20261028.md]]).


## 2026-11-16 — partial-top snapshot shed from summary.md (superseded by the per-CU routed state)
**Partial top (11-05, Mark):** `pl/src/top.cpp` = `hpwl_gradient_CU` + `iteration_update_CU`, one launch per iteration (STEP, HPWL x, y, COMBINE), 24 ports, 1,238 DSP; bit-exact vs sw_flat `field = "off"` 5/5 over 4 launches (`check-top`) and in RTL co-sim; Vivado OOC 3.203 ns, 344 K LUT, 256 URAM; **routed 250 MHz fails, WNS -0.561 ns, congestion**; each CU closes alone (update CU +0.021 ns, itself congested). **11-10: with the update CU split into `update_combine_CU` + `update_step_CU`, the top routes to WNS -0.015 ns, 6 endpoints.** Next: close timing, then XRT host loop, card ([[HANDOFF_45_partial_top_20261105.md]]).

## 2026-10-19 — evicted from summary.md: the 2026-08-25 golden headline, superseded by #46's re-score

New goldens `GOLDEN_sw_only_frozen_20261019` / `GOLDEN_mms_sw_only_frozen_20261019` (`077b4c4`: nets ≤ 96
pins, #49's double HPWL). ISPD 1.0115 → 1.0116 mean (net-neutral). MMS 1.0110 → 1.0158 mean, all from
noise on mms/adaptec2 (1.0179 → 1.0678; six 1-ULP `init_gamma` nudges span 1.0274..1.0799, so 08-25's
value was a lucky draw). The bullet as it stood, verbatim:

> - 🏆 **GOLDEN (ISPD) — median 1.0096, mean 1.0115, over ALL 28 ISPD designs**, legal-vs-legal,
>   2026-08-25, 28/28. 22/28 within ±2%, better than XPlace on 6. Nothing unscored (#26).
>   Archived: `.claude/2_ARTIFACTS/results/GOLDEN_sw_only_frozen_20260825/` — **read its README
>   before quoting it**. Frozen commit `271d024` (the #35 cap landing). Supersedes the 2026-08-21
>   golden (`GOLDEN_sw_only_frozen_20260821/`, banner added), built before the cap; the cap moved
>   ISPD only +0.03 pp (net-neutral — it is a no-op except on macro-bearing td<1 designs, where
>   gains and losses cancel), while winning −2.38 pp on MMS.

---

## 2026-10-09 — #47: the DDR mailbox is replaced by the tail exchange

Evicted from summary.md (superseded the same day):
> The 1-float mailbox is 49–85% of a chunked eval (A: burst fix, free; B–D: widen, 0–128 K LUT).
> FM 1 pass: 0.38× externals, −32% end to end unwidened, +8% widened.

Those mailbox shares were for the baseline partition. With FM 1 pass and the burst fix they were
14–43% (bigblue4 43% of 2.49 M cycles per axis), and the extra passes' reloads another 19–32%. #47
removed the mailbox rather than widening it: macro pins never external (C6), externals as each
chunk's tail rows in per-owner blocks (C7), and the exchange as host-scheduled op lists through an
on-chip row buffer. bigblue4: 2.49 M -> 1.93 M cycles per axis built (B3); 0.98 M modeled once the
exchange rides on iteration_update (B4). [[PLAN_47_mailbox_redesign_20261006.md]]

---

## 2026-10-07 — `hpwl_CU`: per-net HPWL DDR stream replaced by an int64 fixed-point total (#45)

**Why.** `hpwl_CU` wrote one `OutBeat` (8 per-net HPWLs) to DDR per record beat, a write stream as
long as the read stream, carried over from `hpwl_computer_v2` bring-up. Nothing consumes per-net HPWL:
XPlace's `param_scheduler.py` uses only the total, for μ (`delta_hpwl`, l. 306–310) and the
best-metric / rollback comparisons (l. 423–452). Mark: send the total to the (future) iteration
control unit, not DDR.

**Representation.** The total feeds μ, a control path, so `rules.md` wants it bit-exact. Float or
double sums are order-dependent (chunking and partial sums change the result), and float fadd latency
breaks II=1 without rotating partial sums. Chosen: **int64, 2⁻²⁴ units** (`pinrec::HPWL_FRAC_BITS`,
`hpwl_to_fixed` in `pl/src/format/pin_record.hpp`). Integer add is associative, so the result is exact
in any order, and a 64-bit add fits in one cycle. Range 2³⁹ per axis; truncation ≤ 2⁻²⁴ per net (only
for spans < 1). Per-net values stay float (`max − min`, which the golden reproduces bit-exactly).

**Plumbing.** `hpwl_CU` → `gradient_beat_loop` (per chunk) → `hpwl_gradient_CU` sums chunks →
`hpwl_total_fixed` (s_axilite on the kernel top). The `out_beats` m_axi port (gmem7) and `OutBeat`
are gone. Each axis is a separate call; the control unit adds x + y.

**Verification.**
- Tier 1 `hpwl_gradient_CU_test` [4] now asserts the device total == `golden::hpwl_total_fixed`
  (bit-exact), plus a bound on the golden's quantization vs the exact double sum. Identical totals at
  1, 6 and 44 chunks. Mutation (drop large nets from the device sum) → FAIL on every config.
- The cosim bench asserts the total too, but **RTL co-sim has not been re-run** on these changes.
- Lost: per-net localization of an HPWL mismatch. Per-lane bboxes are still covered indirectly by
  the gradient check [1].

**Cost, and the DSP removal.** The first version (`0d034cf`) converted with
`(int64_t)(h * 2^24)`. That's one fmul per net, i.e. 8 DSPs per beat. `22ab76b` replaces it with
an exponent shift: mantissa (with hidden bit restored) `<< (e − 150 + 24)`, a 64-bit barrel shift.
`pin_record_test` [5] proves it equals the truncated multiply on **every** float in [0, 2³⁹)
(~1.4e9, exhaustive, a few seconds).

| kernel csynth (3.33 ns, xcvc1902) | DSP | LUT | FF |
|---|---|---|---|
| HEAD `11c00b8` (per-net DDR stream) | 709 | 265.1k | 298.8k |
| fixed point via fmul (`0d034cf`) | 717 | 270.3k | 298.4k |
| fixed point via shift (`22ab76b`) | **709** | **266.6k** | **297.8k** |

Net: +0 DSP, +1.5k LUT (0.2 % of device), −1.0k FF, minus one DDR write stream. All 24 pipelined
loops II=1; `hpwl_CU_loop` depth 28 → 34. My up-front estimate (~2–3k LUT, fixed) undercounted the
first version by ~2×, because of the fmuls and float→int64 conversions.

## 2026-10-06 — evicted from summary.md: legacy pl_algo (#20) bullets; #20 and #40 closed as superseded by #45

> - All datapath modules written, HLS C-synthesis clean, each verified against the sw_only golden.
> - **#20 — compose Stage 5 (the resident loop = v1) LAST, after tier-1 coverage.** Progress
>   2026-08-28: **step 1 DONE** — `dumpScheduleTrace()` restored in sw_only (config-gated, `make
>   test-regress` bit-identical = proven no-op), fixture regenerated from the frozen HEAD (adaptec1,
>   652 iters), so `sched_verify` now validates CURRENT sw_only and feeds **κ** (not the pre-#19 dff
>   hack); the escalating `precond_coef` ladder is exercised. **step 2 core DONE** (schedule +
>   convergence bit-exact); its divergence-conjunct / phase-relative / jolt items need a diverging or
>   mixed-size fixture. **step 3 DONE** — the `formats.hpp` wall is broken (`b4130e6`: HLS includes
>   guarded behind `#ifndef PL_TIER1_STUB`, no-op for the real build; `tier1_stub.hpp` supplies a
>   `std::deque` `hls::stream`), unblocking all four modules. `make test` = **12 harnesses, 11 of ~14
>   real modules** (`6cdcc8d` node_footprint/density_bin/force_gather/metrics/iteration_update; `4c0546b`
>   spectral). **step 4 geometry pair DONE** (`d095a9f`): `node_footprint` drops the in-die shift and
>   `iteration_update` clamps to the √2-expanded box — one coupled contract matching sw_only
>   `computeNodeFootprint`/`enforceDieBoundaries`, `bin_w=die/GRID` so no new ABI scalar.
>   **Step 4 CLOSED for v1** (2026-08-29): the movable-macro weight override (#11b) is TABLED —
>   latent on every std-cell design (num_movable_macros==0) and needs the same host→PL kind flag as
>   fillers, so it's folded into step 5; `node_footprint_test` [4] is the tripwire.
>   **Next: sw_emu trajectory A/B** for the geometry change (tier-1 proves the formulation, not the
>   end-to-end match), then step 5 (fillers + macro weight), then step 6 (compose the resident loop =
>   v1, LAST). → [[_NEW_HANDOFF_20_pl_algo_stage3_20260828.md]]
> - **`hpwl_gradient` de-gathered (P1b+P2, 2026-08-28, `21adad6`/`ed25f1a`) — the main win of the #20
>   step 3b optimization thread.** `NodePin` now carries the ABSOLUTE pin position (`{x,y}`, replacing
>   per-node `{off_x,off_y}`); a new `refresh_pin_pos` module folds `v_k` in once per iteration
>   (`MODE_REFRESH_PINS`, II=1). All three random `node_pos` gathers left the HPWL datapath (and
>   `metrics::hpwl_sweep`'s went too) — burst log confirms `gmem0` no longer appears in the HPWL path;
>   `sweep_bbox` pipeline depth **146 → 73**. LUT +2.4%, BRAM/DSP/timing unchanged, tier-1 bit-identical.
>   ⚠️ **Not yet load-bearing on device**: `Driver.cpp`'s `eval_gradients` does not yet issue
>   `MODE_REFRESH_PINS` before `MODE_HPWL_GRAD`/`MODE_METRICS` — until it does, an on-device run
>   silently evaluates the gradient at stale pin positions. Small fix, do it before any sw_emu run of
>   the HPWL path. → [[REPORT_20_hpwl_gradient_opt_20260828.md]]
> - `top.cpp` is still a mode-switch bring-up scaffold; the host owns the γ/λ schedule, one
>   round-trip per iteration.
> - `make host HOST=pl_algo` needs one `make clean HOST=pl_algo` first (stale `.d`, not a source break).

## 2026-10-06 — evicted from summary.md: #41 and #42 status bullets (both closed; records in history.md), to make room for #45

> - **#41 WA gradient on a static pin-record stream (2026-09-22/23, bring_up).** DDR carries only
>   32-bit records (`node_slot | offset_idx`, 16 per beat); positions and gradients live in 32-bank
>   URAM. All random access is on chip, and the host precomputes a bank-conflict-free,
>   hazard-spaced packing.
>   - Four modules: `hpwl_computer_v2` and `hpwl_gradient_computer`, plus chunked `_v3` / `_v2` for
>     designs over 1 M slots.
>   - Verification: tier-1 exact (HPWL bit-exact, gradient ~4e-7), and C-synthesis II=1 on every loop.
>   - All 44 designs encode; 8 need chunks.
>   - The gradient beat loop is 3 DATAFLOW stages (`pin_bbox`/`wa_sums`/`wa_gradient`, bit-identical).
>   - 17..96-pin nets, **on by default** (2026-10-02): HPWL and gradient done, chunked designs too
>     (external slots double on bigblue4 / newblue7). Per-net bbox/sums travel A→B→C on side streams;
>     RTL co-sim proves the FIFO bound, depth ≥ extent − 1 + skew (32). 97..100 dropped by decision.
>     Open: MMS `max_rel` (Mark's call). → [[REPORT_41_large_nets_in_chunks_20261002.md]]
>   - Post-route (2026-10-03, `a31e950`, macro adders unshared): gradient 3.453 ns (WNS −0.12,
>     1.5 K failing endpoints), chunked v2 3.955 ns (WNS −0.63); 256 URAM. Target 3.33; remaining
>     paths are route-bound URAM address/enable fanout, spread across stages. → [[REPORT_41_next_steps_20261002.md]] §2
>   → [[REPORT_41_record_datapath_20260922.md]], protocol in `vck5000/bring_up/beat_packer/README.md`.
> - **#41 — keep in mind for the resident loop (2026-10-01):** standalone, loading positions and
>   draining gradients is >=26 K cycles vs a 51.5 K-cycle beat loop per axis (adaptec1); the resident
>   loop must keep both in URAM (256 of 463 URAMs per axis). Chunked designs (8/44) keep per-chunk DDR
>   traffic. m_axi bundles are grouped by width. → DATAFLOW.md, [[REPORT_41_ddr_bundles_20261001.md]]
> - **#42 — mailbox, not partition, is the chunked bottleneck (2026-10-02). Waiting on Mark: which
>   widening option.** The 1-float mailbox is 49–85% of a chunked gradient eval: its send/collect are
>   not bursts (4.26 cycles/entry, fitted to two co-sims). Widened 16/beat it is 2.4–12%; prototype
>   bit-identical (tier 1), II=1 (tier 2), but ~128 K LUT for four loops. bigblue4 end to end:
>   86.7 → 48.9 s (burst fix) → 28.7 s (widened). The `build_chunks` O(n²) erase is fixed: start-up
>   70 → 15 s. → [[REPORT_42_mailbox_widening_20261002.md]]
>   **Partitioning (2026-10-05):** FM 1 pass gives 0.38× externals in 1–8 s and fits K_min on 8/8 (the
>   baseline misses it on 3/8). End to end: −32% with the 1-float mailbox, neutral once widened.
>   Multilevel (0.062×) and KaHyPar (0.026×) are too slow to pay off. **FM 1 pass has been
>   `encode_chunked`'s default since 2026-10-06** (`Config::partition_fm_passes`; the bare cut is the
>   fallback at each K). → [[REPORT_42_partitioning_20261005.md]]
>   `make test` now runs every harness in `HARNESSES` (21). It had silently skipped two.

## 2026-10-02 — evicted from summary.md: #40's DONE bullet (closed; record in history.md), to make room for #42

> - **#40 — `hpwl_computer` DONE (2026-09-22): built, tier-1-verified, C-synthesizes at II=1.**
>   `bring_up/hpwl_computer/`: beat-granularity degree resolution → `dhar_tree<Op>` (Dhar Fig. 6/7,
>   now a template over the combining operator) → 16-lane selector → one packed `OutBeat`/beat. II=1
>   took 4 synthesis iterations (fixed-width write loop, then `ARRAY_PARTITION` on two arrays, then
>   the wide-output-beat fix) — full table in the report. → [[REPORT_40_hpwl_computer_20260921.md]]

---

## 2026-09-22 — evicted from summary.md: #40's mid-build `hpwl_computer` snapshot, superseded by DONE

> - **#40 — v2 rewrite's bbox/HPWL milestone hit II=1 compute / II=8 DDR-port-bound load** (2026-09-21);
>   spawned **`hpwl_computer`** (`bring_up/hpwl_computer/`, not yet built): `LANES=16`, nets packed
>   `floor(16/degree)`-per-beat (Dhar Method 1), one beat/cycle feeds compute directly (no separate
>   beat-parsing controller). Compute reuses Dhar's Fig. 6/7 tree+selector with comparators instead of
>   adders. Design settled, no code yet. → [[_NEW_HANDOFF_40_hpwl_computer_20260921.md]]
> - **#41 — `hpwl_gradient_computer`**, opened 2026-09-21, blocked on #40: extends `hpwl_computer` with
>   Dhar's term-gen/LUT/adder-trees/combiner to get the actual per-pin gradient, not just HPWL.

Superseded same-day: the module was built, tier-1-verified and C-synthesized to II=1 within the same
session this snapshot was written in — see summary.md's current #40 line and
[[REPORT_40_hpwl_computer_20260921.md]] (the handoff this pointed at, now converted to that report).

---

## 2026-09-21 — evicted from summary.md: #40's pre-v2-rewrite snapshot, superseded by the `hpwl_computer` spawn

> - **#40 — `hpwl_gradient_dhar` fails P&R timing, AND its 16-pin net cap costs +12.4% post-DP HPWL**
>   (28/28 worse, ISPD2005 +30.6%; 2026-09-18). Plan: exact ⌈d/16⌉-block chunking, folded into the
>   lane-narrowing timing fix. → [[REPORT_40_net_degree_cap16_20260918.md]]

Superseded by the 2026-09-18 v2 rewrite ([[HANDOFF_40_dhar_v2_rewrite_20260918.md]]), which
replaced the timing-closure/16-pin-cap problem this snapshot describes with a from-scratch module;
that milestone in turn spawned `hpwl_computer` (2026-09-21, see summary.md's current #40 line).

---

## 2026-08-28 — evicted from summary.md: #14, #32, #39 closed-task narration, stale under the soft cap

All three closed **before** 2026-08-27 and have full task-indexed records in [[history.md]] (search
`#14`, `#32`, `#39` there); this was the still-inline detailed narration summary.md carried past its
usefulness. Moved verbatim, one warning kept behind (see below).

> - **#14 — zoomable visualizer: CLOSED 2026-08-17**, archived to [[history.md]]. Node-lock
>   (`generate_viz.py --lock <name>|index:N|most-moved`) re-centres the window on one tracked cell
>   every frame — verified at **0.0000 px** from the reticle across all 31 newblue1 frames and all
>   three generations. `--add-view` renders N windows in one pass (byte-identical to N separate
>   invocations). `MIN_SIZE` cleared: at zoom it floors **0%** of std cells, fillers and macros; the
>   only nodes floored are 337 **zero-area** bookshelf terminals, where that is correct.
>   ⚠️ **The dump format grew a file**: `names_gen<N>.txt` (sparse `<index> <name>`, no fillers),
>   written per generation because the phase-2 boundary reshuffles indices. Dumps made before
>   2026-08-17 have no names and `--lock` will refuse them — re-run the placement.
>
> *Rewritten 2026-08-17. This section was headed "Newly open" and 4 of its 6 entries (#25, #28, #29,
> #31) were **closed and already archived to [[history.md]]** — the most-read file in the repo was
> advertising finished work as open. Their full text is in history.md; only live items are below.*
>
> - **#32 — CLOSED 2026-08-17**, archived to [[history.md]]. All three items done. **The u-vs-v
>   question is settled: we track on `v`.** `snapshotBestPlacement()` stores `probe_pos` and HPWL is
>   measured there too (new `at_probe` arg on `computeTotalWirelength`/`computeWirelength_HPWL`), so
>   HPWL, overflow and the stored solution describe **one** position — XPlace's single `p`/`v_k`.
>   `BEST_SOL_MIN_ITER` is phase-relative. `syncProbeToCommitted()` deleted, folded into
>   `restoreBestPlacement()` (restores both halves) after its blocking comment's claimed perturbation
>   measured **bit-exact identical** — retracted in the code.
>   **A/B settled: KEEP 1.005** (`DSE_20260818_113716`, 28 designs × 2 arms, 56/56, 159.6 min).
>   1.005 → 1.0097 / 1.0126; 1.010 → 1.0097 / 1.0128 (median / mean DP).
>   ⚠️ **The real finding is that the knob barely binds: 1 design of 28 selects differently**
>   (ISPD2005 byte-identical across arms). So the effective n is **1, not 28**, and widening the
>   design set cannot help — the set was already everything. Where it binds (`mgc_des_perf_a`) 1.005
>   wins by 0.71 pp post-DP, and **DP amplified the penalty rather than absorbing it**, reversing the
>   #24 report §5 story that "more spread legalizes better". Unexplained: the three designs that
>   flipped in the 2026-08-10 A/B no longer do — plausibly #31's grid cap moving the overflow gate,
>   but that is a hypothesis, untested.
>   ⚠️ **pl_algo inherits the u-vs-v decision** — flagged in tasks.md #20 step 6, with the specific
>   trap: `sched_verify` checks the schedule, not the geometry, so it cannot catch a wrong choice.

The u-vs-v warning is kept live in summary.md's pl_algo section (not just here) since it bears on
the still-open #20 step 6.

> - **#39 — position dump format v2: CLOSED 2026-08-27**, archived to [[history.md]]. The dump now
>   carries what a GIF needs to show *mechanism*: `net_degree`, the Nesterov probe `v_k`, the
>   solver's own bin density (+ opt-in field, box-averaged to ≤256×256), and the per-node
>   wirelength/density gradient split + preconditioner — that last one captured inside
>   `combineGradients()`, the only place the two terms ever exist separately. `generate_viz.py`
>   reads them via `--underlay density` / `--color-by force|precond` / `--positions probe`, and
>   `tools/check_viz_dump.py` (new) asserts the dump against four structural invariants.
>   **Bit-identical with every channel ON**, verified on both a single-phase and a 3-generation
>   mixed-size run against their committed baselines — stronger than `make test-regress`, whose
>   frozen configs dump nothing. ⚠️ **Disk, not CPU, is the constraint**: forces are 20 B/node/frame,
>   so the 14-design suite at cadence 5 is **32 GB all-channels vs 9.6 GB with `dump_forces = false`**
>   against ~40 GB free. ⚠️ **Half of the original request was already built** — the "positions only"
>   comment in `default_config.toml` was three weeks stale (now fixed); check `PositionDump.cpp`
>   before scoping dump work. → [[REPORT_39_dump_v2_channels_20260827.md]]

## 2026-08-27 — evicted from summary.md: the `#3` cap→scale entry, WRONG since 2026-08-25

Found while landing #37. summary.md still carried `#3` as closed-in-favour-of-the-**scale**, which
`#35` reverted eight days earlier — and summary.md is injected into every session, so this was the
one always-loaded file actively contradicting `CLAUDE.md`'s divergence registry, `tasks.md`, and
the code. A session trusting it would have "restored XPlace faithfulness" by reverting a closed,
measured, Mark-authorized decision. Exactly the failure mode the one-in-one-out rule exists to
prevent. Replaced in summary.md with a pointer to the registry; original verbatim:

> - **#3 — fixed-density cap-vs-scale: CLOSED 2026-08-17.** Now a scale (`min(ρ,1)·td`), matching
>   `initializer.py:82`; was a cap (`min(ρ,td)`). Bundled into the same suite re-run as #32's 7a/7b
>   (Mark's call). Provably a no-op at td=1, so all 8 ISPD2005 designs are untouched by it —
>   `mms_adaptec1` re-baselined bit-identical. The remaining open item in #3 is the **per-row site
>   model** (ragged cores on 11 of 16 MMS designs), unrelated. See tasks.md #3.

**Current truth:** the fixed-density treatment is a per-bin **CAP**, `min(ρ, td)` — `#35`,
2026-08-25, the project's first registered deliberate divergence from XPlace, worth −2.38 pp of MMS
mean. `#36` (08-26) collapsed the two host copies onto `capFixedDensity`. See the journal entries
of 2026-08-25 and the divergence registry in `CLAUDE.md`.

## 2026-08-27 — #37: the "macro-excluded" overflow was never macro-excluded

Superseded number, recorded because it was quoted. `computeOverflow(exclude_macros=true)` was
called at the END of the run, after `freezeMovableMacros()` had made every movable macro FIXED — so
the flag matched nothing and the "macro-excluded" row was the plain exact overflow wearing a label.
`tools/benchmarks.py` pointed the XPlace Mixed-GP comparison straight at it.

On mms/adaptec1 the correction is **0.118 → 0.0702** against XPlace's 0.1306. The old number read
as "spread slightly better than XPlace at the handoff"; the true one says substantially better.
Any tier-3 flag in history.md derived from the macro-excluded column predates this and was computed
on the wrong quantity — **retracted, not merely stale**; see tasks.md #37.

The fix also moved `reportPhaseSummary()` after the phase-1 restore, so Phase 1 HPWL / Overflow
(smoothed) / Overflow (exact) now describe the placement phase 1 *ships* rather than its last
iterated one — XPlace's own Mixed-GP checkpoint. Those three values shift on every MMS run_summary
from this date. Reporting only: `test-regress` and `test-regress-slow` bit-identical, mms_adaptec1
(phase 2) included.

## 2026-08-17 (later) — evicted from summary.md when #32 and #14 closed

Moved verbatim under the soft cap. These closed on 2026-08-12; their task-indexed records are
in [[history.md]]. Kept here for the trail — the `tools/` triage in particular is the reason an
unlisted tool is now a visible defect rather than an unknown.

## Closed 2026-08-12
- **`tools/` triaged; every survivor now carries a status** (`331f1df`, closes a #1 bullet). The dir
  had grown past the point where useful and stale were distinguishable by inspection. 5 stale tools
  deleted — `xplace_gp_ref.py`, `collate_mms.py`, `make_scorecard.py`, `legalize_swonly_mms.sh`,
  `bench_swonly.sh` — each with zero references from any code, Makefile or skill, and each
  superseded by a named replacement. 2.1 MB of `adaptec1_*.png` run output was **moved, not
  destroyed**, to `.claude/2_ARTIFACTS/legacy_density_heatmaps/`. `tools/README.md` now has a
  **live / dormant** row for all 38 survivors, checked mechanically, so an unlisted tool is a
  visible defect. Kept as *dormant* rather than deleted: the OpenROAD opendp island (independent
  legalizer, binary still installed), `eval_overflow_xplace.sh`, `vcd_to_svg.py`.
- **#26 — fence regions** (details above). Decision: ignore them, document it, keep both benchmark
  variants. Guards against re-deriving this: the operational rules in `CLAUDE.md`, a warning in every
  run log, and both ISPD2015 harnesses now failing loudly (with the regeneration command) when
  `ispd2015_fix` is missing or older than the raw data.
- **The scoring pipeline is now TRACKED, in `vck5000/tools/`** — 10 scripts moved out of the
  gitignored `.claude/2_ARTIFACTS/`, where the guards above would have protected exactly one machine.
  `tools/README.md` has the run order and the rule for what belongs there: *anything that produces a
  number we quote is tracked; one-off experiment runners stay with the output.* Code moved, results
  did not — every runner writes to `$ARTIFACTS`, still defaulting to `.claude/2_ARTIFACTS/`.
  The move surfaced three live path bugs, all fixed: `run_suite.sh` and `run_lgdp_suite.sh` defaulted
  to `vck5000/2_ARTIFACTS/` (gone since 08-07), and `run_xplace_ref.sh` wrote ISPD2005 references to
  a **different file** than `run_xplace_ref_2015.sh` wrote the ISPD2015 ones. `analyze_full44.py` now
  exits loudly on a missing artifacts dir instead of printing a table of dashes.

## 2026-08-17 — evicted from summary.md under the soft cap

Moved verbatim when #32 (7a/7b) and #14 landed and summary.md went over ~200 lines. These were
closed on 2026-08-11 and are no longer live context; their task-indexed records are in
[[history.md]]. Kept here because the retraction trail is the point — #27 in particular is the
"check a design's inputs before reading its response to an algorithm change" lesson.

## Closed 2026-08-11
- **#22 — the 8 designs with no XPlace reference.** Resolved by #26: neither of that entry's two
  options was the answer — `ispd2015_fix` is generated by XPlace's own `data/fix_ispd2015_route.py`,
  not downloaded and not hand-built. All 8 now have a reference; the suite is 28 of 28.
- **#27 — `mgc_matrix_mult_a` was a stray space, not an algorithm failure.** Its
  `placement.constraints` was 25 bytes — `maximum_utilization=60% \n`, one trailing space more than
  every other design's. `readPlacementConstraints` tests `back() == '%'` to decide whether to divide
  by 100; the space defeats it, `stof("60% ")` returns **60.0**, and the design placed at
  `target_density = 60`: **29,779,040 fillers** for 149,650 movable cells, a filler area ~20× the
  die. **Fixed by deleting the space** (file now byte-identical to `mgc_matrix_mult_b`'s), and
  `readPlacementConstraints` now hard-errors on any value outside (0, 1].
  **3.2669 → 1.0171**; `divergence_guard` at 271 → **converged** at 715.
  ⚠️ **The benchmark fix is NOT tracked** — `benchmarks/.gitignore` ignores `ispd2015`, so a fresh
  clone or re-download reintroduces the bad file. Check:
  `wc -c vck5000/host/benchmarks/ispd2015/mgc_matrix_mult_a/placement.constraints` must be **24**.
  The new hard-error is what makes that recoverable rather than silently wrong.
  ⚠️ Its apparent +7.71% response to the preconditioner change was **noise** — a broken landscape
  reshuffling. Check a design's inputs before reading its response to an algorithm change.
  → [[_NEW_REPORT_27_matrix_mult_a_stray_space_20260811.md]]
- **Preconditioner always on + escalation unthrottled** (`3c70b38`). Two coupled faithfulness fixes,
  both about `precond_coef` — which feeds the per-node `precond_weight` **and** `precond_kappa`, and
  κ gates the every-3rd-iteration γ/λ throttle for every design.
  **(A)** `precond_coef` escalation hoisted out of `updateDensityWeight()` into `updatePrecondCoef()`,
  called outside the `perform_update` gate. XPlace's `step_precond_coef` is the one member of its
  `step()` trio with **no** `skip_update` guard — deliberately, since it is what ends the throttle.
  Gated, our `%20` grid could only fire where it met `%3`: **every 60 iterations, not 20**.
  **(B)** `auto_enable_preconditioning` removed (above).
  Suite effect: median **1.0113 → 1.0095**, ISPD2005 mean 1.0111 → **1.0052**, ISPD2015 ~0.4% worse,
  `divergence_guard` 10/28 → 8/28. `bigblue3` **−4.30%** (1.0565 → 1.0111, and it now *converges*);
  `mgc_des_perf_1` also recovered and now beats XPlace by 1.9%.
  ⚠️ **Not a uniform win.** Three designs moved the wrong way — `mgc_matrix_mult_a` +7.71% (but see
  #27, it is a parser bug), `mgc_superblue19` +2.26%, `mgc_superblue14` +0.79%.
  ⚠️ (A) is provably a **no-op** when the preconditioner is off — verified by reproducing a frozen
  baseline bit-for-bit with `enable_preconditioning = false` on the new binary.
  → [[_NEW_REPORT_26_precond_always_on_20260811.md]]

## 2026-08-25 (later) — D LANDED; `#35` closed; first registered deliberate divergence from XPlace

Mark's call: land D. "2.38 pp is noticeable, even though MMS isn't our main focus." So the
fixed-density formula is now the cap `min(ρ,td)` on the frozen binary — reverted from the faithful
scale in all four sites (`Grid::clampFixedDensity` canonical, `Density.cpp::computeOverflow`,
`density_bin.hpp`, `density_bin_model.cpp`), each carrying a comment that names it a deliberate
divergence, not a bug. Regress baselines regenerated for the two td<1 designs (reason recorded
in-file); the landing reproduces D's final positions bit-for-bit (`pci_bridge32_b` sha
`43fa7e73a889`). td=1 `mms_adaptec1` re-ran bit-identical at 1274 iters — the no-op-at-td=1 claim,
verified, so nothing on ISPD or the td=1 half moved.

**This is the first entry in a new `CLAUDE.md` section, "Deliberate divergences from XPlace."**
`CLAUDE.md` already carried the rule that divergences must be *deliberate and documented*, but had
no registry of the ones actually taken — so a divergence lived only in scattered code comments and
was one "let me make this faithful again" away from silently regressing. The registry is the
always-loaded backstop; the four code comments are the point-of-divergence claims. Where I'd been
wrong earlier in the day and Mark corrected me (fillers idempotent) is now moot; the one lead left
un-chased is the fixed-node √2-field-inflation divergence, recorded in #35 as the not-taken
keep-faithful path.

Landing commits on top of the doc-only `24c500b`. sw_only was frozen; this is a Mark-authorized
change to the freeze, which is the only thing that updates the frozen binary.

## 2026-08-25 — experiment D: `#3` IS the whole MMS regression, and reverting it beats even pre-`#3`

The missing cell from the #35 handoff (state "D": `#3`'s formula reverted to `min(ρ,td)` in all
four sites, **everything else held at HEAD**) is now run — `DSE_20260824_161319`, 16/16, 245 min.
D isolates `#3` exactly, where the 2026-08-14 baseline confounded it with `#32`'s 7a/7b. Result:

- **D vs C (HEAD) = `#3` alone = −2.38 pp of MMS mean** (1.0347 → 1.0110). The td-split is
  perfectly clean: all 8 td=1 designs flat (±0.04 pp, `#3` is a provable no-op there), all 8 td<1
  recover, magnitude tracking (1−td). adaptec5 −14.57 pp (recovers the +15.02 it regressed under
  `#3`), newblue1 −8.47, newblue4/5 −5.2. Internal consistency exact — adaptec5 lands at 1.0501,
  ~its pre-`#3` 1.0456.
- **D (1.0110) beats even pre-`#3` A (1.0161)** by 0.52 pp, because D keeps 7a/7b (bigblue3 −8.12)
  and the rest of HEAD that the 2026-08-14 A lacked. So reverting `#3` while holding everything
  else at HEAD is the best MMS result on record.

The handoff's decision gate ("if D ≈ 1.0161, `#3` alone is the whole regression") is resolved
past its own threshold: `#3` alone is the whole thing, cleanly.

**Two of the handoff's three leads died in static reads, and I was wrong to weight lead 2.** Mark
called it: recreating the fillers at the phase boundary is idempotent — `freezeMovableMacros` →
`computeAreaBreakdown` moves macro area movable→fixed, so `addFillers`'s inputs are invariant and
the td-raise never fires (confirmed in the D logs). Lead 1 (macro deposit weight) is also dead:
the area-conserving weight is exactly 1.0 for any node ≥ √2 bins, and XPlace zeroes the frozen
macro out of the movable field just as we do. **One live faithful-vs-us divergence remains,
untested:** our density *field* runs FIXED nodes through the √2 inflation; XPlace's
`init_density_map` deposits them at raw size. That is the lever for a keep-`#3`-and-fix path.

**Tree state:** D was a throwaway — source reverted (`git apply -R`), regress bit-identical, so
**frozen HEAD is unchanged**; running D landed nothing on the frozen binary. What DID land
(`289b45d`): the two stale `clampFixedDensity` comments in `Density.cpp` corrected to name
saturate-then-scale, and the row-site-model improvement brief. The `#35` decision — accept D
(−2.38 pp but un-faithful, overriding `CLAUDE.md`'s prefer-XPlace rule, needs Mark's call) vs
keep `#3` and fix the fixed-node field divergence — is now sharply posed and still Mark's, with
sw_only frozen. `scratch/experiment_D.patch` reproduces D on demand.

## 2026-08-21 -- evicted from summary.md: the 2026-08-17 golden and 2026-08-19 MMS-regression narration

Superseded by TODO #34's fix (`02464d0`) and the 2026-08-21 re-runs. Kept verbatim -- both blocks
were the live "where things stand" text in summary.md between 2026-08-17 and 2026-08-21 and the
retraction trail is the point. Current state: `.claude/2_ARTIFACTS/results/
GOLDEN_sw_only_frozen_20260821/` (ISPD) and `.claude/2_ARTIFACTS/results/MMS_sw_only_frozen_20260821/`
(MMS, not golden -- see TODO #35).

> - GOLDEN -- median HPWL ratio 1.0097, mean 1.0126, over ALL 28 ISPD designs (legal-vs-legal,
>   2026-08-17, 28/28 in 80.6 min). 22/28 within +-2%, better than XPlace on 6. Archived 2026-08-19
>   to `GOLDEN_sw_only_frozen_20260817/` (later renamed `SUPERSEDED_sw_only_20260817_pre34/`). Data
>   produced at `821a9c8`; frozen commit `64cfa0e`, believed behaviour-neutral at the time -- this
>   later turned out to still be a two-commit gap on top of a THIRD problem (#34), not the neutral
>   commit itself. 2026-08-15 -> 2026-08-17 table: ISPD2005 1.0053/1.0052 -> 1.0057/1.0057,
>   ISPD2015 1.0113/1.0138 -> 1.0101/1.0153, all-28 1.0095/1.0113 -> 1.0097/1.0126. Attributed to
>   #32's 7a/7b + #3's cap->scale bundled into one run; ISPD2005's +0.05pp isolated as 7a/7b alone
>   since #3 is a provable no-op at td=1.
> - MMS (16 designs) IS UNMEASURED ON THE FROZEN BINARY -- the 2026-08-14 numbers (median 1.0138 /
>   mean 1.0161) predate #32/7a-7b and #3. RUN LANDED 2026-08-19 (`DSE_20260819_152124`) and
>   REGRESSED: median 1.0137 -> 1.0192, mean 1.0161 -> 1.0351. Split by td: td<1 (8 designs) all
>   worse, mean +4.99pp; td=1 (8 designs) mean -1.19pp, i.e. 7a/7b alone is a WIN on MMS. Found a
>   real inconsistency while checking it -- `computeOverflow` still used the pre-#3 cap under a
>   comment claiming it mirrored `clampFixedDensity`. Opened as TODO #34. Also closed #30's
>   never-done tier-3 spot-check (16/16 references matched `_XPLACE_MMS_FINAL`).
>
> **What actually happened next (TODO #34/#35), for continuity:** fixing the metric inconsistency
> (`02464d0`) improved ISPD (mean 1.0126 -> 1.0112) but moved MMS's mean by only 0.04pp (1.0351 ->
> 1.0347) -- FALSIFYING the hypothesis that the stale metric was driving the MMS regression. The
> regression is intrinsic to `#3`'s solver-field formula itself on macro-heavy/mixed-size designs,
> a mechanism still under investigation as #35.

## 2026-08-17 — sw_only FROZEN; evicted "Closed 2026-08-09" from summary.md

Mark's call: sw_only functionality is frozen at parity (median 1.0096 / mean 1.0113 legal-vs-legal,
28 ISPD designs), and pl_algo (#20) becomes the active thread. The reasoning that decided it:
pl_algo's algorithm is pinned to the 2026-07-14 sw_only, so every further sw_only change was
another port — freezing is what makes #20 bounded, not a pause.

Evicted from summary.md the same day under the one-in-one-out rule (verbatim, none of it is a
standing decision a session must not re-derive — all three are recorded in history.md by task):

> ## Closed 2026-08-09 (three low-risk items, both test suites green)
> - **#19** — pl_algo's `dff`/`dff_coef` renamed to `kappa`/`kappa_coef`; `make test` numbers
>   byte-identical, so it is a pure rename. **New:** `host/src/pl_algo/` still gates on the *real* dff —
>   the pre-#19 bug, still live there, now tracked under #19.
> - **#11** — the self-contradicting `macro_td_expand_ratio` entry resolved from the code: the toggle is
>   gone, the faithful branch is unconditional, and the "re-test unblocked by #19" note is moot as
>   written (re-testing means re-adding the branch). Whether that is worth doing is Mark's call.
> - **#17** — `readDEF()` names the file it wanted instead of printing an empty path. Diagnosis only;
>   the `floorplan.def` hardcoding stands.

The #19 "still live there" bullet is **not** dead with this eviction — it was re-filed the same day
as **↪ pl_algo** in tasks.md #19 and folds into #20 step 2.

Also rewritten in summary.md that day: the section headed **"Newly open"**, in which 4 of 6 entries
(#25, #28, #29, #31) were closed and already archived to history.md. The most-read file in the repo
was advertising finished work as open.

---

## Superseded headline HPWL-ratio snapshots (sw_only vs XPlace)

### 2026-08-10 — "median 1.0113, mean 1.1218" (pre-`3c70b38`)
> **Median HPWL ratio 1.0113 vs XPlace** over **19 scored ISPD designs** (legal-vs-legal, re-run
> 2026-08-10 on the post-#23 binary). 12/19 within ±2%, better than XPlace on 4. **Quote the
> median** — the mean (1.1218) is one broken design, `mgc_matrix_mult_a` at 3.03× (GP dies at
> iteration 290); excluding it the mean is 1.0159. 9 designs unscored (#22 fence regions).
> → [[_NEW_REPORT_performance_snapshot_20260810.md]]

Not withdrawn — **directly comparable**, same 19 designs, same two-stage method, same references.
The delta is exactly one commit. That report's §2 method section still governs.

### 2026-08-07 — "1.0090 over 33 scored designs"
> **Median HPWL ratio 1.0090 vs XPlace** over 33 scored designs (44-design suite, legal-vs-legal,
> 2026-08-07). 25/33 within ±2%, better than XPlace on 7. **Quote the median** — the mean (1.087)
> is one broken design. → `[[_NEW_REPORT_performance_snapshot_20260807.md]]`

**Withdrawn, not corrected — the two are not comparable.** That figure spanned all three tiers
(33 of 44, including 16 MMS); the new one is ISPD-only (19 of 28). Two independent reasons it
could not stand: its cited report **never existed** in `1_REVIEW/reports/`, so which designs were
scored and which inflated its mean were unrecoverable; and its stage-1 GP inputs predated the #23
fix, with a third of the ISPD2015 tier frozen (`mgc_superblue12` carried a 7.05e+09 post-DP HPWL
— XPlace's legalizer fed cells stacked at die centre). **Do not average the old and new numbers.**
The MMS side still rests on `lgdp_suite_results.tsv`, valid but scored under a different harness.

---

## Dated closed narration, evicted from summary.md's soft cap

### 2026-08-10 — #24 "code DONE", #23 baselines
> - **#24 code DONE** — best-solution tracking rebuilt to match XPlace: three trackers
>   (`best_primary`/`best_aux`/`best_rollback`), **each with its own geometry buffer**, one shared
>   `selectBestSolution()` (`get_best_solution`, param_scheduler.py:540-577). Two defects, only one
>   of which was known: the shared buffer (17 of 29 runs shipped a placement the log did not name),
>   and a **torn restore** — density deposits at `probe_pos`, which the restore never touched, so
>   every reported overflow described the *last iteration* rather than the shipped placement. That
>   second one produced #24's original evidence, so the ticket's stated proof was misattributed.
>   All three suites green; 3 baselines regenerated with `--reason`.
>   ⚠️ **The rule does not always ship the spread-out placement** — aux 8 / primary 11 over 29
>   traces, and the *bug* shipped spread nearly always. A/B on the 0.5% budget says **keep XPlace's
>   1.005**: 1.010 buys ~35% less overflow for ~0.5–0.7% GP HPWL and DP recovers only 41–74% of it.
>   **Two decisions still open** (fix (B)'s scope → possible MMS re-run; n=2 on the A/B).
>   → [[_NEW_REPORT_24_best_solution_trackers_20260810.md]]
> - **#23 the fix** — `init_step_seed` scaled by site width. Regress baselines for
>   `mgc_fft_a` / `mgc_pci_bridge32_b` regenerated with `--reason`; `mms_adaptec1` untouched
>   (⚠️ superseded — #24's fix (B) changed `mms_adaptec1`, see above).
> - **#23 bullet 2** — `estimateInitialStep()` now hard-errors on a zero/NaN BB step instead of
>   no-opping to max_iterations. `make test-regress` bit-identical; error path exercised directly.

**Superseded 2026-08-17 by #24's close.** Both "decisions still open" resolved: fix (B) was scoped
to the final restore only (`syncProbeToCommitted()`), and its premise ("scoping it leaves MMS
bit-identical") was itself wrong — MMS moves under #24's *selection* fix regardless of (B)'s scope,
via `beginFixedMacroPhase`. The MMS suite was re-run 2026-08-14 (16/16, DP ratio median 1.0138).
The A/B's n=2 and the two further faithfulness gaps found while auditing the close (u-vs-v
snapshot position, `BEST_SOL_MIN_ITER` absolute-vs-phase-relative) carry forward as **#32**. Full
record: `history.md` #24.


## 2026-08-27 — evicted from summary.md (one in, one out)

Displaced by #39's entry. Verbatim as it stood; the full record is `history.md` #24, and the
narration it itself superseded is above under the 2026-08-17 entry.

## Closed 2026-08-17
- **#24 CLOSED** — best-solution tracking now matches XPlace's `get_best_solution`: three trackers
  (`best_primary`/`best_aux`/`best_rollback`), each with its own geometry buffer, one shared
  selection rule. Fixed a shared-buffer defect (17/29 runs shipped a placement the log didn't name)
  and a torn-restore defect (reported overflow described the last iteration, not the shipped one).
  MMS suite re-run 2026-08-14: 16/16, DP ratio median 1.0138 / mean 1.0161. Two remaining
  faithfulness gaps (snapshot position u-vs-v; `BEST_SOL_MIN_ITER` absolute-vs-phase-relative) and
  the A/B's n=2 spun off to **#32** rather than left open here.
  → [[_NEW_REPORT_24_best_solution_trackers_20260810.md]]. Superseded prior narration: [[journal.md]].

**2026-11-04 (#48)** summary.md snapshot superseded: "Vivado synth 10-30: NOT met, 4.062 ns (504 endpoints, one path: `drain_banks` stall logic → shared URAM port mux → `EN_A`); next close it, then macro tiles". The mux reading was retracted 10-30; `read_nb` closed it 11-04 (2.883 ns).
