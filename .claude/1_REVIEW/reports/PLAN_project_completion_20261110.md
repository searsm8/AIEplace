# PLAN: what it takes to complete AIEplace (2026-11-10)

**Summary.** The software side is finished: sw_only is frozen at parity with XPlace, and sw_flat
reproduces it in the device's data layout. On the hardware side, the wirelength gradient runs on the
VCK5000 at 250 MHz bit for bit, and the update is verified in RTL but has not run on the card. What is
left is the density half of the iteration (macro tiles, force gather, field solve), fitting everything on
one chip, composing a full iteration, and then measuring speed and quality. The two things most likely
to decide the schedule are the AIE FFT, which gives wrong results on the card after its first frame, and
routing congestion, which already stops a design at 35 % LUT from closing 250 MHz comfortably.

Written from [[summary.md]], [[tasks.md]], the open plans and handoffs, `git log` to `91efad1`, and the
tree under `pl/` and `host/sw_flat/`. Nothing was built or run for this plan. Effort figures are my
estimates from the pace of the last five weeks, not measurements.

## Assumed definition of "complete" (Mark to confirm)
1. A full phase-1 global placement runs on the VCK5000: every per-iteration datapath on the device, the
   γ/λ schedule and stop test on the host (v1 scope, 2026-08-28 and #45 D6).
2. Its trajectory matches sw_flat's device-arithmetic golden, bit for bit where the datapath allows and
   by a stated tolerance through the field solve.
3. Time per iteration is measured on the card against XPlace's GPU figure (bigblue4, 10.0 ms per step
   on a 3090, #48).
4. Placement quality is scored legal-vs-legal against XPlace through `dse.py`.
5. The repo holds one design: `vck5000/` retired, docs current.

If "complete" also means phase 2 on the device, backtracking, or grid 2048, the plan grows; none of
those is in it.

## Where each piece stands

| piece | C golden | RTL co-sim | routed timing | on the card |
|---|---|---|---|---|
| `hpwl_gradient_CU` | bit-exact | pass | 250 MHz met | **pass, 4 designs** |
| `update_combine_CU` + `update_step_CU` | bit-exact 5/5 | pass | closes alone (+0.021 ns, before the split) | no |
| partial top (the two above) | bit-exact 5/5 | pass | **WNS −0.015 ns, 6 endpoints** (split, `91efad1`) | no |
| `bin_density_CU` (deposit, overflow, drain) | bit-exact 44/44 | pass | synth only (2.883 ns at 3.33) | no |
| macro tiles in the deposit | designed | no | no | no |
| `density_force_CU` (gather) | bit-exact 44/44 at 2 lanes | no | csynth est. 200 MHz, over budget | no |
| field solve (DCT pre/post, spectral, AIE FFT) | legacy code only, under `vck5000/` | no | no | **FFT wrong after frame 1** |
| sw_flat host loop for the device | skeleton (`device_loop.hpp`) | | | no |
| sw_flat DEF / `.pl` writer | missing | | | |

Resource position, three CUs without gather or field solve: about 1,800 DSP of 1,968 by my addition of
the latest per-CU figures (826 + 687 + 281; not a synthesized total), 37 m_axi ports wanted against 30
(counted before the per-axis COMBINE), URAM 384 of 463. LUT is roughly 590 K of 900 K from Vivado's
per-CU numbers, and the 2-lane gather adds an estimated 172 K.

## Work left, in order

### 1. Put the partial top on the card (about 1 week)
- Close the last 6 endpoints at 250 MHz, or link at 230 MHz. Build noise is about 0.35 ns, so −0.015 ns
  may close on a re-run alone.
- Write the XRT host loop from `device_loop.hpp`, including `initialization()` on the device (STEP during
  initialization is not built).
- Verify: card run equals `check-top`'s trajectory on the 5 designs. Then time one `mgc_fft_a`
  iteration, which settles #44's falsifier.

### 2. Finish the density map and force on the PL (about 2 to 3 weeks)
- Macro tiles through the producers (`slow_rows` is II = 7 today): model in `bank_fifo_model`, then the
  CU. Verify with `check-bin-density` 44/44.
- `density_force_CU`: RTL co-sim, the `slow_BRAM` timing fix, Mark's lane count (2 or 4), then fold it
  into `bin_density_CU` so it shares the 128 URAMs and the ports.
- Route the density kernel alone and run it on the card against sw_flat. It has only been through
  synthesis, and the update CU showed congestion at 19 % LUT, so this is not a formality.

### 3. Field solve (about 2 to 4 weeks; the least certain item)
- **Blocker:** the AIE FFT is exact for the first frame after load and wrong afterwards on both cards,
  while simulation is clean. XRT 2.18 also refuses graph control. Next test in
  [[PLAN_45_aie_offload_20261102.md]]: a graph that needs no host control.
- Decide where the DCT pre/post and spectral math live (PL per `CLAUDE.md`, or AIE per the offload
  plan), then port them to `pl/` or a new top-level `aie/` in slot order.
- Verify by tolerance against sw_flat's `compute_electric_fields`, with the bound taken from the
  observed error, and a trajectory check on adaptec1 and one chunked design.
- Fallback if the AIE cannot be made to work: the legacy PL FFT (`vck5000/bring_up/fft_pl`). Its DSP
  cost is unmeasured in this budget and would have to come from the items in step 4.

### 4. Make it all fit (about 2 to 3 weeks, overlapping steps 2 and 3)
- **DSP.** The gather and any PL field math do not fit beside the three CUs today. Options already
  measured or modelled: fixed-point WA gradient (frees about 490 to 570, model within noise on 5 of 6
  designs; needs registering as a divergence), gather at fewer lanes, update math at a higher II.
- **Ports.** 37 against 30: the 7-port update plan ([[PLAN_45_update_ports_20261102.md]]) and sharing
  bundles between CUs that never run together, as the partial top already does.
- **Congestion.** This is the main risk to the clock. The partial top needed a restructure (the
  STEP/COMBINE split) to get from −0.561 to −0.015 ns at 35 % LUT, and the full design is about twice
  that. Expect several 4 to 7 hour routed builds per change, and plan for 230 MHz or more than one
  kernel as the fallback.

### 5. Compose the full iteration (about 2 to 3 weeks)
- `top.cpp` gains the deposit, field solve and gather phases; the gather streams into COMBINE per axis.
- sw_flat gets `--backend cpu|device`.
- Verify: sw_emu trajectory against sw_flat on adaptec1 and a chunked design, then the card. The
  convention to keep: HPWL, overflow and the stored solution all describe the lookahead `v_k`.

### 6. Measure (about 1 to 2 weeks)
- sw_flat DEF writer, so `dse.py` can score the device-arithmetic golden and the device's own output
  legal-vs-legal against XPlace. Needed before any quality claim.
- Time per iteration and end to end on the card, start-up included (no caching), against XPlace's GPU
  numbers. Settle the open grid question: 7 designs want 2048 and v1 is 1024.
- #44's host-control cost on real iterations.

### 7. Close out (about 1 week)
- Retire `vck5000/` (#45 step 9): move `tools/`, `test/regress/` and what remains of the AIE, fix paths.
- `pl/DATAFLOW.md` and a `CLAUDE.md` pass (its pl_algo section still describes the legacy tree).
- Merge to `main`, after the talk with Geert about `origin/geert` (last commit there 2026-07-10).

**Total: roughly 11 to 17 working weeks**, with steps 3 and 4 carrying most of the uncertainty. Steps
1 and 2 do not depend on the AIE and can proceed now; step 3's blocker should be investigated in
parallel because everything from step 5 on waits for it.

## Decisions needed from Mark
1. The definition of complete above.
2. Timing for the partial top: chase the 6 endpoints at 250 MHz, or accept 230 MHz and move on. My
   recommendation is one re-run, then 230 MHz, because the full design will reset this question anyway.
3. Gather lane count (2 or 4 in order).
4. Whether the AIE may do more than the FFT, and what the fallback is if the card FFT stays broken.
5. Whether to register the fixed-point WA gradient. It is the largest single DSP lever.
6. Grid 1024 for all designs, or a per-design grid.
7. One kernel or several, if congestion keeps the full design from closing.

## Open tasks that are not on this path
These can be closed, parked or done at any time without affecting completion. Several concern only the
legacy tree and would close when `vck5000/` is retired, which is Mark's call per item.

| task | what is open | suggestion |
|---|---|---|
| #9 step 1b / step 2, #10, #19 and #23 pl_algo bullets | legacy `host/src/pl_algo` and `vck5000/pl` | close as superseded when step 7 lands |
| #21 | restructure, Geert merge | folded into step 7 |
| #15 net-local frames | parked | becomes relevant if the fixed-point WA gradient is taken |
| #33 aux accept budget | unswept | cheap diagnostic, or close as accepted |
| #37 tier-3 flags | one MMS `dse` pass | do alongside step 6 |
| #38 `MacroLegalize.cpp` | A/B over MMS | do alongside step 6, or leave |
| #11 in-die shift, #23 large regress design, #39 order-sensitivity, #1 leftovers | sw_only housekeeping | optional |

## What would change this plan
- The AIE FFT works once a self-starting graph is built: step 3 shrinks to the port.
- The density kernel does not close timing next to the other CUs: step 4 becomes a re-partition into
  several kernels, and step 5's stream between gather and COMBINE has to cross kernels.
- The first full-iteration timing shows DDR, not compute, as the limit (the update's floor is already
  about 8.6 ms on bigblue4): the remaining optimization work moves from DSP to traffic.

Meow.
