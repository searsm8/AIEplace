# Summary — project status at a glance
*Updated 2026-12-28. Branch `pl_algo`. If this file and the code disagree, the code wins — say so.*
> **Soft cap — one in, one out.** Current state only, ~2 screens. To add a line, remove one:
> superseded snapshots & dated "Closed" narration → [[journal.md]]; finished task sections → [[history.md]].
> If it's done and no longer live context, it isn't "where things stand" — evict it.

## Two threads
- **sw_only** — CPU golden reference; goal is to match XPlace. **FROZEN 2026-08-17 (Mark's call).**
  Parity reached; no further algorithm/behaviour changes without an explicit decision. Cleanup,
  tooling, docs and tests are NOT frozen. `make test-regress` bit-identical is now the contract.
  **One authorized exception (#49, Mark, 2026-10-16):** the HPWL metric sums in double (it read
  0.39% low on bigblue4 in float). Post-DP HPWL unchanged (+0.015% mean, 13 large designs); reported GP
  HPWL now correct, up to +0.46% on bigblue4. Regress baselines regenerated. [[REPORT_49_hpwl_double_sum_20261016.md]]
- **pl_algo** — move the whole placement iteration onto the PL. **The active thread**, now as
  **#45**: integration restarts in a new top-level `/AIEplace/pl`, slot order everywhere; the
  `vck5000/` tree becomes read-only legacy until it is deleted. Why freezing came first: pl_algo's
  algorithm is pinned to sw_only, so every further sw_only change was another port.

## Where sw_only stands (frozen — this is the final state, not a waypoint)
- 🏆 **GOLDEN (2026-10-19, `077b4c4`, nets ≤ 96 pins + #49's double HPWL) — ISPD median 1.0095 /
  mean 1.0116** (28/28, 23 within ±2%, better on 5); **MMS median 1.0136 / mean 1.0158** (16/16).
  `.claude/2_ARTIFACTS/results/GOLDEN_sw_only_frozen_20261019/` and `GOLDEN_mms_sw_only_frozen_20261019/`:
  **read the READMEs before quoting.** ISPD is net-neutral vs 08-25. MMS +0.48 pp is mms/adaptec2
  (+5 pp), which is noise: 1-ULP `init_gamma` nudges span 1.0274..1.0799 there. The 08-25 goldens
  (bannered) are in journal.md.
- **MMS (16 designs) — #35 CLOSED 2026-08-25, regression fixed.** Root cause was `#3`'s faithful
  scale (`Grid::clampFixedDensity`, `min(ρ,1)·td`) hurting macro/mixed-size convergence. Fixed by
  **landing experiment D**: reverted the fixed-density formula to the cap `min(ρ,td)` in all four
  sites (the two host copies since unified into one `capFixedDensity`, #36 2026-08-26) — a
  **deliberate, Mark-authorized divergence from XPlace** (registered in `CLAUDE.md` under
  "Deliberate divergences from XPlace"), worth **+2.38 pp of MMS mean** (D vs HEAD: 1.0347 →
  **1.0110**, cleanly isolated; D beats even pre-`#3` 1.0161). Isolating run
  `vck5000/results/DSE_20260824_161319/`. Regress baselines regenerated; td=1 `mms_adaptec1`
  bit-identical (the cap is a provable no-op at td=1, so no ISPD/td=1 design moved). #34's earlier
  metric-consistency fix was falsified as the cause but kept on its own merits. The not-taken
  keep-faithful-and-fix-the-fixed-node-field alternative is recorded in #35.
  ⚠️ `.claude/2_ARTIFACTS/results/DSE_20260814_152306/` stays undeleted — the only surviving
  pre-#3 reference now that the intermediate 2026-08-19 broken run has been pruned.
- Landed: two-phase mixed-size flow + LP macro legalization; #19's two XPlace faithfulness fixes
  (overflow excludes fillers; the γ/λ throttle gates on preconditioner κ). Both toggles retired
  2026-08-07 — faithful behaviour is now unconditional.
- **The preconditioner is ON for every design as of `3c70b38`** — `auto_enable_preconditioning` is
  gone. It had been OFF on all 28 ISPD designs since 638b9a8, which also froze `precond_coef` at
  1.0, which is the *only* thing that carries κ out of the γ/λ throttle window. Setting
  `enable_preconditioning = false` is now a diagnostic only, and a trap.
- **#23 (2026-08-10): `init_step_seed` is in SITE WIDTHS** — 4 of 5 dead ISPD2015 designs converge;
  `mgc_des_perf_b` places but stops at `divergence_guard` (889). Full bullet: journal.md 2026-12-09.
- **#26 — fence regions: scored, measured, priced, and CLOSED** (2026-08-12). **Decision (Mark): we
  do NOT implement fence regions — we ignore them, as XPlace does, and say so.** ⚠️ `CLAUDE.md`
  carries only the two *operational* rules (how to regenerate `ispd2015_fix`, keep the fenced
  originals); the **decision and its reasoning live in `history.md` #26 and the report**, so this
  bullet is the always-loaded statement of it. Three things worth carrying forward:
  - **`ispd2015_fix` is GENERATED, not downloaded** — `cd ~/phd/Xplace/data && python3
    fix_ispd2015_route.py` builds all 20 from the raw data (a symlink to our own benchmarks).
    The regenerated `mgc_pci_bridge32_b` DEF is byte-identical to the copy its reference came from.
  - **We violate the fences badly: 59–94% of constrained cells land outside their region.** The
    contest's own legalized solutions score 0 of 190,010 through the same checker
    (`vck5000/tools/fence_check.py --expect-legal`), which is what makes that a measurement.
  - **~10 pp of our margin on those 9 is the constraint, not the placer** — we beat the contest's
    legal solutions by 2.6% on the 11 unfenced designs and 12.5% on the fenced 9.
  → [[_NEW_REPORT_26_fence_regions_20260811.md]]

## Where pl_algo stands — THE ACTIVE THREAD (state 2026-12-28)
- **#45 — integration in `/AIEplace/pl`.** These are standing decisions (Mark, 10-06):
  - slot order for every per-node array;
  - one parse feeds both the software and the PL;
  - control stays on the CPU, a few scalars per iteration (#44 arm B);
  - no caching;
  - `vck5000/` retires once its pieces have moved; `origin/geert` stays separate.

  The golden is sw_flat. Its default switches are bit-identical to sw_only; its `pl+Bprime` and R24n36 switches
  give the device arithmetic. **R24n36 fixed point is the default device gradient** (Mark 11-19, registered
  divergence). The step-by-step record up to 11-16 is in journal.md under 2026-12-09.
- **Every stage of one iteration has run on the VCK5000 and matched sw_flat** (detail in milestones.md):
  - gradient + update (partial top): 250 MHz, bit-exact, bigblue4 22.2 ms per iteration without density (11-10);
  - density chain (deposit → field with the 8-lane AIE FFT → 4-lane gather): 3/3 designs, rho and gather
    bit-exact, 22.36 ms on bigblue4 ([[REPORT_45_density_kernel_20261126.md]], 11-26);
  - field solve alone: efield_CU 2.66 ms and 71 mJ per solve, against Geert's 96-lane build at 4.64 ms and
    191 mJ (12-07);
  - AIE field math (0 PL DSP) and AIE WA gradient in one `combined_card` xclbin at 250 MHz, both pass on the
    card (12-08, branches below).

  **The 11-02 blocker is gone:** the AIE FFT no longer goes wrong after the first frame.
- 🏆 **The whole design runs full iterations on the VCK5000 (2026-12-24, `full_card_12`, 200 MHz)** and matches sw_flat:
  - fft_a (1 and 10 iterations) and adaptec1 (10): bit-exact, except the field (rel_rms ≤ 2.8e-7) and gradient (≤ 2.8e-6).
  - bigblue4: the 29-iteration trace ends within 1.3e-5 of sw_flat's HPWL. Its cell positions were not compared.
  - **97.4 ms per iteration on bigblue4** (grid 1024), vs XPlace's 10 ms on a 3090. STEP 13.0, gradient 34.4 beside deposit
    15.5 + field 2.8, gathers 27.5, COMBINE 18.6, host schedule 3.6. [[REPORT_45_full_card_host_20261223.md]]
- **Not done: a finished placement on the card.** The longest run stopped at 30 iterations, overflow 0.869 (stop test 0.07).
- **Known speedups, not yet on the card:** gathers beside the gradient (host only, coded, est. ~81 ms); burst STEP's and
  COMBINE's two slow streams (est. ~69 ms with both, new link); the wider AIE gradient below; density back to 4 lanes.
- **Gradient: the AIE, decided (Mark, 2026-12-10).** full_card_12 carries the old 4x28 layout (15.7 ms per axis on bigblue4).
  Wider PLIO alone on the card: **16x7 4.70 ms, 8x14 4.98 ms**, vs the PL's 4.26. Two-port builds of both route at 250 MHz, not run
  yet. The gather stays on the PL (Mark 12-03). [[REPORT_45_aie_vs_pl_gradient_20261209.md]]
- **Merged into `pl_algo` 2026-12-28:** full-card-host (with density-squeeze, cut-the-fat, aie-field-math, placer-pl), aie-vs-pl-grad
  (with aie-hpwl-grad), iteration-animation. **Still separate:** `u55c`, `claude/u55c-migration-plan-c3a9f8`,
  `claude/youthful-wilson-bec6cd` and `claude/v80-pilot-18dd4d` (other chips, pushed); `claude/aie-gather-math-e0fbf2`,
  `claude/bin-density-cu-4fbfc0`, `claude/update-margin-ed7d28` and `bin-density-real-fixtures` (local only, keep or drop).
- **Waiting on Mark:** 8x14 or 16x7 for the next full link; the thesis claim (speed, energy or characterization); a Card Window;
  the talk with Geert before `pl_algo` goes to `main`.

  → what is left, in order: [[REPORT_project_status_and_workflow_20261208.md]] §4 (supersedes the steps in
  [[PLAN_project_completion_20261110.md]]); [[PLAN_45_integration_20261006.md]]
- **Building blocks (#41/#42, closed 2026-10-06; history.md):** chunked gradient tier-1 exact, II=1,
  post-route 3.955 ns vs 3.33; one axis 256 of 463 URAM; FM 1 pass 0.38× externals.
- **#48 phase 2 — overflow map = B' (Mark, 2026-10-14; measured 10-15).** The device reduces the overflow
  from its own solver map after the cells, before the fillers, over an EXACT-size fixed base (XPlace's one
  deposit, no extra URAM). sw_flat switches `overflow_map`/`fixed_base`; B' == sw_only's metric (38/44
  bit-equal, rest rounding); B without the exact base reads 1.3-6.7% low on bigblue2/3/4. Trajectories
  within noise. **Device side landed 10-15:** `bin_density_CU` reduces between cells and fillers (tree
  sum, so within 3.9e-6 of a double sum, 44/44; C-synth `reduce` II=1, ~0.22 ms at 1024).
  → [[REPORT_48_overflow_map_20261015.md]]
- **#48 — `bin_density_CU` (renamed 10-19) accumulates in fixed point (Mark).** sw_flat models it:
  18.18 in one 36-bit URAM word per bin (8K × 36, 128 URAMs at 1024). Peak ρ 95,408 bins (mms/newblue4,
  iteration 4). Exact integer sums, so the map is order-independent and the overflow beats float; drift
  in noise on 5/5 (bigblue4 +0.002%). **10-20: F per design from the total-area bound (never overflows;
  F = 14..23), and one cell per cycle: 4×4 banks + forwarding, II = 1, bit-exact 44/44, forwarding proven in
  RTL co-sim (depth 4 fails, 5 passes).** → [[REPORT_48_bin_density_fixed_point_20261019.md]] **10-27: bin index
  by multiply** in golden and device (registered divergence; drift nil on 4/5, in noise on bigblue4; ~63 K LUT saved over 8
  producers) → [[REPORT_48_multiply_bin_index_20261027.md]] **10-28: banked deposit 656 DSP, drain timing met in
  Vivado synth (2.93 ns at 3.33)**; → [[REPORT_48_drain_timing_20261028.md]]; **10-29: 64-bank RTL co-sim: forwarding distance 4, depth 6 kept, no
  deadlock** → [[REPORT_48_banked_cosim_20261029.md]]; **10-29: folded — `bin_density_CU` IS the 8-producer, 64-bank
  module** (44/44 bit-equal, csynth 2.571 ns / 689 DSP / 517 K LUT 57 % / 128 URAM, CU co-sim distance 4); **Vivado
  synth 11-04: met, 2.883 ns at 3.33** (WNS +0.447; `read_nb` took the never-true FIFO stall off the URAM enables);
  next macro tiles → [[REPORT_48_fold_banked_into_cu_20261029.md]]; **force gather 11-06:** separable golden + per-axis
  COMBINE landed (bit-exact), `density_force_CU` in progress → [[PLAN_48_density_force_20261106.md]]
- **#47 — the borrowed-copy exchange replaced the chunk mailbox (2026-10-09; "tail" renamed "borrowed"
  2026-10-26).** Rule C6: a macro pin is never borrowed (the macro is). Rule C7: a chunk's borrowed
  copies sit in its borrowed rows, one block per owner; owners write / read them through a 32 x 256 row
  buffer replaying host-scheduled ops (B3, deleted 2026-10-29). C8: shared-first owned rows. bigblue4 at
  1 M: 2.49 M -> 1.57 M cycles per axis. **B4 = A (Mark, 2026-10-09): device side DONE 2026-10-29** --
  the exchange in `iteration_update_CU`, the passes out of `hpwl_gradient_CU` (modeled 0.98 M); the packer
  still emits B3's unused op lists ([[REPORT_47_pass_removal_20261029.md]], [[PLAN_47_borrowed_copies_status_20261026.md]]).
  **R (resident shared region) CLOSED 2026-10-19, measured, not chosen; B4 stays the plan.** Modeled 1–4 pp
  faster than B4 and global colouring is free, but the region is 25% of capacity at K=3 and ≥ 100% at
  K=6 (512 K run); a sliding window (first→last user chunk) equals it at K ≤ 3 and is 39–58% at K=6.
  Only per-chunk tails scale to K=6.
  → [[PLAN_47_mailbox_redesign_20261006.md]]
- **v1 scope DECIDED (Mark, 2026-08-28; control placement 2026-10-06):** phase-1 GP, data
  device-resident, control on the CPU (#44 arm B). **No phase 2, no backtracking** (deferred until needed). **pl_algo pins to the frozen sw_only HEAD.** (Third §10
  question — grid-1024 A/B vs per-design `-DPL_GRID` — still open.)
- Items re-filed here from the sw_only list on 2026-08-17 (marked **↪ pl_algo** in tasks.md):
  **#15** entirely (net-local frames — PL precision, expects no sw_only HPWL movement), **#23**'s
  initial-step mirror, **#19**'s live pre-#19 dff gate in `host/src/pl_algo/`, and **#6c** operator
  skipping (now an *Improvements* bullet, but wanted during step 6, not after).
- ⚠️ **pl_algo inherits sw_only's u-vs-v decision (settled by #32, closed 2026-08-17): track on `v`.**
  HPWL, overflow and the stored solution all describe the lookahead `v_k`, not the committed `u` —
  flagged in #20 step 6 (history.md; now #45 step 7), with the specific trap that `sched_verify` checks the schedule,
  not the geometry, so it cannot catch a wrong choice there.

## Open
- **#33 — the aux ACCEPT budget is hardcoded and has never been swept** (opened 2026-08-17, from
  #32). XPlace has **two** 0.5% budgets: an accept rule in `update_best_sol`
  (`param_scheduler.py:436` — ours is a hardcoded `1.005f` in `Output.cpp`) and the preference test
  #32 just settled (`:568` — our `aux_select_hpwl_ratio`). They are independent knobs that share
  a literal upstream. Next step is a cheap diagnostic (how often does the accept rule fire?) before
  spending another suite on it. ⚠️ Do **not** collapse the two onto one config value — that asserts
  an equality XPlace does not.
- **#3 — fixed-density: the CAP `min(ρ,td)` is current, and it is a KNOWING divergence.** #3's
  cap→scale close (08-17) was reverted by **#35** (08-25, Mark-authorized, −2.38 pp MMS mean) and
  the two host copies collapsed onto `capFixedDensity` by **#36** (08-26). ⚠️ Do not "restore
  faithfulness" here — see `CLAUDE.md`'s divergence registry first. *(The old scale entry said the
  opposite and stood for 2 days after #35; evicted to journal.md 2026-08-27.)* #3's remaining open
  item is the **per-row site model** (ragged cores on 11 of 16 MMS designs), unrelated.
- **#37 — the "macro-excluded" overflow was never macro-excluded** (landed 2026-08-27). It ran
  after the phase-2 freeze, when the macros are FIXED and the flag matches nothing, so it equalled
  the plain exact overflow while `benchmarks.py` aimed the XPlace Mixed-GP comparison at it. Now
  measured at the phase-1 checkpoint, after the best-solution restore, like XPlace's. mms/adaptec1
  **0.118 → 0.0702** vs XPlace 0.1306. ⚠️ **Macro-excluded comparisons in history.md are retracted,
  not stale** — re-derive before quoting. Phase 1 HPWL/overflow rows also shift (they now describe
  the shipped placement, not the last iterated one). Bit-identical on all three regress designs.
- **#38 — is `MacroLegalize.cpp` (~600 lines) redundant?** XPlace re-legalizes our macros itself on
  every scored run (`detail_placement.py:374`, unconditional in `run_lg`), so it earns nothing at
  scoring time — but it runs *inside* phase 2 and conditions the GP result, so deleting it is not
  free. `macro_legalization = true|false` A/B over MMS decides it. See tasks.md #38.

## Also open
- **#43 — native parser (CLOSED 2026-10-06; history.md).** `DesignReader.cpp` replaced Limbo (all 44
  parse 5.3× faster). Limbo itself removed 2026-10-22: `make test-parser` compares against its
  frozen dump hashes (#9). ⚠️ Touching `DesignReader.cpp` or a `DesignSink` (`DataBase`, beat_packer's
  `native_netlist.hpp`) → run `make test-parser` AND `make -C bring_up/beat_packer check-reader`.
- **#44 — host control vs PL control (opened 2026-10-05, Mark).** XPlace runs its schedule on the
  CPU and pays only ~3–4 scalar readbacks per iteration. Build both arms (resident `MODE_PLACE` vs
  per-iteration launch + host schedule) and A/B on real HW. Step 1: time the bare XRT round trip.
- **#21 — repo restructure.** Change A (host to top level) landed 2026-09-09 (`05b35bd`); #45 does
  the rest (`pl/` at top level, `vck5000/` retired). **`origin/geert` is still NOT merged** (12
  commits ahead, checked 2026-10-06); his `host/src/v2/` is a second from-scratch LEF/DEF host, which
  matters to #45's "one parse".

