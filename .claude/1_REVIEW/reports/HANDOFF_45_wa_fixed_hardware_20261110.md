# HANDOFF #45: fixed-point WA gradient, hardware side (2026-11-10)

*Session ran out of usage mid-task. This is the draft of `REPORT_45_wa_fixed_hardware_20261110.md`. Branch
`claude/wa-fixed-hw-1384cd`, reset to `pl_algo` 66a4d16. Prototype: `pl/synth/hpwl_fixed/`.*

## Done (measured)
- **Float baseline top** `float_top.cpp`: the CU's own `hpwl_CU`/`wa_sums`/`wa_gradient` (#included, unchanged),
  stream-fed, same FIFO depths. Not yet synthesized.
- **Fixed top** `wa_fixed_hw.hpp` + `wa_fixed_top.hpp` + `fixed_top.cpp`: the model's arithmetic in `ap_int`,
  `WaCfg<V, A_MUL, SPLIT>`. Variants: fx24 (model), fx26t (a truncated to 23 bits at a·x only), fx26 (full),
  fx26s (a·x as 1 DSP + 3-bit fabric partial product, exact), fx32. Reciprocal: exact HLS integer divider
  r = 2^2V / B in fabric (bit-exact with the model by construction, 0 DSP; the float CU already pays 16 fabric fdiv).
  Exact tricks in all variants: the normalized scalar multiplies use mant = 2^23 + mant_lo (23-bit operand + shift).
- **Bit-exact harness** `make -C pl/synth/hpwl_fixed check` (`wa_fixed_check`, tolerance-free, exits non-zero):
  compiles `wa_fixed.cpp` unchanged via `model_capture.cpp` (hooks its final `ldexp(q,-24)` to capture exact
  int64 per slot). **PASS 4/4** (fft_a, pci_bridge32_b, adaptec1, mms/adaptec1, 30 iterations): the
  width-parametrised reference `wa_fixed_ref.hpp` equals the model on all slot-axes at V=24; every variant's HLS C
  equals the reference per slot; HPWL equal; 0 values outside the device ap_int widths.
  bigblue4 + superblue11_a run was started (`build/check_big.out`); result not read.

## Findings so far
- **Host trap:** packer FIXED_PIN slot images are fl(node+offset); the model floors node and offset separately.
  Fed the float image, the device differs on a few slots (fft_a 12, HPWL 2 units). The host must build fixed-pin
  slots in fixed (harness does). Noted for C2.
- **u needs only V+8 bits:** where w ≠ 0, |u| < 13 (checked on data); where w = 0 the model's g is 0 anyway.
- **Expected (not measured):** the model's combiner is multiply-heavy — per lane and sign: t, lerp, a·x, w = a·r,
  u = diff·inv_gamma (diff ~V+28 bits), w·u; per net wa = C·r (C ~V+34 bits). A hand count gives ~11 DSP per
  lane-sign, ~400 DSP for the beat loop vs ~794 float: **likely less saved than the earlier 490-570 estimate**.
  Plus runtime barrel shifters (lut_shift, gamma_shift, P) on ~128 values per beat: a LUT cost to measure.
  Candidate model reorder for C2: work net-locally in the LUT-index domain (t), which removes the wide diff and
  C multiplies and the P shifts (#15's reframing). Not built.

## Next steps
1. `VARIANT=<v> PERIOD=<3.33|4.0> vitis_hls -f synth.tcl` for flt, fx24, fx26t, fx26, fx26s, fx32 (fx24 @3.33 was
   started locally, result unread; local disk ~8 GB free, check `du -sh prj`).
2. Build server (tunnel was closed 2026-11-10; ask Mark to `wsl ssh -fN build`): `EXPORT=syn` for each variant,
   then `vivado -mode batch -source post_syn.tcl -tclargs <prj>/<v>/sol1/impl/verilog/project.runs/synth_1 <out>`
   → DSP/LUT/FF/CARRY8/timing and `dsp_cells.tsv` (DSP per operator, pre-adder, cascade).
3. Confirm the float top's DSP matches the CU breakdown (794 for the beat loop, without refresh/fold).
4. Table, CU-wide DSP freed (add refresh 16 + fold 15 as fixed adds), grad_URAM RMW depth, report. Meow.
