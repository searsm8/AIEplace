# REPORT: where AIEplace stands, what finishes it, and how to work faster (2026-12-08)

Written from `summary.md`, `tasks.md`, `milestones.md`, [[PLAN_project_completion_20261110.md]], `git log` on
`pl_algo` and on every unmerged branch, the reports on those branches, the trail learnings since 11-10, and
the session list. I built nothing new. The only things I ran were the trunk gates (section 6). Time estimates are
my own, from the pace since 11-10, not measured. Meow.

## 1. Headline
- **The 11-10 plan's steps 1 to 3 are done, all on the card.** Every piece of one iteration has run on the
  VCK5000 and matched its golden: the gradient, the update, the deposit, the field and the gather. The AIE FFT
  blocker that the plan called "the least certain item" is gone. Geert's 8-lane DSPLib lane works, and so do
  our 8-lane efield_CU and the AIE field math.
- **Nothing has yet run a placement loop on the card.** That is the one thing left between the project and its
  headline result. The obstacle is fitting the pieces together on one device. Correctness is no longer the
  question.
- **The docs everyone loads are three weeks stale.** `summary.md` and the Active Task line both say 11-16. Since
  then there have been ~150 commits, 4 milestones, and 7 branches that are not merged and not mentioned in
  `summary.md`. A new session that trusts `summary.md` would start from the wrong picture (for example, that the
  AIE FFT is broken).
- **The speed story needs a decision soon.** The measured stage times add up to roughly 40-60 ms per bigblue4
  iteration, against XPlace's 10 ms on a 3090 (section 3). Our 11-18 relevance scan already concluded that the
  defensible thesis claim is energy, not speed. **XPlace's GPU energy per iteration has never been measured.**
  It is cheap to measure on this box, and it decides how the thesis is framed.

## 2. What changed since the 11-10 plan
| 11-10 plan step | state 2026-12-08 | evidence |
|---|---|---|
| 1. partial top on the card | **done** 11-10: gradient + update, 250 MHz, bit-exact, bigblue4 22.2 ms/iter (no density) | milestones 11-10 |
| 2. density map + force on PL | **done on the card** 11-26: deposit → field → gather, 3/3, 22.36 ms/call on bigblue4 | [[REPORT_45_density_kernel_20261126.md]] |
| 3. field solve (risk item) | **done on the card**: efield_CU 2.66 ms/solve, 71 mJ (Geert 4.64 ms, 191 mJ); AIE field math (0 DSP on PL) passes on the card in `combined_card`, ~2.78 ms | [[REPORT_45_efield_CU_final_20261125.md]], `624c338` (branch) |
| 4. make it all fit | **open, now the critical path.** One kernel failed (`ft_pb` Fmax ~220 MHz, slices 89 %). Multi-kernel `placer_pl` went through 10 link tries; the outcome of try 10 is recorded nowhere in the repo. The AIE offloads below free PL area | [[HANDOFF_45_full_top_20261117.md]] §4.6, `claude/placer-pl-8832fa` |
| 5. compose the iteration | model gates exist (`check-placer-pl`, bit-exact apart from the float FFT); nothing on the card | `claude/placer-pl-8832fa` |
| 6. measure | tooling exists (`dse.py --placer sw_flat_device`, the sw_flat DEF writer, `pl/card make report` with energy); no full-loop numbers | `58ba7d8` |
| 7. close out | not started; `vck5000/` is still 65 GB and in use by tools | — |

**New since the plan, all on unmerged branches:**
- **AIE WA gradient** (`claude/aie-hpwl-grad-38318e`): passes on the card 12-08, bit-identical to the tile
  model on 3 designs, 133 DSP / 76 K LUT on the PL (float CU 826 / 141 K). **bigblue4: 15.7 ms per axis,
  against 4.26 ms for the PL CU (build L).** That makes it 3.7× slower. The report lists the throughput analysis
  as not done.
- **AIE field math + combined graph** (`claude/aie-field-math-38c272`): the field and WA movers share one
  xclbin, meet 250 MHz, and pass on the card.
- **Gather stays on the PL** (Mark 12-03). Integer compares saved 6.2 K LUT routed
  (`claude/density-squeeze-2caff9`, which also carries `placer-pl`'s commits).
- **Running now:** [Route density kernel in the full design's footprint](#local_072b56ee-c14c-405f-9a6f-91fc2d2376dd).

## 3. Iteration-time arithmetic (bigblue4, grid 1024; estimate from measured stage times)
| stage | PL route | AIE route | source |
|---|---:|---:|---|
| WA gradient, 2 axes | 8.5 ms | 31.4 ms | build L; aie-hpwl-grad card table |
| density chain (deposit + field + 2-axis gather) | 22.4 ms | ~22.5 ms | density kernel report; field 2.66 → 2.78 ms |
| update (STEP + COMBINE) | ≥ 8.6 ms (DDR floor) | same | [[REPORT_45_ddr_bandwidth_20261102.md]] |
| host round trips, 6 launches | ~1-2 ms | same | #44 / [[REPORT_45_xrt_host_loop_20261110.md]] |
| **sum, serial** | **~40 ms** | **~63 ms** | gradient runs beside density in `placer_pl`'s host loop, so the true number is lower |

[[PLAN_45_density_chain_10ms_20261126.md]] takes the density chain to ~10 ms, which would put the PL route near
~25 ms. That is still 2.5× the 3090. Energy is the claim that can win: the card draws 27-41 W where a 3090 draws
roughly 250-350 W. So: **measure XPlace's joules per iteration** (nvidia-smi power × the per-step time it
already logs) before spending more weeks on speed.

## 4. What finishes the project (in order)
**Decide first (Mark):**
1. **Which architecture integrates.** (a) PL gradient + AIE field math, or (b) AIE gradient + AIE field math.
   (a) is faster. (b) frees ~700 DSP and ~65 K LUT, and may be the only way to fit. My recommendation: integrate
   whichever *fits first* and keep the other as a swap. `combined_card` already holds (b)'s AIE half at 250 MHz,
   so (b) = `combined_card` + `density_CU_top` + the two update CUs looks shortest to a working loop.
2. **A clock floor for the first full-loop build.** Mark set 230 MHz. A first loop at 200 MHz (the full top's
   remedy A) proves composition; clock work can follow. Without this, routing and integration stay coupled.
3. **The thesis claim (speed, energy or characterization).** It decides how much of the density-to-10-ms plan
   is worth doing.

**Then:**
| # | work | done when | est. |
|---|---|---|---|
| 1 | Merge the finished branches (aie-hpwl-grad, aie-field-math, density-squeeze/placer-pl) into `pl_algo`; run all gates | gates green on `pl_algo` | 2-3 days |
| 2 | One xclbin holding every stage, at whatever clock routes | routed, 0 failing | 1-2 wk |
| 3 | `placer_pl` host loop on the card, 30 iterations vs `check-placer-pl` | trajectory within the stated bound on fft_a, adaptec1, bigblue4 | 3-5 days |
| 4 | Full phase-1 GP on the card, then `dse.py` legal-vs-legal vs XPlace | 44-design table (or the 28 ISPD) | 1 wk |
| 5 | Time + energy per iteration vs XPlace GPU (measured, both sides) | one table | 2-3 days (GPU side can start today) |
| 6 | Optional speed work: density chain to 10 ms, clock to 250 | per the plan | 2-4 wk |
| 7 | Close out: retire `vck5000/`, docs, merge to `main` after Geert | one tree | 1 wk |

**Without step 6: ~5-7 weeks. With it: ~8-10.** The 11-10 plan's 11-17 weeks would land between late January
and early March. Steps 1-3 took 4 of those weeks, so the project is tracking the short end.

**Open tasks not on this path, to batch-close as superseded** (Mark's call): #9 step 1b/2, #10, the pl_algo
bullets of #19/#23, #15 (R24 made it moot?), #21 (folds into step 7). #33, #37 and #38 can be done alongside
step 4, or closed as accepted. `claude/bin-density-cu-4fbfc0` (option-A feasibility) and
`claude/update-margin-ed7d28` (report only; "no change beats baseline") are 79 commits behind: merge their
reports or delete them.

## 5. Process and workflow improvements
Ranked by time saved.

**P1. Status drift from parallel sessions.** Branch sessions write their status into *their copy* of
`tasks.md`, and `summary.md` on the trunk changes only when someone merges and remembers to update it. Since
11-16, three weeks of results lived only on branches.
- *Fix:* a branch session writes its status line into a per-branch file,
  `.claude/0_WORKFLOW/inbox/<branch>.md`. That file never conflicts, and it merges with the branch. The host
  session (the one that starts the others) folds inboxes into `tasks.md`/`summary.md` when it merges, and at
  least weekly. Add one line to `CLAUDE.md` saying that only the host session edits `summary.md`.
- *Cheap guard:* a SessionStart check that warns when `summary.md`'s "Updated" date is more than 7 days old.

**P2. Merge debt.** 7 live unmerged branches; `aie-hpwl-grad` is 235 commits behind. The 11-26 merges needed a
"semantic merge breaks" fix commit (`20fa960`): `top.cpp` stopped compiling after two branches that each passed
alone were merged.
- *Fix:* merge a branch within ~2 days of its gate passing. After every merge, run one aggregate target, P3.

**P3. No one-command gate.** There are 21 `check-*` targets in `host/sw_flat`, plus `make -C pl test` and
`make test-regress`. Nobody runs them all, which is how the 11-26 break got through.
- *Fix:* add `make gates` at the top level: pl tier-1, the sw_flat checks that finish in under ~1 min each,
  `test-regress`. Also `make gates-full` for the slow ones. Run `make gates` after every merge.

**P4. Routed-build experiments leave no ledger.** `placer_pl` went through 10 link tries at 2-13 h each. The
reasons are in commit messages, but the outcome of try 10 is recorded nowhere, and its session is closed.
- *Fix:* a routing ledger like the speed ledger in `milestones.md`, one row per link: build, change, WNS,
  failing endpoints, congestion level, slices %, verdict. Put it in the CU's or top's report from try 1.
- Also make the pre-link checks (`capacity.tcl`, `pblock_check` / HDPR-18/23 DRC on a routed dcp) a required
  step in `build.sh`. Three learnings record 2-3 h links lost to a Pblock rule a DRC would have caught.

**P5. Card bookings are the scarce resource.** Every card run so far has been a one-off kit (`run_card.sh` ×6,
`pl/card/Makefile`).
- *Fix:* keep a "card queue" section in `tasks.md` listing the xclbins waiting for a card run, with the
  command for each, so one booking clears all of them. `pl/card/Makefile` (12-07) is the start: extend
  `DESIGN=` to every kit.

**P6. Working-tree noise hides real changes.** `git status` from Windows shows ~25 shell scripts as modified in
every worktree, but there is no content diff (WSL git shows none). Behind that noise, an 11-06 TEMPORARY
experiment (`TWO_PIN_STATS` in `host/sw_flat/placer/wirelength.cpp`, 62 lines) and a
`vck5000/bring_up/dct_fft_aie` host edit have sat uncommitted on the trunk for a month.
- *Fix:* run git from WSL only (already the rule for commands). Commit the experiment to a branch or delete it.

**P7. Disk.** `.claude/worktrees/` holds 116 GB. 9 of its 15 worktrees are merged branches (cu-r24,
density-kernel, field-pl, hpwl-cu-timing, top-full, top-ports-timing, wa-fixed-hw, wa-fixed-quality,
xrt-host-loop). `vck5000/` holds another 65 GB.
- *Fix:* remove merged worktrees and archive their sessions (Mark's OK). Make "remove worktree" the last step
  of a merge.

**P8. Context cost of the always-loaded files.** `CLAUDE.md`'s divergence registry has grown into reports
(the R24 entry is 20 lines). The top of `tasks.md` (lines 3-27) is one paragraph wall per date. `summary.md` is
at 207 lines, over its own cap.
- *Fix:* the registry keeps one line per divergence plus a link to its report. Rewrite the `tasks.md` header
  as a 10-line "now / next / blocked / waiting on Mark" block. Push every dated paragraph to `journal.md`.

**P9. Exploration vs convergence.** Since 11-17 the work has branched four ways: one kernel, then `placer_pl`
multi-kernel, then the AIE gradient, the AIE field math, the AIE gather, and density-squeeze. Each was
reasonable, and two were no-gos. Not one of them is yet a placement on the card.
- *Fix:* a rule of thumb for the end game. Any new exploration branch must name the integrated build it feeds,
  and the integrated build has priority over a better block.

## 6. Trunk health (`pl_algo` 58ba7d8 + the uncommitted tree)
**All green**, run 2026-12-08 on WSL:
- `make -C pl test`: 8 of 8 tier-1 harnesses pass, efield mutants 8/8 caught (1 min).
- `make -C host/sw_flat check-placer check-top-full check-density-chain`:
  - check-placer is bit-identical to sw_only on fft_a and pci_bridge32_b.
  - check-top-full is bit-exact with the field on over 30 launches on 5 designs, bigblue4 included, and its
    mutants are caught.
  - check-density-chain passes 3/3.
  - Together they took 25 min; bigblue4's check-top-full alone was 19 min. That is too slow for a per-merge
    `make gates`, so P3 should put bigblue4 in `gates-full`.
- `make test-regress`: sw_only matches every committed baseline (11 s).

The trunk is healthy. The risk is in the unmerged branches, not in `pl_algo`.

Meow.
