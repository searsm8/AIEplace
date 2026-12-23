# REPORT #45: the host program for full_card_12 (2026-12-23)

**Goal:** an XRT host that drives the whole routed design (`full_card_12`, 200 MHz, [[REPORT_45_cut_the_fat_20261222.md]]),
checked as far as possible without the card, and a card run ready to launch.

**Result:** the host is written and passes end to end against g++ models of the four kernels. No kernel change is needed.
**Nothing here has run on the card**, because vck has no XRT driver loaded (2026-12-23, below). The xclbin is staged and checked.

| check, 2026-12-23, WSL, g++ kernel models, grid 1024 | result |
|---|---|
| smoke: each launch vs its model on the model's inputs, fft_a in 2 chunks | 31 launches, 0 failures |
| loop vs sw_flat, fft_a in 2 chunks, 10 iterations | PASS |
| loop vs sw_flat, adaptec1, 10 iterations | PASS |
| loop vs sw_flat, bigblue4 (3 chunks, 5.05 M movable), 1 iteration | PASS |
| 9 planted mistakes in the loop + 1 in the smoke test | all caught |
| XRT build of both programs | compiles and links |
| card script on the models, with a planted hang | 6 steps pass, the hang stops it, reset is called, exit 1 |
| older gate `placer_pl_check.sh`, fft_a, 30 iterations | PASS, 8 of 8 mutants caught (failed before this branch, section 3) |
| sw_flat vs sw_only, 2 designs to convergence (`placer_check.sh`) | bit-identical, so the golden did not move |
| fft_a to its own stop, vs sw_flat | PASS: 821 iterations vs 823, same stop reason (divergence guard), final HPWL +1.5e-4 |

## 1. How to use it
All in `host/sw_flat`, the same loop as `placer_pl` built with `-DFULL_CARD`:
- `make check-full-card` : the offline gate (`test/full_card_check.sh`), 12 checks, 2.5 min.
- `make full-card-xrt` : `build/full_card_check_xrt` (vs sw_flat) and `build/full_card_host_xrt` (smoke, loop, timing).
- `bash pl/synth/full_card/stage_host.sh` : copies sources and the xclbin to `~/full_card_host` (NFS home, which vck reads),
  checks the sha256 before and after, and prints the xclbin's own clocks and argument lists. Needs build02 open. No card.
- `bash pl/synth/full_card/run_card.sh` : on vck, the card run.

## 2. The interface
Neither AIE graph is started by the host: both run from xclbin load. Four kernels, one compute unit each.

| kernel | launches an iteration | built from |
|---|---|---|
| `update_CU` | STEP, COMBINE x, COMBINE y | this tree |
| `hpwl_gradient_aie_CU_top` | gradient x, gradient y | **commit `af43960`** (run 8's prebuilt .xo) |
| `density_CU_top` | deposit, gather x, gather y | this tree |
| `efield_aie_CU_top` | field solve | this tree |

**One mismatch found, fixed in the host.** The gradient kernel is older than this tree, and its chunk descriptor has 11
words where ours has 9. One chunk works either way; with more, every chunk after the first is misread. Only bigblue4 is
big enough to show it. The host now writes that kernel its own descriptors, and `slot_capacity` cuts fft_a in 2 so the
cheap tests cover it (mutant `wa_chunk_stride`).

Checked against the xclbin's metadata 2026-12-23: all four signatures match the binding tables in order, name and type. The host refuses to run if `update_CU` or `density_CU_top` has another
argument count than its table. For the two AIE movers, compare `stage_host.sh`'s printout with `placer_pl_loop.cpp`.

## 3. What is compared, and how closely
The golden is sw_flat in the same process, fed the device's field and gradient launch by launch, so each check isolates one part.

| quantity | tolerance | worst seen offline | source of the tolerance |
|---|---|---|---|
| rho, HPWL, STEP, COMBINE, gather, schedule trace, final state | bit-exact | 0 differ | the kernels are bit-exact vs sw_flat |
| field Ex, Ey, each solve | rel_rms < 2e-5 | 2.5e-7 | the existing float-FFT gate |
| gradient, each launch | rel_rms < 1e-5, max/rms < 1e-3 | 1.2e-6, 2.3e-5 | `aie_gradient_check`; 4.6e-6, 5.6e-5 on the card 12-08 |
| smoke, all but the field | bit-exact vs the g++ model | 0 differ | the gradient was bit-exact vs its model on the card 12-08 |
| HPWL drift vs sw_flat alone, 10 iterations | 1e-5 | passes | `aie_gradient_check` |

- **The offline AIE is a stand-in** for the field (a float FFT), so the real field error is first seen on the card. The
  gradient's tile model is the one that matched the card.
- **Drift is measured after initialization.** The first step length divides by the change of the gradient over a tiny trial
  step, so ~1e-7 rounding there moves fft_a's HPWL by 2e-4 within 4 iterations. With those two gradients shared, the drift is
  2.4e-7. So two correct runs can differ by 1e-4 early on; that is not a card fault.
- **A run to the stop test** passes if it stops for the same reason as sw_flat with a final HPWL within 5e-3. sw_flat differs from
  itself by 4.2e-4 on adaptec1 (stop at 713 vs 707) and 4.3e-4 on fft_a when only the order of its gradient sums changes.
- **fft_a is no convergence test at grid 1024:** sw_flat itself ends there on the divergence guard (iteration 823, overflow
  0.217). At its own smaller grid it converges. So the card run converges adaptec1 instead.
- **Older bug fixed on the way:** since 2026-12-18 the deposit writes rho in 32 x 32 tiles, but the host read it back by
  columns. Only the check used that readback; it is why `placer_pl_check.sh` had been failing.

## 4. The card run
`run_card.sh`, cheapest first, a timeout on every step. It checks the xclbin's sha256, builds the hosts, then:
smoke of each kernel (field, update, density, gradient), fft_a 1 and 10 iterations, adaptec1 10 iterations, bigblue4 timing
twice, bigblue4 one iteration vs sw_flat, then adaptec1 to its stop test (sw_flat: 713 iterations, HPWL 7.144e7). `LONG=1` adds bigblue4's. It stops at the first failure and resets the card.
Logs: `~/full_card_host/card_runs/<timestamp>/`.

**The numbers it will produce:** median, p10 and p90 ms per phase and per iteration on bigblue4, grid 1024, over 28
iterations, plus the host's share (arguments, scalars, positions, schedule). It runs once with the gradient beside the
deposit and the field, as intended, and once alone. The second shows whether sharing DDR slows any of them, and is the
gradient's own time even if it ends before the field (in the first run the host looks only after the field ends).

Printed beside them, bigblue4 (about 344 K slot beats), 200 MHz, **all estimated**:

| phase | estimate, ms | from |
|---|---:|---|
| STEP | 6.5 | 3.8 cycles a beat, limited by DDR |
| gradient, x + y | 31.4-39.3 | 2 x 15.7 measured on the card at 250 MHz; the high end if the clock limits it |
| deposit | 15.6 | (7.0 measured with 4 lanes + 5.5 for 2 lanes, at 250 MHz) x 1.25 |
| field | 2.6-3.3 | 2.64 measured, at most x 1.25 |
| gather, x + y | 15.9 | 12.7 measured at 250 MHz x 1.25 |
| COMBINE, x + y | 6.9 | 2 cycles a beat an axis |
| **iteration** | **60.7-68.6** | STEP, then the gradient beside deposit + field, then the gathers, then COMBINE; 78.9-87.5 with the gradient alone |

The gradient is the longest phase in every case. The gathers wait for it although they only need the field: started right
after the field, they would overlap it too, for about 47-53 ms an iteration (estimated). That is a host-only change, left
for after the first measurement.

## 5. Not verified
- `stage_host.sh` has not been run (syntax checked only). `run_card.sh` was rehearsed on the models with a stub reset, up to
  its fft_a steps; its adaptec1 and bigblue4 steps were not.
- Anything on the card: XRT buffer placement, clocks, both AIE graphs together under the full loop.
- **Blocked 2026-12-23 19:52:** vck (rebooted 15:19) has neither `xocl` nor `xclmgmt` loaded, so XRT finds 0 devices.
  All cards are on PCIe; the modules are installed for the running kernel. `coyote_driver` holds the other VCK5000 (e1)
  and another user is logged in, so loading the XRT driver is not ours to decide. `run_card.sh` now stops, without a
  reset, when no driver is bound to its card. The hosts compile on vck.

Done 2026-12-23: the xclbin's sha256 matches at the source and in the durable copy `~/full_card_host/full_card.xclbin`.
Its clock table lists only the shell's 299 and 499 MHz clocks; the routed timing report has the generated 200 MHz clock.
- bigblue4 beyond 1 iteration, adaptec1 beyond 10. No design has converged on the device loop yet: fft_a cannot at grid 1024,
  and adaptec1 takes about 30 s an iteration on the models.
Meow.
