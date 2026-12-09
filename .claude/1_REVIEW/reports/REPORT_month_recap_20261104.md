# Recap: 2026-10-04 → 2026-11-04

173 commits on `pl_algo`, built from git log, [[summary.md]], [[milestones.md]] and [[tasks.md]].
It's about understanding, not completeness. The evidence is in the linked reports.

## The month in one paragraph
On Oct 4, sw_only was frozen at parity with XPlace, and pl_algo was a pile of separately verified
pieces that didn't add up to a placer. On Oct 6 you decided to **start integration again from scratch in
`/AIEplace/pl`** (#45), with one rule throughout: every per-node array uses one order (slot order).
Since then the work has gone like this: (1) build a new CPU placer, `sw_flat`, that uses
slot order and matches sw_only bit for bit; (2) adjust `sw_flat` so its arithmetic matches what the
hardware will do, which gives each PL module an exact software golden; (3) build the PL modules one at a time
against that golden. **One of the three modules runs on the real VCK5000; the other two are verified in
simulation only.** Two modules are still missing (field solve, force gather), and none of the modules are
connected to each other yet.

## Week by week

### Oct 5–9: reset and foundations
- **#42 partitioning:** the "mailbox" (the DDR exchange between chunks) turned out to be the bottleneck for big
  designs. One pass of FM partitioning became the default; multilevel and KaHyPar were too slow to be worth it.
- **#43 native parser:** our own LEF/DEF/Bookshelf reader replaced Limbo. All 44 designs parse
  bit-identically and 5.3× faster. (Limbo was removed completely on Oct 22.)
- **#45 opened** with your decisions: slot order, one parse, one `hpwl_gradient_CU`, a fresh `pl/` tree,
  and `vck5000/` treated as legacy. Old tasks #20 and #40 were closed as superseded.
- **Steps 1–5 done:** `pl/` + `host/sw_flat/` skeleton → `hpwl_gradient_CU` moved into `pl/` →
  `FlatDatabase` (the one parse) → slot layout with fillers → **`sw_flat_place` bit-identical to sw_only**.
- **#47 opened:** replace the mailbox with "borrowed copies". Each chunk holds copies of the
  neighbouring cells it needs and exchanges them while it streams.

### Oct 13–20: make the golden match hardware arithmetic, first card run
- **Step 5b:** switches in `sw_flat` reproduce the PL's summation order, exp table and int64 HPWL.
  Result: **`sw_flat` is bit-exact to `hpwl_gradient_CU`**. That configuration (`pl+Bprime`) is now the
  golden for every PL module.
- Along the way this found two sw_only fixes, both authorized one-off exceptions to the freeze:
  **#49** sums HPWL in double (float read 0.39% low on bigblue4), and **#46** masks nets above 96 pins
  instead of 100, to match the PL stream. New goldens were archived: ISPD mean 1.0116, MMS mean 1.0158 vs XPlace.
- **#48 opened: the density path.** `bin_density_CU` builds the density map in fixed point
  (exact integer sums, so the result doesn't depend on order), bit-exact on 44/44 designs. The overflow map is "B'".
- **Oct 19–20: `hpwl_gradient_CU` went sw_emu → hw_emu → the real VCK5000 at 200 MHz, bit for bit on
  4 designs.** This was the project's first real-hardware result.

### Oct 22–30: speed up the gradient, scale up density
- **Gradient clock:** 200 → 230 → **250 MHz** on the card (builds G and H), still bit-exact. "Macro
  beats" (16 macro pins per cycle) cut macro work about 12×. #47's exchange passes came out of the
  gradient CU (build I, 250 MHz, 4/4 on the card).
- **Density deposit scaled up:** 1 cell/cycle → **8 producers × 64 banks**. Computing the bin index by
  multiplying instead of dividing saved ~63 K LUT (registered as a deliberate divergence). Bank addressing
  moved to a fixed pitch (1,168 → 656 DSP). RTL co-sim proved the forwarding logic. **But the folded CU
  misses timing in Vivado (4.06 ns against the 3.33 ns target).** The planned fix (`read_nb`) is waiting on your OK.
- **Step 6 update piece:** `iteration_update_CU` (combine gradients, BB step, Nesterov step, borrowed
  exchange) is bit-exact against sw_flat on 5 designs, including bigblue4.

### Nov 1–4: measure the hardware, find the walls
- Cycle counters on the card: bigblue4 takes **4.67 ms per axis** for the gradient. 81% of the time goes to useful beats
  and 19% to waiting on DDR.
- DDR measured at **47–55 GB/s sustained**. The update's floor on bigblue4 is ~8.6 ms per iteration.
- `iteration_update_CU`: DDR traffic cut by a third, burst reads and writes added, **passes RTL co-sim**
  (after fixing a wrong pragma and a testbench artifact that had been hiding it). Vivado synthesis:
  2.774 ns, so it **misses 250 MHz by 0.27 ns**.
- **AIE offload plan (nothing built yet):** the AIE FFT on the card is correct for the first frame and then
  wrong, on both cards. The cause is still open; XRT 2.18 refuses graph control.

## Where things actually stand

| piece | software golden | RTL co-sim | Vivado timing | on the card |
|---|---|---|---|---|
| `hpwl_gradient_CU` | bit-exact | ✓ | ✓ 250 MHz routed | ✓ 4/4 |
| `bin_density_CU` (8×64) | bit-exact 44/44 | ✓ | ✗ 4.06 ns at 3.33 | — |
| `iteration_update_CU` | bit-exact 5/5 | ✓ | ✗ 2.77 ns at 2.5 (synth) | — |
| field solve (DCT/FFT) | sw_flat | — | — | AIE FFT drifts after frame 1 |
| force gather | sw_flat | not built | — | — |
| all of them wired together | sw_flat | — | — | — |

## Why it may feel like it's slipping
1. **The chip is almost full before two modules exist.** The three CUs use **1,915 of 1,968 DSP** and
   **37 of 30 memory ports**. Force gather (~500 DSP) and the field solve still have to fit. The AIE
   offload plan is the answer to that, but it is blocked. This is the biggest risk, and it is spread across
   several reports instead of being stated anywhere as one problem.
2. **Most of the effort went into optimization before integration.** The plan said "timing after
   integration", but most of Oct 22 – Nov 2 went to clock speed, banks and bursts on pieces that are
   still not connected. Each step was sound on its own; taken together, they put stage 5 (optimize) ahead of
   stage 4 (a working draft).
3. **Decisions waiting on you, with no single list:**
   - the AIE "does only the FFT" rule (the AIE offload plan depends on it)
   - `read_nb` as the timing fix for `bin_density_CU`
   - the ranked `hpwl_gradient_CU` speed fixes
   - still open from earlier: #44 (host vs PL control), grid 1024 vs per-design, merging `origin/geert`
4. **The notes have grown:** tasks.md is 1,345 lines, and the #45/#48 entries in summary.md are paragraphs
   with ten or more report links each. They are accurate but hard to take in at a glance.

## Not touched this month
sw_only open items #33, #38 and #39 (readability refactor for the thesis); #1, #9, #11, #15, #19, #21.
Meow.
