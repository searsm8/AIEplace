# REPORT #45: Geert's 96-lane field solve checked against Placer::field_solve (2026-11-20)

**Verdict: Geert's PL code computes our field, times exactly 4.** After that one constant, Ex and Ey match the golden to
~1e-7 rel_rms on mgc_fft_a, adaptec1 and bigblue4, with a double or a float FFT standing in for the AIE. His stream
framing is self-consistent. Nothing here says how fast it runs or whether it fits; no card or synthesis numbers exist
in his branch. Meow.

## What was checked
- **Code:** `origin/geert` at a36dce8, `vck5000/pl/src/v4_density_accelerator_96lanes` (`density_accelerator`,
  `density_mm2s`, `density_s2mm`, his twiddle and omega tables), compiled **unchanged** with g++ and the Vitis HLS
  headers. Nothing of his is committed on this branch; the check extracts it with `git archive`.
- **Harness:** `host/sw_flat/test/geert_field_check.{cpp,sh}`, `make -C host/sw_flat check-geert-field` (~1 min).
  - His top runs as written: all 8 passes, his state machine, his DDR region layout.
  - Only his two dataflow calls are renamed at compile time to hooks. One runs his `density_mm2s`; the other FFTs
    every frame left on the 96 to-AIE streams (forward, unnormalized, natural order), then runs his `density_s2mm`.
- **Golden:** the same as `check-efield`. Each design is run 30 iterations at grid 1024 (D6 config, row cap lifted).
  The device's deposit gives rho, and `Placer::field_solve` (double FFTs) gives the field.
- **Orientation:** his frames are matrix **columns**, so his `M[r][c]` holds the golden's `density[c][r]`, and his
  `FIELD_X/Y[r][c]` is the golden's `efield[c*N + r]`. His x axis is the second index of a row-major matrix; ours is
  the first.

## Results
| design | double stand-in: Ex / Ey | float stand-in: Ex / Ey | fitted scale (golden / his) |
|---|---|---|---|
| mgc_fft_a | 9.0e-8 / 1.24e-7 | 1.58e-7 / 1.83e-7 | 0.24999998 |
| adaptec1 | 1.13e-7 / 1.34e-7 | 1.83e-7 / 1.81e-7 | 0.24999999 |
| bigblue4 | 9.99e-8 / 1.02e-7 | 1.81e-7 / 1.65e-7 | 0.24999999 |

- Each row is the rel_rms after a least-squares scale. Bounds are 1e-6 (double) and 2e-5 (float), the same as
  `check-efield`. For comparison, efield_CU's own numbers are ~1e-7 (double) and ~2e-7 (float).
- **Streams:** 8 passes × 11 frames on lanes 0-63 and × 10 on lanes 64-95. TKEEP and TSTRB are all ones, TLAST is
  set on point 1023 of every frame only, and nothing is left on any stream.
- **Planted errors fail**, through `GEERT_EDIT` (a sed expression applied to his sources):
  - Ex's and Ey's numerators swapped in his mm2s: rel_rms 0.96 and scale 0.15 / 0.21; [1], [2] and [3] fail.
  - TLAST moved to point 1022: 16,384 protocol errors; [4] fails.

## The factor of 4
golden = his / 4, the same on every design and both fields (to 1e-7). Where it comes from:

| step | his design | golden |
|---|---|---|
| forward DCT | Σ xₙ cos(·), no scale | 1/N per pass |
| inverse | Makhoul's inverse-FFT form, so (2/N) × DCT-III each | unnormalized |

The 1/N² parts cancel between the two, leaving a constant 2² = 4 for the full field solve. It is a power of two, so
folding it into his field scaling (omega numerator × 0.25) is exact in float. A constant on the field would be
absorbed by the λ initialization ratio but should not be relied on. **Decision for Mark/Geert:** fold it on his side,
or let the integration scale by 0.25.

## Other observations from reading his code (not measured)
- **8 passes, not 6.** Passes 3 and 4 compute the potential (IDCT, IDCT into region 3), which the force does not use.
  Dropping them saves a quarter of the passes.
- **Inverse passes read DDR twice per point**: word n and word N−n, both single 64-byte reads at a 4 KB stride
  (mm2s II=2). His s2mm then holds a 16 × 1024 tile before writing it, so the read and write are not overlapped.
  Whether DDR keeps 6 such ports busy is his card measurement to make.
- **He already uses the Hermitian IDCT form** (q[n] + i·q[N−n]) × twiddle, so packing two rows per FFT applies to
  every one of his passes (see `pl/src/modules/efield/check_real_fft_packing.py`).
- **Graph control:** his host never calls `xrt::graph`; the graph runs from load. If his card run passes his own
  check, the "only the first frame after load is right" failure (explainer Q5) does not occur in his build. Ask him.
- **DSPLib:** the submodule moved to the 2025.2 branch (a36dce8); our tools are Vitis 2022.2. Does it build there?

## Reproduce
```bash
cd host/sw_flat && make check-geert-field                                    # 3 designs, ~1 min
GEERT_REV=<sha> bash test/geert_field_check.sh ispd2015/mgc_fft_a          # another revision of his
GEERT_EDIT='s/(n == MATRIX_DIMENSION - 1);/(n == MATRIX_DIMENSION - 2);/' bash test/geert_field_check.sh ispd2015/mgc_fft_a   # must FAIL
```
