# PLAN #44: take the host off the critical path, not out of the loop (2026-11-05)

**State.** Plan only, nothing built, not yet approved by Mark. It keeps #45 D6 (control on the CPU, #44 arm B) and
changes one item of its ABI: the BB step length is computed on the device instead of being written in.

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
