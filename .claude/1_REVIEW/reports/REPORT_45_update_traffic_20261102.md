# #45: three ways `iteration_update_CU` can move less DDR data (2026-11-02)

**Answer.** All three reductions give the same bits, in software. Streams per iteration drop from 31 to 21:
bigblue4 626.9 -> 424.7 MB (-32 %), slot arrays on owned + filler beats only. Nothing is built: the CU and the
placer are unchanged, and DSP, BRAM and timing are not measured.

## Results
| reduction | streams saved | check | result |
|---|---:|---|---|
| Sum `|v_next - v|^2` in STEP, so COMBINE stops reading 4 probe arrays | 4 | `make check-update-traffic`: bit-equal to `lipschitz_estimate` every iteration; mutant (largest term dropped) caught | 44/44, 30 iterations each, grid capped at 1024 |
| `area` + 4 die arrays from a table, with one word per slot (index + pins) replacing `num_pins` | 5 | same: every movable slot rebuilt from word + table, bit-equal | 44/44 |
| STEP stops reading old `inv_precond` | 1 | `make check-iteration-update`: old array all NaN before STEP, NaN on non-movable lanes in COMBINE | 5/5 bit-exact incl. bigblue4; forcing STEP to read the old value fails 61,568 of 61,568 slots (fft_a) |

`make check-placer`: 2/2 still bit-identical to sw_only.

## Table and word
Rows are distinct (width, height) bit pairs. No two rows hold the same constants, so it cannot shrink further.
| suite | rows | index bits | max pins |
|---|---:|---:|---:|
| ISPD2005 | 29-49 | 5-6 | 9-18 |
| ISPD2015 | 4-39 | 2-6 | 5-7 |
| MMS | 40-105 | 6-7 | 119-14,002 (mms/newblue3) |

Worst case is 7 index + 14 pin bits = 21, so 32 bits is ample.

## Decisions and limits
- **The update needs its own index word.** `bin_density_CU`'s index holds `NO_DEPOSIT` for slow-path slots, so it
  cannot be reused as it stands.
- **COMBINE still has to come first.** Only `|v_next - v|^2` moves; `|P^-1 (g_next - g)|^2` needs the new gradient,
  so the host's step length still sits between two calls.
- **`precond_enabled = false` needs no read either:** `precond_weight` starts at 1 and never changes, so the CU
  can write 1.0. Not exercised here; the checks run with the preconditioner on.
- **[2] covers iterations 1-30, not whole runs.** The first sum needs a STEP during initialization, which the
  device does not run yet.
- **Not measured:** the table's cost (5 floats per row, 16 lookups per beat at II=2) and whether the moved sum
  fits STEP's DSPs. The golden `iteration_update_check` compares the CU as it is, not a modified CU.

## Reproduce
```bash
cd host/sw_flat && make check-update-traffic check-iteration-update check-placer
```
Logs: `host/sw_flat/build/update_traffic_logs/`.

Links: [[REPORT_45_iteration_update_CU_20261029.md]], [[REPORT_45_hpwl_gradient_cycles_20261102.md]]
