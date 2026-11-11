# REPORT #45: what a fixed-point WA gradient costs and saves in hardware (2026-11-10/11)

*Hardware half of the fixed-point cost/benefit study (Mark, 2026-11-10: explore in depth, not yet approved).
Accuracy is the sibling session's (C2) half. Branch `claude/wa-fixed-hw-1384cd` (from `pl_algo` 66a4d16).
Prototype: `pl/synth/hpwl_fixed/`. Model: `host/sw_flat/placer/wa_fixed.cpp` (unchanged). Earlier study:
[[REPORT_45_hpwl_fixed_point_20261106.md]]. DRAFT: sections marked PENDING are not measured yet.*

## 1. What was built
- **Float baseline** `float_top.cpp`: the CU's own `hpwl_CU` / `wa_sums` / `wa_gradient` (#included unchanged), in
  a stream-fed shell (no DDR ports, no refresh/fold), the CU's FIFO depths. Gather through scatter-add.
- **Fixed top** `wa_fixed_hw.hpp` / `wa_fixed_top.hpp` / `fixed_top.cpp`: the same three stages, the model's
  arithmetic in `ap_int`, `WaCfg<V, A_MUL, SPLIT>`:

| variant | value bits V | a·x multiply |
|---|---|---|
| fx24 | 24 | as the model (a 25 bits unsigned × x 27 signed) |
| fx26t | 26 | a truncated to 23 bits and 1.0 saturated, at a·x only (B, w keep 26) |
| fx26 | 26 | full width, HLS maps it |
| fx26s | 26 | exact split: a (26 bits, 1.0 by mux) × x's top 24 bits on one DSP, x's low 3 bits in fabric |
| fx32 | 32 | full width (trend) |

- **Reciprocal: exact integer divider** r = 2^2V / B in fabric, one per net and sign (16 per beat). Chosen
  because it equals the model's `one2 / B` by construction (a table + Newton step needs a correction step and
  2-3 multiplies to be exact) and uses no DSP; the float CU already spends 16 fabric `fdiv` at the same place.
- Exact tricks in every variant (bit-identical): the two host scalars are 24-bit mantissas in [2^23, 2^24), so
  value·mant = (value << 23) + value·mant_lo with a 23-bit operand; `u` kept at V+8 bits (below).
- Slot capacity 128 K in both float and fixed synthesis tops (one URAM per bank); arithmetic is what is compared.

## 2. Bit-exact against the model (measured, `make -C pl/synth/hpwl_fixed check`)
`wa_fixed_check` compiles `wa_fixed.cpp` unchanged through `model_capture.cpp` (hooks its final `ldexp(q, -24)` to
capture each slot's exact int64). Tolerance-free, exits non-zero on any difference. 30 float iterations, both axes:
- `wa_fixed_ref.hpp` (the model, width-parametrised, int128) equals the model's integers on **every** slot-axis.
- Every variant's HLS C equals its reference per gradient slot (after an exact host macro fold); fx24 equals the
  model directly; HPWL equals `stream_hpwl_fixed_point`; **0 values** outside the device's ap_int widths.
- **PASS 6/6:** mgc_fft_a (P=5), mgc_pci_bridge32_b (5), adaptec1 (11), mms/adaptec1 (11, movable macros),
  mgc_superblue11_a (P=3, widest values, 925,632 slots), bigblue4 (3 chunks, 2,442,304 slots).

**Two facts the check found:**
- **Host trap (device input, not a model bug):** the packer's FIXED_PIN slot images are fl(node + offset); the
  model floors node and offset separately. Fed the float image, the device differs on a few slots (fft_a: 12,
  HPWL 2 units). The host must build those constant slots as floor(node·2^P) + floor(offset·2^P).
- **u needs only V+8 bits:** where w ≠ 0, |u| < 13 on all six designs (asserted); where w = 0 the model's g is 0
  whatever u is. The model computes u in 128 bits; the device does not need to.

## 3. C-synthesis (Vitis HLS 2022.2, xcvc1902, measured; `pl/synth/hpwl_fixed/prj/<variant>_<period>/`)
PENDING for all but fx24 at 3.33 ns: **400 DSP, every loop II=1, slack +0.03 ns**; depths stage A 18, B 20,
C 67 cycles. LUT estimate 213 K (csynth's LUT runs ~1.75-2x Vivado's).

**fx24 DSP by operation** (`dsp_by_op.py`, from the cores' operand widths; per lane and sign unless noted):

| operation | core | DSP each | count | DSP |
|---|---|---|---|---|
| exp index t = d·mult, lerp delta·frac | 27u×23u + 20u×16u | 2 | 32 | 64 |
| C term a·x | 27s×25u | 2 | 32 | 64 |
| u = (x·2^(V−P) − wa)·inv_gamma | 52s×23u | 3 | 32 | 96 |
| w = a·r | 25u×25u | 2 | 32 | 64 |
| w·u | 25u×32s | 2 | 32 | 64 |
| wa = C·r, per net | 58s×25u | 3 | 16 | 48 |
| **total** | | | | **400** |

All adds, compares, the four sum trees, the merge and the scatter-add are fabric (0 DSP).

## 4. Vivado out-of-context synthesis (build server) — PENDING
`/pub/scratch/msears/wa_fixed_6c8331e/pl/synth/hpwl_fixed/` (`run_ooc.sh`: csynth + `export_design -flow syn` at
3.33 ns, then `post_syn.tcl` → `ooc/<variant>/{util,util_hier,timing}.rpt, dsp_cells.tsv`).

## 5. Next
Fill sections 3-4, the CU-wide DSP freed, pipeline depth and grad_URAM forwarding, clock, LUT/wiring, risks,
recommendation. Meow.
