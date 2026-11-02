# #45: three ways `iteration_update_CU` can move less DDR data (2026-11-02)

**Answer.** All three reductions give the same bits, in software. Streams per iteration drop from 31 to 21:
bigblue4 626.9 -> 424.7 MB (-32 %), slot arrays on owned + filler beats only. **Built into `iteration_update_CU`
the same day (see Update): bit-exact, and it shrank.** The placer is unchanged. DDR time is not measured.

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

## Update 2026-11-02 (later): built into the CU
Mark: "build them". COMBINE no longer reads the 4 probe arrays and returns grad, gwl, gden. STEP returns a1, a2 and
`|v_next - v|^2`, reads `slot_words` + `slot_table` (new `format/slot_constants.hpp`; host side
`host/sw_flat/step_constants.hpp`), and never reads the old `inv_precond`.

**Tier 1 5/5; `check-iteration-update` 5/5 bit-exact incl. bigblue4, with the old `inv_precond` NaN before every
STEP; `check-update-traffic` 44/44; `check-placer` 2/2.** The tier-1 fixture's cell widths are now 16 values, since
random widths overflowed the 128-row table (the host exits on that, correctly).

| C-synth, 2.5 ns, II=2 | before | after |
|---|---:|---:|
| DSP | 408 | **400** |
| LUT est. | 446 K | **420 K** |
| FF | 549 K | **488 K** |
| BRAM18 / URAM | 256 / 0 | 256 / 0 |
| clock est. | 2.354 ns | 2.354 ns |
| DSP: merge / COMBINE / STEP | 128 / 160 / 120 | 128 / 112 / 160 |
| m_axi bundles | 27 | **23** |

Three CUs: 1,915 of 1,968 DSP; 37 ports of 30, so the port plan is still required. STEP and COMBINE each read fewer
streams: 12 reads + writes and 9, from 18 and 13. HLS put the table in fabric, not BRAM. Vivado has not run on it.
**Still not exercised:** `precond_enabled = false` on the CU, and STEP during initialization, which the host's first
BB step needs. The reduced figures here do not depend on them, but the integrated loop will.

## Reproduce
```bash
cd host/sw_flat && make check-update-traffic check-iteration-update check-placer
```
Logs: `host/sw_flat/build/update_traffic_logs/`.

Links: [[REPORT_45_iteration_update_CU_20261029.md]], [[REPORT_45_hpwl_gradient_cycles_20261102.md]]
