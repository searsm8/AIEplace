# PLAN #44: take the host off the critical path, not out of the loop (2026-11-05)

**State.** Approved and started 2026-11-05 (Mark). **Steps 1 and 3 are built and verified** (below): STEP forms its
own BB step (tier 1, `check-iteration-update` 5/5, RTL co-sim bit for bit), and sw_flat runs the schedule before
COMBINE, bit-identical to sw_only. Step 2 (the host's launch sequence) waits for a device run loop. It keeps #45 D6 (control on the CPU, #44 arm B) and
changes one item of its ABI: the BB step length is computed on the device instead of being written in.
**#44 step 1 is measured (below):** a host wait costs ~30 µs over a queued launch, but every launch costs ~25 µs
that does not overlap, so on small designs the launch count, not the wait, is the cost.

## Finding: only the step length waits for COMBINE
`Placer::iteration_update` (`host/sw_flat/placer/placer.cpp:47`) runs combine → BB step → record → schedule →
stop test → preconditioner → step. On the device, COMBINE and STEP are two launches of `iteration_update_CU` with
the host in between. What each host step actually reads:

| host step | reads | ready after |
|---|---|---|
| `record_iteration_results` (`schedule.cpp:71`) | HPWL_k, overflow_k | `hpwl_gradient_CU`, `bin_density_CU` |
| `update_schedule` (`:105`): γ, λ, precond_coef | HPWL/overflow history, κ_(k-1), iteration | the same, and STEP_(k-1) |
| `check_convergence` (`:156`) | histories, best trackers | the same |
| `lambda_area_coef` (`:52`) | the new λ, precond_coef | the schedule |
| momentum (`step.cpp:19`) | `nesterov_ak`, a function of the iteration count only | nothing |
| **`lipschitz_estimate` (`step.cpp:56`)** | **COMBINE_k's \|P⁻¹Δg\|², STEP_(k-1)'s \|Δv\|²** | **COMBINE_k** |
| `density_force_fraction` (`:64`) | COMBINE's two L1 norms | trace only (`placer.cpp:90`) |

So the γ/λ schedule, the stop test and the best-solution bookkeeping need nothing from COMBINE. Only the step
length does, and it is `sqrtf(pos) / sqrtf(grad + 1e-8f)`: two square roots and a divide, with no `pow`.

## Plan
1. **STEP computes its own step length.** Both norms are already in DDR: `norms` is an m_axi port (`gmem22`,
   `iteration_update_CU_top.cpp:46`). STEP reads COMBINE_k's `norms[0]` and STEP_(k-1)'s `norms[2]` and forms the
   step. `UpdateScalars.step_length` stays for iteration 1 (`estimate_initial_step`), selected by a flag.
   Verify with `check-iteration-update` and RTL co-sim (`pl/synth/iteration_update_CU/cosim/`), bit for bit
   against sw_flat.
2. **Host enqueue order** (`host/sw_flat/device_loop.hpp`): launch `hpwl_gradient_CU` ×2, `bin_density_CU`, the
   field solve, the force gather and COMBINE back to back. Wait only for the HPWL and overflow scalars, then run
   record, schedule and stop test on the CPU while the field solve, gather and COMBINE run. Then launch STEP with
   λ·precond_coef and momentum, or skip it on stop. The new λ and γ reach the next iteration's force gather and
   `hpwl_gradient_CU` in time. A best-solution snapshot becomes a device-side `xrt::bo::copy` of `probe_pos`, issued
   before STEP_(k+1) overwrites that buffer.
3. **Make the independence checkable.** In sw_flat, move record/schedule/stop ahead of `combine_gradients` and
   run `check-placer`: it must stay bit-identical. If it does not, something in the schedule reads a COMBINE
   output and this plan is void.
4. **Measure on the card (#44 step 1, still first):** the bare XRT launch+wait+read cost, then the host time
   still exposed per iteration = max(0, t_host − (t_field + t_gather + t_COMBINE)). One existing bound:
   `mgc_fft_a`'s `hpwl_gradient_CU` call is 0.1–0.2 ms wall-clock including launch
   ([[REPORT_45_hpwl_gradient_timing_20261027.md]]).

## Result: #44 step 1, the bare XRT round trip (2026-11-05, card c1)
`host/sw_flat/test/xrt_round_trip.cpp` on `vck`, card `0000:c1:00.1`, XRT 2.18, the `ddr_bandwidth` xclbin from
`/pub/scratch/msears/ddr_bw2` (md5 `7e86b9b6…`). With `beats = 0` a call is only the launch, the control handshake
and a 16-word scalar write. 2,000 calls after 50 warm-up calls; µs per call:

| case | median | p10 | p90 | p99 |
|---|---:|---:|---:|---:|
| launch + wait | **41.0** | 37.1 | 41.6 | 45.4 |
| + read 64 B of scalars (arm B's stall) | **57.4** | 56.7 | 58.5 | 61.1 |
| set a scalar arg, launch, wait, read | 56.9 | 56.4 | 58.5 | 61.2 |
| 8 launches queued, per call | **27.6** | 27.3 | 27.9 | 28.5 |
| one port reading 1.6 MB: launch + wait | 169.8 | 167.8 | 172.6 | 176.4 |
| the same, 8 queued, per call | 154.3 | 153.9 | 154.7 | 155.2 |

Log: `.claude/2_ARTIFACTS/xrt_round_trip_20261105/card_c1.log`. The checksums came back right, so every call ran.

**What it says:**
- **Waiting is cheap; launching is not.** The host's wait plus readback adds ~30 µs over a queued launch
  (57.4 − 27.6). Steps 1–2 of this plan hide that under the field solve and COMBINE.
- **A queued launch does not hide under the call ahead of it.** With ~129 µs of real work (169.8 − 41.0), queued calls
  still take 154.3 µs each: **~25 µs per launch is serial** even with no host waiting. (Measured on one compute unit
  calling itself; launches to different compute units were not measured.)
- **Per iteration that is ~7 dependent launches** (`hpwl_gradient_CU` ×2, `bin_density_CU`, field solve, gather,
  COMBINE, STEP), so **~190 µs fixed** whichever arm runs the schedule. On bigblue4 (`hpwl_gradient_CU` alone is
  4.56 ms per axis) that is ~1%. On `mgc_fft_a` (0.1–0.2 ms per call including launch) it is likely 20–40% of an
  iteration, but no per-iteration time exists there yet to divide by.

**#44's falsifier** (round trip ≥10% of `t_datapath` on the smallest design) is **not decided**: 57 µs is ~10% of a
~0.6 ms iteration, and `mgc_fft_a`'s iteration has not been timed. The finding that matters more is that **the launch
count, not the wait, is the small-design cost**. Only a sequencer that runs many calls per launch removes it: the
unified top, which is arm A's structure, whether or not the schedule moves onto the device. So the next measurement
is one full device iteration on `mgc_fft_a`, from the first launch to STEP's end.

## Built: plan steps 1 and 3 (2026-11-05)
**Step 3, sw_flat in the device's order.** `Placer::iteration_update` (`host/sw_flat/placer/placer.cpp`) now runs
record → schedule → stop test, then merge → combine → BB step → trace. Two details keep it exact:
- `combine_gradients(force_lambda)` takes the λ from before `update_schedule`, the λ the device's force gather
  already used. A plain reorder would have handed combine the new λ: `electrostatic_force` read the live
  `density_weight`.
- The trace row keeps sw_only's `stop_reason`, the one from before the stop test.

**`check-placer` 2/2 bit-identical to sw_only** (`mgc_fft_a` 628 iterations, `mgc_pci_bridge32_b` 715, both
through the stop). That is the falsifier from step 3: the schedule and the stop test do not read COMBINE.

**Step 1, STEP forms its own step.** `iteration_update_CU`:
- `norms` is one 8-word DDR buffer: COMBINE writes [0, 4), STEP writes [4, 8). The last word is the step STEP
  took, for the host's trace.
- With `UpdateScalars.step_from_norms`, STEP reads `NORM_GRAD` and `NORM_POS` before overwriting them, and forms
  `plalgo::bb_step_length` (`pl/src/modules/iteration_update/bb_step.hpp`). sw_flat's `lipschitz_estimate` calls the
  same function, so the two round the same three operations.
- With the flag at 0, STEP uses the host's step: initialization, which estimates its own.

| check | result |
|---|---|
| `check-iteration-update` (host step NaN) | **5/5**, `mgc_fft_a` to bigblue4 (K=3). STEP's step equals `lipschitz_estimate`'s bit for bit, 3 iterations each, and from the second on it uses the device's own previous norm |
| tier 1 (`pl`, `make test`) | **5/5**. New: step from seeded norms; COMBINE's 4 words untouched by STEP; the host-step path gives the same positions. The STEP mutants now get the norms too, or a NaN step would have made them pass trivially |
| RTL co-sim (`pl/synth/iteration_update_CU/cosim/`) | **PASS**. All 8 norm words after each call bit for bit, step 0.0545033254 from HLS's `fsqrt` ×2 + `fdiv`; every output array 0 beats differ |
| csynth at 2.5 ns | **401 DSP** (+1), 438.9 K LUT (+0.5 K), 455.8 K FF (+0.5 K), 256 BRAM18; clock est. 2.354 ns and every II unchanged |

`host/sw_flat/device_loop.hpp` now states the contract: the host waits on neither call.

**Not built:** step 2's host launch sequence, since no device run loop exists yet (`device_loop.hpp` is a skeleton),
and the device-side best-solution copy. Whether the overlap hides the 57 µs wait is measurable only once a full
device iteration runs.

## Why not the full on-device loop (arm A) now
- **`pow`.** γ, λ's μ and `0.9999^k` use `std::pow`. HLS `pow` is not guaranteed to match glibc's to the bit, and a
  drifting schedule breaks every bit-exact trajectory check downstream.
- **Snapshots.** The three best-solution trackers need conditional bulk copies of the positions on the device.
- **Stale port.** Legacy `vck5000/.../param_scheduler.hpp` tracks the old sw_only schedule. sw_flat's has since
  gained three trackers, rollback, precond escalation and the divergence guard: a re-port of ~150 lines.
- **No sequencer yet.** The host still launches every CU; the unified top (`pl/src/top.cpp`) is not written.

Arm A stays the answer if step 4 shows that the launch cadence itself, not the wait, costs ≥10% of an iteration
on a small design (#44's falsifier).

## What would falsify this
- Step 3 changes the trace → the schedule depends on COMBINE.
- Co-sim shows HLS's float sqrt or divide differing from g++ → the device step length is not bit-exact as planned.
- On the card, exposed host time ≥10% of the iteration on `mgc_fft_a` → build #44 arm A.

Links: [[PLAN_45_update_ports_20261102.md]], [[PLAN_45_integration_20261006.md]] (D6)
