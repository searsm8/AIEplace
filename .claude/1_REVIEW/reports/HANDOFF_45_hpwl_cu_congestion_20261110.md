# HANDOFF #45 — `hpwl_gradient_CU` alone: timing margin, congestion, resources (2026-11-11)

*Running draft (session `hpwl-cu-timing`, branch `claude/hpwl-cu-timing-e4f0c9`, reset to `pl_algo` 66a4d16).
Becomes `REPORT_45_hpwl_cu_congestion_20261110.md` when done. Brief: route the CU alone at 250 MHz, rank its
wiring hot spots, A/B one fix at a time, bit-exact throughout. Meow.*

## Flow
- Scripts (untracked, this worktree): `.claude/2_ARTIFACTS/scratch_hcu/`
  - `send.sh <run> <link|verify|cosim> [freq]` (Git Bash, worktree root): snapshot of `pl/` + `host/sw_flat/`
    (`git stash create`, or `FILES="..."` = HEAD + only those files) → `build:/pub/scratch/msears/<run>`, launched detached.
  - `hcu_build.sh`: production link (no counters; no_bufg + noc_qos + skipTimingCheck; HLS 400 MHz; SAVE_TEMPS), then
    `worst.txt` (WNS/TNS/failing/near<0.1), `worst.txt.util`, `worst.txt.hier`, `near.csv`; `build.done`, `analysis.done`.
  - `hcu_verify.sh`: C-synth at 2.5 ns (+ RTL co-sim 1536/hazard 4 with `cosim`).
  - `group_near.py <near.csv> [filter]`: endpoints grouped by (start, end), indices folded.
- Bit-exact gate before/after each change: `make -C pl test`, `make -C host/sw_flat check-record-stream`, `check-top`.
- Congestion: `Route 35-448` (global; absent = below 5) and `Route 35-581` (timing) in the impl `runme.log`.

## Builds (250 MHz, standalone kernel)
| run | change | WNS | failing | near<0.1 | cong. global/timing | LUT / FF / DSP / RAMB36 / URAM | dir |
|---|---|---|---|---|---|---|---|
| L (11-05, counters) | two-port records, COUNTERS=1 | −0.015 | 4 | 420 | 5 / 6 | 150,243 / 227,511 / 826 / 210 / 256 | `tpr_cu/counters` |
| **base** | 66a4d16 production | **−0.013** | 4 | **370** | <5 / 6 | **144,639 / 219,423 / 826 / 202+9×18K / 256** | `hcu_base` |
| V1 | load split (`slot_passes.hpp`) | −0.012 | 2 | **187** | 5 / 6 | 145,575 / 220,648 / 826 / 206.5 / 256 | `hcu_v1` |
| V2 | V1 + free-running `wa_sums`/`wa_gradient` (V2b) | −0.019 | 3 | **34** | <5 / 6 | **140,032 / 198,544** / 826 / 202+9×18K / 256 | `hcu_v2` |
| V3 | V2 + zero loop row/enable registered (V1b) = 6048a22 | −0.001 | 1 | 136 | **6** / 6 | 140,655 / 198,545 / 826 / 202+9×18K / 256 | `hcu_v3` |
| V5 | 1dd1bac = V3 + LUT 256 (R1) + adder→URAM regs (V4) | running (relaunched 11-12 16:13; `hcu_v5` stalled mid-route, ticket loss) | | | | | `hcu_v5b` |
| V6 | c243c6e = V5 + refresh DATAFLOW | running (relaunched 11-12 16:13; `hcu_v6` stalled in placement) | | | | | `hcu_v6b` |

## Variants
- **V1 (committed 7a82382)**: load = DDR reader → FIFO → `read_nb` pos writer, + own grad zeroer. Bit-exact 3/3 checks,
  C-synth II=1, co-sim PASS. Routed: near-critical halved; new worst group = zero loop's init → grad_URAM (44, 6 lv).
- **V1b (6048a22)**: zero loop's row/enable through `pipe_reg` (in `slot_arrays.hpp`).
- **V2 routed**: near-critical 187 → 34, LUT −5.5 K vs V1 (−4.6 K vs base), FF −22 K: the beat-loop stall enables
  were the bulk of the near-critical set. All 3 failing endpoints and 17/34 near are the zero loop's `ap_start`
  replica → grad_URAM (7 levels) — the V1b target, not yet in this build. Next: m_axi `dout_vld` → pos_URAM (9, +0.014).
- **R1 (ed08f8b)**: `GRAD_LUT_MAX` 1024 → 256 (every host's table is 242): −32 RAMB36 expected. Co-sim PASS (`hcu_v4_cs`).
- **V4 (20ed31c)**: refresh/fold adder outputs through `pipe_reg` before the URAM write ports. Co-sim PASS (`hcu_v4_cs`).
- **V3 routed**: the zero loop is gone from the near list (V1b worked). Groups: `wa_sums` enable → its own `grp_p`
  regs 33 (+0.070, 0 levels: placement spread, not logic), fold CE → pos_URAM (acc) 13 (the 1 failing, −0.001),
  DSP → grad_URAM 12 (V4's target), gmem `dout_vld` → `a_beats` FIFO BRAM 10, NoC NMU → `rs_rreq` 8. Near 34 → 136
  and global congestion <5 → 6 for a 2-register change: that is build-to-build variation, so single builds within
  ~100 near endpoints or one congestion level are not separable.
- **V7 (uncommitted)**: fold as DATAFLOW too (`read_fold_beats` → FIFO → `read_nb` `fold_macro_beats`, moved to
  `slot_passes.hpp`). Bubbles only widen the acc RAW distance. Bit-exact 3/3; co-sim running `hcu_v7_cs`.
- **V6 (c243c6e)**: refresh as DATAFLOW (`read_macro_beats` → FIFO → `read_nb` `write_macro_pins`, in
  `slot_passes.hpp`): V2's next group was gmem3 (`macro_beats`) `dout_vld` → pos_URAM (11 endpoints, +0.014),
  refresh's m_axi stall reaching the URAM enables. Bit-exact 3/3; C-synth every loop II=1 (`refresh_macros` depth 8);
  co-sim PASS (`hcu_v6_cs`).
- **A1 (reverted, C-synth only)**: `chunks`/`hpwl_total_fixed` adapters at 1 outstanding, burst 2 (standalone top).
  C-synth: BRAM 184 → 184, FF −5.5 K. C-synth does not size m_axi FIFOs, so this needs a link; and the production
  bundles are in `top.cpp` (not this brief's file). Routed per-adapter cost (V2): 512-bit read adapters 7 RAMB36 +
  1 RAMB18 each (gmem0/1/2/6), gmem3 5, gmem8 (write) 8, gmem5 1, gmem9 0 — ≈ 1.0–1.1 K LUT each. `chunks` reads one
  descriptor per chunk yet gets a full 7.5-BRAM adapter: the clearest cut, for `top.cpp`'s owner.
- **V2 / V2b (6048a22)**: `wa_sums`/`wa_gradient` per-net reads `read_nb` + hold register, valid-gated state/outputs;
  V2b adds `pipe_reg` on the windows before the reduction tree (V2 alone chained a 4.0 ns est. stage). V2 co-sim PASS;
  V2b C-synth II=1 (`wa_sums` depth 73→57, `wa_gradient` 61→58; worst est. 2.995 ns vs base's 2.876).
- Tree V1+V1b+V2b: bit-exact 3/3; co-sim PASS (`hcu_v12b_cs`).

## Ranking
- Base (370 < 0.1 ns): `wa_gradient` enables ~100, load 69, `wa_sums` enables ~39, grad_URAM → drain/fold read regs 30,
  refresh/fold → pos_URAM ~40.
- Build L (420): `wa_sums` `first`-predicated bbox read → stage enables 164, load 60, fold CE ~45, DSP → URAM ~40.

## Base utilization (routed, LUT)
`wa_gradient` 53.7 K, `hpwl_CU` 35.9 K, `wa_sums` 32.6 K, 8 m_axi ~8.7 K (each ~1.1 K LUT, 5–8 RAMB36), fold 3.4 K,
refresh 1.2 K. RAMB36: beat loop 80, m_axi ~42, `lut_BRAM` ~64 (32 copies × 1024; production uses 242), offsets 16.

## In flight
- `hcu_v5b` link (1dd1bac), `hcu_v6b` link (c243c6e), `hcu_v7b_cs` co-sim (V7), all under `krenew -K 30` (send.sh): the
  first launches stalled overnight when their Kerberos ticket (1 h, tied to the ssh session) expired.
