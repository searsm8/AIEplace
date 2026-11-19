# HANDOFF #45: the field solve's pre/post-processing on the PL, `efield_CU` (2026-11-19)

Running draft; becomes `REPORT_45_field_pl_20261119.md` when the routed build is in.
Branch `claude/field-pl-eefc22` (from `pl_algo` c2522b8). Not pushed, not merged. `top.cpp`, `tasks.md`,
`summary.md` untouched.

## State
1. AIE interface spec: **done** → [[EXPLAINER_45_aie_fft_interface_20261119.md]].
2. `pl/src/modules/efield_CU.hpp`: **done** (ed800ad).
3. Offline verification: **passes** (below).
4. Size and time: **C-synth done** (`ef_ooc2`); Vivado OOC synth running (`ef_ooc2`); routed link alone running
   (`ef_route1`), both on build02 under `/pub/scratch/msears/`.
5. Fit answer: draft below, final after the routed numbers.

## The module
`efield_CU` (name: the primary output is the electric field; sw_flat calls it `efield`). Six passes, one datapath
time-shared by all of them:

| pass | reads | transform along rows | writes (transposed) |
|---|---|---|---|
| 1 | RHO | DCT | SCRATCH |
| 2 | SCRATCH | DCT | EY (holds A = a_uv until pass 5) |
| 3 | EY, scaled by w_u / (w_u² + w_v²) on load | IDCT | SCRATCH |
| 4 | SCRATCH | IDXST | EX |
| 5 | EY, scaled by w_v / (w_u² + w_v²) on load | IDXST | SCRATCH |
| 6 | SCRATCH | IDCT | EY |

- **DDR:** one 16 MB buffer `field_DDR` = RHO | SCRATCH | EX | EY, each 1024 × 1024 float in bin_density_CU's
  `rho_DDR` / density_force_CU's field layout ([col][row], 16 rows a beat). Two m_axi ports (one read, one write)
  on that one buffer, so the six passes differ only in offsets.
- **Per band of 32 rows**, a DATAFLOW of four processes at one beat a cycle: `load_band` (DDR → row buffer,
  scaling on passes 3 / 5), `send_band` (pre-processing, one beat to each of 8 lanes a cycle), `recv_band`
  (post-processing), `write_band` (corner turn, one 512-bit beat a cycle). Both buffers ping-pong.
- **Spectral scaling** is field_solve's own float sequence, `(a·fs·w)/(w_u·w_u + w_v·w_v)`, with the forward
  DCT's 1/N per pass moved into `fs = 1/N²`. A power of two commutes with float rounding, so this step rounds
  exactly as the golden. The ROMs (twiddles, ω, ω²) are generated hex-float constants
  (`efield/gen_efield_tables.py`), checked bit for bit against `<cmath>` in the harness.

**Kept from the legacy `dct_transpose_pass`** (verified there): Makhoul shuffle on send + twiddle-and-real on recv
for DCT; conjugated pre-twiddle + real part + unshuffle for IDCT; the input reversal and odd-output sign flip for
IDXST; the fused corner turn; 8 lanes interleaved per beat; one twiddle ROM lookup per beat shared by the lanes.
**Changed:** send and recv are separate processes (legacy sent 8 frames, then read them back, so the AIE idled
between); the row buffer holds a 32-row band; ROMs are constants, not `cosf`/`sinf` cores; the 1/N normalization
moved into the scaling; the spectral scaling is fused into the inverse passes' load (legacy had a separate
MODE_SPECTRAL pass over DDR); the transposed write is one 512-bit beat a cycle instead of scalar floats; recv
issues exactly two stores per lane per beat (C-synth put the first version at II=2: each branch had its own pair).

## Verified
| gate | what | result |
|---|---|---|
| `make -C pl test` → `efield_CU_test` | ROMs bit-exact; Ex, Ey vs field_solve's sequence of sw_only's own `DCT_fft`/`IDCT_fft`/`IDXST_fft` on 2 synthetic maps; stream protocol (768 frames per lane, TKEEP, TLAST, nothing left over) | double stand-in rel_rms **7.0e-8 .. 1.08e-7** (bound 1e-6); float stand-in **2.2e-7 .. 1.67e-6** (bound 2e-5) |
| `make -C pl test` → `efield_mutants` | DCT twiddle sign flipped; IDXST sign flip removed; transpose one column off | all 3 caught (rel_rms 0.48, 1.41, 780) |
| `make -C host/sw_flat check-efield` | vs **`Placer::field_solve` itself**, rho from `deposit_fixed_point` after 30 iterations at grid 1024 | 3 / 3 PASS, table below |
| `make -C host/sw_flat check-placer` | `grid_row_cap` switch added to sw_flat (default on) | bit-identical, 2 / 2 |

| design (grid 1024, 30 iterations) | double FFT: Ex / Ey | float FFT: Ex / Ey |
|---|---|---|
| mgc_fft_a | 1.07e-7 / 8.7e-8 | 1.82e-7 / 1.85e-7 |
| adaptec1 | 9.4e-8 / 1.18e-7 | 2.03e-7 / 2.15e-7 |
| bigblue4 | 7.9e-8 / 7.5e-8 | 2.26e-7 / 2.28e-7 |

The double stand-in measures the PL's own error (float twiddles, float intermediates); the float stand-in is a
radix-2 cfloat FFT, which approximates but is not DSPLib's (different radix and twiddles). Both are ~4 orders below
the 1e-3 the legacy card test used. The real-design rho maps come from sw_flat in process, not from dump files: the
golden is then the real `Placer::field_solve`, and the harness follows the `check-density-force` pattern.

**Deviation to note:** sw_flat caps the grid at the row count (adaptec1 and mgc_fft_a get 512), so the check needs
grid 1024 that sw_flat could not produce. Added `PlacerConfig::grid_row_cap` (default true, no TOML key);
`efield_check` turns it off. For Mark's "grid 1024 for every design" the integration will need the same.

## Size and time (C-synthesis, 250 MHz target, `ef_ooc2`)
All four loops at **II = 1** (`load_beats` depth 103, `send_beats` 8, `recv_beats` 8, `write_beats` 71); estimated
2.93 ns (budget 2.92 after HLS's 27 % uncertainty).

| | LUT | FF | DSP | BRAM18 | URAM |
|---|---|---|---|---|---|
| efield_pass (datapath) | 14,725 | 24,100 | 120 | 392 | 0 |
| — load_band (16 scaling lanes: 16 fdiv in LUT) | 5,106 | 11,025 | 48 | 0 | 0 |
| — send_band | 5,392 | 4,509 | 40 | 4 | 0 |
| — recv_band | 3,376 | 7,554 | 32 | 4 | 0 |
| — write_band | 221 | 815 | 0 | 0 | 0 |
| — buffers: rows 64 banks × 4, band 8 × 16 | | | | 384 | |
| 2 m_axi adapters (C-synth figure; routed ~1-2.5 K LUT and 7-8 RAMB36 each, per the full top) | 69,396 | 9,342 | 0 | 0 | 0 |

C-synth LUT has run ~2× the routed value on every CU measured; the OOC and routed numbers replace these.

**Time per iteration (six passes), PL only:** 425,564 cycles = **1.70 ms** at 250 MHz (70,925 per pass: 32 bands ×
~2,050 cycles + fill), with the AIE modeled as a zero-latency, full-rate stream and DDR as ideal.
