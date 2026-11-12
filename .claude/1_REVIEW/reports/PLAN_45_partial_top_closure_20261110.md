# PLAN #45: partial top on the card, with timing, ports and resources cut on the way (2026-11-10)

**Summary.** Step 1 of [[PLAN_project_completion_20261110.md]] (partial top on the VCK5000) is worked
together with step 4 (fit). Five pieces run in parallel, each in its own worktree and branch, each
owning a disjoint set of files. The gradient CU comes first; `bin_density_CU` follows once the gradient
result is good.

## Decisions (Mark, 2026-11-10)
1. Target: phase-1 GP on the card. Reassess after.
2. Improve `hpwl_gradient_CU` for timing and congestion. 230 MHz is acceptable, but iteration time is
   the goal and the clock is a main lever.
3. Force gather: 4 lanes.
4. All AIEs do FFTs; the field solve waits for Geert.
5. Explore fixed point for the WA gradient in depth, with a cost/benefit analysis.
6. Grid 1024 for every design.
7. Aim for one kernel; several stays possible.

## Pieces

| | piece | owns | done when |
|---|---|---|---|
| A1 | `hpwl_gradient_CU` timing, congestion, resources | `pl/src/modules/hpwl_gradient_CU.hpp`, `pl/src/modules/hpwl_gradient/`, `pl/synth/hpwl_gradient_CU/` | routed alone at 250 MHz with real margin (target WNS ≥ +0.1 ns, congestion level ≤ 4) and fewer LUT; bit-exact checks unchanged |
| A2 | update CUs and top: ports, congestion, timing | `pl/src/modules/update_*_CU.hpp`, `iteration_update*`, `pl/src/top.cpp`, `pl/synth/{top,iteration_update_CU,update_ports}/` | top's m_axi count down from 24 with a stated floor; top routed at 250 MHz with 0 failing endpoints, or the measured reason it cannot |
| B | XRT host loop for the partial top | `host/sw_flat/device_loop.hpp`, new driver and test files under `host/sw_flat/` | the loop, with `initialization()` on the device, equals `check-top`'s trajectory in sw_emu; a card script ready for Mark's booking |
| C1 | fixed-point WA gradient: hardware cost | new `pl/synth/hpwl_fixed/` prototype only | DSP, LUT, FF and timing from csynth and Vivado synthesis for float vs fixed, at the candidate widths |
| C2 | fixed-point WA gradient: accuracy and quality | `host/sw_flat/placer/wa_fixed.cpp`, a new sw_flat DEF writer | widths sized (reciprocal, multiplies, a·x); legal-vs-legal against XPlace through `dse.py`, float vs fixed |

After C1 and C2 report, the cost/benefit analysis is written here and goes to Mark for the decision on
registering the divergence. After A1 lands, the next piece is `bin_density_CU`: macro tiles, the
4-lane gather folded in, and a routed build of the density kernel alone.

## Rules for every piece
- Bit-exact checks (`make -C pl test`, `check-top`, `check-iteration-update`, `check-record-stream`)
  must pass before and after any CU change.
- One variable per routed build, compared against a named baseline. Build noise is about 0.35 ns, so a
  small difference is not a result.
- Heavy builds run on the build server under `/pub/scratch/msears/`. The card is booked by Mark.
- No edits to `tasks.md` or `summary.md` from the pieces; each writes one report on its branch.

Meow.
