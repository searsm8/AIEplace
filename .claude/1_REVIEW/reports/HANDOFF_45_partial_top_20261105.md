# HANDOFF #45 — partial top: hpwl_gradient_CU + iteration_update_CU in one kernel (2026-11-05)

**State:** `pl/src/top.cpp` is written, **bit-exact against sw_flat in g++** on 5 designs over 4 launches, and passes
**C-synthesis**: 24 m_axi bundles, one instance of each CU, 1,238 DSP. **Not yet RTL co-simulated, not Vivado-synthesized,
not on the card.** Mark's call (2026-11-05): build the top now with only these two CUs, since the field solve waits on Geert;
the placements are not meant to be correct, and sw_flat with the field solve turned off is the golden.

## The design
One launch is one iteration's device work, as a loop over phases, `[first_phase, end_phase)`:

| phase | CU | reads | writes |
|---|---|---|---|
| `PHASE_STEP` | iteration_update_CU STEP | cur node / probe / combined grad, norms | next node / probe (+ borrowed copies), 1 / precond, STEP norms |
| `PHASE_HPWL_X`, `_Y` | hpwl_gradient_CU, one axis | next probe | next grad (WL only), HPWL per axis |
| `PHASE_COMBINE` | iteration_update_CU COMBINE | cur + next, next grad, force, 1 / precond | combined grad (into next grad), COMBINE norms |

- **STEP first, COMBINE last** is what makes one launch per iteration possible with the schedule on the host. In sw_flat
  the [current, next] swap sits between COMBINE and STEP; with STEP first it falls between launches, where the host does it
  by swapping kernel arguments. STEP forms its own step length from the norms buffer (#44), so nothing STEP needs comes
  from the schedule except scalars the host already has. COMBINE takes the old lambda, as sw_flat does (`force_lambda`).
- **The first launch is COMBINE alone** (`first_phase = PHASE_COMBINE`), closing the iteration the host's initialization
  left open.
- **One call site per CU**, inside the phase loop, so each is one hardware instance (csynth confirms: `hpwl_gradient_CU`,
  `combine_pass`, `step_pass` once each).
- **Ports: 24.** The two CUs never run at once, so hpwl's 9 streams ride iteration_update's 23 bundles, plus one new 32-bit
  bundle (`gmem25`) for hpwl's small tables (group_ends, offset table, exp table; wider, HLS loses their bursts).
- **No aliased arguments within a launch.** hpwl reads `next_probe_x/_y` and writes `next_grad_x/_y`, the update CU's own
  ports: `hpwl_gradient_CU` gained an overload that takes both axes' pointers and an `axis` (the old one-axis signature is
  kept as an inline wrapper, so the standalone top and checks are unchanged). RTL co-sim copies each argument apart, so data
  passed between phases through two arguments on one buffer would break there. Records, macro beats, macro offsets and the
  offset table hold both axes, x then y; `chunks[num_chunks + k]` is chunk k's descriptor with y's record and macro offsets.
- **The density force is a host input** (`force_x/_y`), zeros for field off. The field solve and force gather slot in
  between `PHASE_HPWL_Y` and `PHASE_COMBINE` once they exist.

## sw_flat `[sw_flat] field = "off"` (new)
The deposit still runs, so overflow and the schedule stay real on the host; `field_solve` is skipped and the field stays 0,
so there is no density force. **It also sets lambda_0 = 0** (`initialize_density_weight`): the L1 ratio over a zero force is
~1e14, which buries every step in the preconditioner, and the initial BB estimate came out 0 (sw_flat stops). With no force
there is nothing for lambda to weigh, so the run is wirelength only. Off by default: `check-placer` stays bit-identical.

## Evidence
- **`make check-top`** (`host/sw_flat/test/top_check.cpp`): the top in g++, from the placer's state at iteration 5, COMBINE
  alone, then 4 full launches on the device's own buffers; the placer runs beside it and hands over only the scalars. Every
  launch checks every movable node and probe position, borrowed copy, 1 / precond, all 8 norms, both axes' HPWL and every
  combined gradient, bit for bit. **PASS 5/5:** mgc_fft_a, mgc_pci_bridge32_b, mms/adaptec1, bigblue3 (2 chunks, 50 K
  borrowed), bigblue4 (3 chunks, 267 K borrowed), 65 s.
- Unchanged: `pl` tier-1 5/5, `check-iteration-update` 5/5, `check-placer` 2/2, the record-stream check.
- **csynth** (`pl/synth/top/synth_check.tcl`, local, 2.5 ns): est. Fmax 347.7 MHz; every loop at the standalone CUs' II
  (all hpwl loops 1; merge/send 1; combine/step 2; setup loops `segment_source` 3 and `load_table` 2, as standalone).

| | hpwl_gradient_CU | combine_pass | step_pass | top |
|---|---:|---:|---:|---:|
| DSP | 825 | 240 | 160 | **1,238** (63 % of 1,968) |
| LUT est. | 218 K | 154 K | 104 K | 661 K |
| FF est. | 345 K | 214 K | 145 K | 804 K |
| BRAM18 | 248 | 0 | 0 | 504 (256 = the ring) |
| URAM | 64 | 0 | 0 | 64 |

## Work left, in order
1. **RTL co-sim of the top** on a small fixture: COMBINE alone, then a full launch, each launch's outputs checked right after
   it (the copy-back trap, noteToSelf 2026-11-04). Needs a vector generator that builds both CUs' inputs from one netlist.
   **Disk:** ~1.6 GB free in WSL with `top_prj` (885 MB) present; a co-sim project is ~1.3 GB. Many stale `*_prj` folders
   under `pl/synth/` (untracked, from earlier sweeps) are the room; they are not this task's to delete.
2. Vivado OOC synthesis on the build server (`IMPL=1`), as `impl_check.tcl` did for the update CU.
3. An XRT host loop (`device_loop.hpp`'s skeleton) and a card run against `check-top`'s trajectory.

Links: [[PLAN_45_update_ports_20261102.md]], [[PLAN_44_device_step_length_20261105.md]], [[PLAN_45_integration_20261006.md]]
