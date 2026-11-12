# REPORT #45 step 7: the device-resident XRT loop for the partial top (2026-11-10)

**State.** `host/sw_flat/device_loop.{hpp,cpp}` runs sw_flat's placement with every per-iteration datapath in the
partial top (`pl/src/top.cpp`): buffers allocated and the design uploaded once, one launch per iteration, 56 bytes
of scalars back, sw_flat's own schedule and stop test on the host, and the current / next swap done as a
kernel-argument swap. `initialization()` runs on the device too. **Bit-exact against sw_flat (`field = "off"`):**
in g++ (top() compiled into the host) on mgc_fft_a and bigblue3 over 12 iterations including initialization, and
over mgc_fft_a's whole 10,000-iteration run; **in sw_emu through XRT** on mgc_fft_a and bigblue3 (2 chunks) over 12 iterations including initialization, with the host mutants caught. Not run on the card (booked
by Mark): `host/sw_flat/test/device_loop_card.sh` is ready. Branch `claude/xrt-host-loop-988a33`.

## Launch sequence
One launch runs top's phases `[first_phase, NUM_PHASES)`: STEP, HPWL x, HPWL y, COMBINE x, COMBINE y. Set A and
set B are the two state sets; `current_set` says which one is [current]. Golden = `Placer::initialization` and
`Placer::iteration_update`, call for call:

| launch | phases | step scalars | golden it replaces | host before / after |
|---|---|---|---|---|
| I1 | HPWL x..COMBINE y | unused | `compute_hpwl_partials`, `merge_borrowed_gradients`, and `estimate_initial_step`'s `combine_gradients` (a zero force leaves the gradient as it is) | before: `initialize_placement`, `send_borrowed_positions`, upload (current = B, so A is [next]). After: lambda_0 = 0, the two L1s from COMBINE's norms, `++iteration` |
| I2 | STEP..COMBINE y | trial step (`initial_trial_step`), momentum 0, flag 0 | `update_precond_weights` + the trial step, its gradient and combine | before: swap (= `cache_state`). After: `set_precond_norms(a1, a2)`, the BB estimate from the norms (exit if not > 0), swap (= `restore_state`) |
| L1 | STEP..COMBINE y | the estimate, momentum from `advance_momentum`, flag 0 | `take_step`, then iteration 1's gradient and COMBINE | before: `advance_momentum`, swap |
| L_k, k ≥ 2 | STEP..COMBINE y | step NaN, `step_from_norms` = 1 (STEP forms the BB step, #44) | `iteration_update(k-1)`'s tail + iteration k's device work | before: `++iteration`, `advance_momentum`, swap. After: `set_precond_norms` from STEP's a1, a2 |

After every launch from L1 on, `close_iteration()` is the host's half of `iteration_update`: read the next probe
positions (temporary, below), the overflow from the host deposit, `record_iteration_results(hpwl, overflow)` with
the HPWL from the device's int64 totals, `update_schedule`, `check_convergence`, the L1s, both norms and the step
length from the norms buffer, the trace row. The restore and the next cache are two swaps that cancel; they are
written out so the code reads as the golden does.

## What stays on the host, and why
- **The initial placement**: its `std::rand` / `mt19937` draws are the golden's; one upload.
- **lambda_0** (`initialize_density_weight`): with `field = "off"` it is 0 by definition. Its two L1 norms only reach
  `density_force_fraction` = gden / (gwl + gden + 1e-8), which is 0 while gden is 0, so COMBINE's per-axis gwl stands in
  for the golden's sum of |gx| + |gy|. **When the field joins this matters:** `initialize_density_weight` sums
  |gx| + |gy| per slot, COMBINE sums each axis then adds, so the golden must move to the per-axis order under
  `combine = "per_axis"` (or the device must produce the other sum) before lambda_0 can be bit-exact.
- **The whole schedule and stop test**, sw_flat's own functions (D6): γ, λ, precond_coef, the three best-solution
  trackers, the divergence guard. They read HPWL and overflow, never COMBINE's output (#44 step 3).
- **The scalars STEP needs** are kernel arguments: momentum, λ·precond_coef, the precond flag, the step flag; the
  trial step and the estimate during initialization. γ reaches HPWL as `inv_gamma` and the table step.
- **The overflow**, until `bin_density_CU` is in the kernel: the host deposit needs the positions (next section).
- **NaN partials**: the golden stops when `compute_hpwl_partials` sees a zero denominator or a NaN gradient; the
  device reports neither, so the loop stops on a NaN in COMBINE's L1 or gradient norm. Exact for the NaN case only.

Placer changes, extract-only so the host feeds device scalars into the same code: `record_iteration_results(hpwl,
overflow)`, `set_precond_norms(a1, a2)` (kappa and the trace's fraction), `advance_momentum()`, `initial_trial_step()`,
`hpwl_from_fixed(totals)`. **`check-placer` 2/2 bit-identical to sw_only after them** (fft_a 628, pci_bridge32_b 715
iterations).

## Buffer and scalar map
Allocated and written once (`upload()`), each in the memory group of the first argument it is bound to:

| buffer | top arguments | contents |
|---|---|---|
| CHUNKS, GROUP_ENDS, RECORDS (×2 ports), MACRO_BEATS, MACRO_OFFSETS, OFFSET_TABLE, EXP_LUT | hpwl_gradient_CU's | the packer's arrays, x then y |
| OWNERS, FUSED_OPS, MOVABLE, SLOT_WORDS, SLOT_TABLE | the update CUs' | fused borrowed exchange, movable lanes, step constants |
| ZERO_FORCE | force_x, force_y | zeros (field off) |
| set A, set B: NODE_X/Y, PROBE_X/Y, GRAD_X/Y | cur_* or next_* by `current_set`; next grad also as combined_x/y | slot-major state, fixed pins in both probe sets |
| INV_PRECOND | inv_precond | 1 / precond_weight; STEP rewrites it |
| NORMS (10 floats), HPWL_TOTALS (2 × int64) | norms, hpwl_totals | the per-launch scalars |

Per launch, host → device: kernel arguments only (first_phase, end_phase, inv_gamma, inv_lut_step, the step struct,
and the 12 state buffers rebound by the swap). **Device → host: 56 bytes** (HPWL totals 16 B + norms 40 B).
**Temporary, separated and timed (`positions_us`):** the next probe positions, both axes, 8 B × num_slots: 0.52 MB on
mgc_fft_a, **44 MB on bigblue4** (5.50 M slots) per iteration, plus the host's deposit (`overflow_us`). Both go away
when `bin_density_CU` returns the overflow excess.

## The kernel interface (one table)
`top_arguments()` in `device_loop.cpp` lists top()'s 46 arguments in order, as of `66a4d16`'s `pl/src/top.cpp`
(signature of 91efad1's split top). Both backends bind from it: the g++ model calls `std::apply(top, ...)` with each
buffer converted to the parameter's pointer or `hls::burst_maxi`, so a mismatch with top's signature is a compile
error; the XRT backend `set_arg`s each element by index, and allocation reads each buffer's memory group from it. The
XRT backend also compares the xclbin's argument count with the table and exits naming the table if they differ. **A
port added to or dropped from top is an edit to `top_arguments` only.**

## sw_emu cannot pass a struct argument; the emulation workaround
Vitis 2022.2 sw_emu does not deliver a by-value struct kernel argument: top's 20-byte `UpdateScalars step_scalars`
arrived as all zeros (STEP took step 0, so I2's BB estimate was 0; probing with momentum 0.5 and λ 0.25 still read 0,
so it is not an offset shift), and a minimal repro kernel with an 8-byte struct crashes the emulated compute unit
("exited unexpectedly", rc 138); a plain int argument passes. The card is fine (top_xrt passed the same struct,
2026-11-10). Workaround, emulation only: `make -C pl xclbin KERNEL=top TARGET=sw_emu` builds from a copy of
`top.cpp` with `step_scalars` as its five fields and the unread `combine_scalars` dropped (a checked `sed`; the build
fails loudly if top's parameter line changes), and the XRT binder, seeing three extra ports, expands the struct.
**Proposed top change (not made):** take the five step scalars as separate arguments and drop `combine_scalars`,
which COMBINE never reads; then sw_emu and hw run the same source and the workaround goes.

## Verified
| check | how | result |
|---|---|---|
| model, mgc_fft_a | `make check-device-loop BACKEND=model`, 12 iterations from the initial placement | PASS: trace text identical (12 rows), [current] and [next] node / probe / combined gradient of all 61,568 movable slots, 1 / precond, all norms, both HPWL totals, 0 differ |
| model, bigblue3 (2 chunks) | same | PASS, incl. **all 50,398 borrowed copies** (both axes), 82 s |
| model, full run | `sw_flat_device` vs `sw_flat_place`, mgc_fft_a, to the stop test | **10,000 iterations** (max_iterations: with no density force overflow never converges), traces identical as text |
| mutants | `no_restore` (skip I2's restore), `stale_momentum` (send the previous momentum), `skip_swap` (no swap at iteration 3) | all 3 caught (13 FAIL lines each) on the model and in sw_emu |
| sw_emu, mgc_fft_a | `make check-device-loop TARGET=sw_emu` | **PASS**, 12 iterations incl. initialization, 25 s with mutants; median sw_emu launch 201 ms |
| sw_emu, bigblue3 | same | **PASS**, 12 iterations incl. initialization, all 50,398 borrowed copies (both axes) 0 differ; 131 s, upload 162.5 MB in 1.6 s, median sw_emu launch 6.3 s |
| unchanged | `check-placer` | 2/2 bit-identical |

## Not verified
- **The card.** Script ready, not run (Mark's booking). The card's xclbin is the split top that passed top_xrt; its
  struct argument is the card's, so the binder takes the 46-argument path there.
- **hw_emu.** Not attempted: it needs the top's full HLS synthesis plus a hw_emu link (hours), then RTL simulation of a
  real design over 14 launches; the top's RTL co-sim on a 4-chunk synthetic fixture took 30 min for 2 launches, and
  the loop needs a real design (the Placer is the golden). The card run is the cheaper next evidence.
- **Overlap.** Each launch is waited on before the host's schedule runs (#44 step 2's overlap is not built: the overflow
  is on the critical path while the host computes it).
- **Field on.** lambda_0 (above) and the force path are untested by construction.

sw_emu is fast enough for these two designs (fft_a 7 s, bigblue3 131 s for 12 iterations plus the CPU golden), so no
reduced case was needed; bigblue4 (5.5 M slots) would be ~3x bigblue3 and was left to the card.

## Timing so far (not card numbers)
Medians per iteration, model backend (top() single-threaded in this process, so `run` is a CPU number):

| | bind | run | scalars | positions* | overflow* | schedule |
|---|---:|---:|---:|---:|---:|---:|
| mgc_fft_a | 0.2 µs | 31.6 ms | 0.2 µs | 125 µs | 729 µs | 79 µs |
| bigblue3 | 0.6 µs | 3.24 s | 0.7 µs | 8.4 ms | **85 ms** | 83 µs |

\* temporary. **The host deposit, not the transfer, is what the temporary path costs on large designs:** bigblue3's
single-threaded `compute_overflow` takes 85 ms, ~4× bigblue4's whole 22.2 ms card launch. On the card it will dominate
the iteration until `bin_density_CU` lands. Over fft_a's 10,000-iteration run the mean `schedule` is 1.4 ms (the
median 79 µs): the best-solution trackers copy every position once overflow is low.

## Card run (for Mark)
```bash
bash host/sw_flat/test/device_loop_card.sh stage
```
```bash
bash host/sw_flat/test/device_loop_card.sh run
```
`stage` copies a clean `git archive` of this branch to `vck:~/device_loop_card` (benchmarks and tabulate linked from
`~/AIEplace`) and builds the three host binaries there. `run` uses card `0000:c1:00.1` and `XCLBIN` (default: the split
top, `/pub/scratch/msears/top_link_split_nofrp_ece777a/pl/build/top.xclbin`): (1) `check-device-loop TARGET=hw` on
mgc_fft_a, mms/adaptec1, bigblue4 with the mutants; (2) mgc_fft_a to the stop test on the card vs `sw_flat_place`,
traces compared as text, `device_times.csv` per launch; (3) bigblue4, 30 iterations of times. **#44's falsifier**
(exposed host time ≥ 10 % of an iteration on mgc_fft_a) reads off (2): `bind + scalars + schedule` against `run`.

Links: [[HANDOFF_45_partial_top_20261105.md]], [[PLAN_44_device_step_length_20261105.md]],
[[PLAN_45_integration_20261006.md]]
