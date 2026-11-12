# REPORT #45 — `hpwl_gradient_CU` alone: timing margin, congestion, resources (2026-11-10 .. 11-12)

*Session `hpwl-cu-timing`, branch `claude/hpwl-cu-timing-e4f0c9` (from `pl_algo` 66a4d16, not pushed). Brief: route
the CU alone at 250 MHz, rank its wiring hot spots, A/B one fix at a time, bit-exact throughout. Target: WNS ≥ +0.1 ns
and congestion ≤ 4 with fewer LUT than baseline, or a measured account of why not. Meow.*

## Summary
**Recommended new CU baseline: 1dd1bac (build V5b)** — the branch HEAD's code is identical to it.
WNS −0.013 → **+0.008**, failing 4 → **0**, near-critical (< 0.1 ns) 370 → **45**, LUT 144.6 K → **140.8 K** (−3.8 K),
FF 219.4 K → **198.9 K** (−20.5 K), RAMB36-equivalent 206.5 → **174.5** (−32). Bit-exact on all three gates, every loop
II=1, RTL co-sim PASS. **The target is not met**: WNS +0.008 is not +0.1, and timing congestion is level 6 in every
build (global 5–6). 270–300 MHz was therefore not tried.

**What worked** (all in 1dd1bac):
- *Free-running loops* (V1, V2): a loop that stalls on a blocking FIFO or m_axi read fans its stall out to every
  pipeline register and every URAM enable it drives. Reading with `read_nb` + a hold register and gating the state on
  `valid` removes that fan-out. Load split (V1) halved the near-critical set; `wa_sums`/`wa_gradient` (V2) took it to 34
  and cut 4.6 K LUT and 21 K FF.
- *Registering into URAM* (V1b, V4): a counter or DSP adder output passes through `pipe_reg` before the URAM ports.
  V1b removed the zero loop from the near list entirely.
- *Exp LUT copies 1024 → 256* (R1): every host's table is 242 entries; −32 RAMB36-equivalent, measured.

**What did not**:
- *Refresh as DATAFLOW* (V6, c243c6e, reverted in e5feed7): routed no better (WNS 0.000, 298 near, global 6) at
  +1.1 K LUT, +3.9 K FF; the new FIFO's control became the top two near-critical groups (82 endpoints, 7 levels).
- *Fold as DATAFLOW* (V7, never committed): the HLS front end (`clang -cc1`) spins at 100 % CPU and never finishes —
  twice, 13 h and 5.8 h. Patch kept at `.claude/2_ARTIFACTS/scratch_hcu/V7_fold_dataflow_frontend_hang.patch`.
- *Smaller m_axi adapters* (A1, C-synth only): C-synth does not size m_axi FIFOs (BRAM 184 → 184), so it cannot
  measure this; needs a link, and the production bundles are in `top.cpp`.

**What is left**:
- **Noise floor.** Two builds differing by two registers (V2 → V3) moved near-critical 34 → 136 and global congestion
  <5 → 6. Single builds within ~100 near endpoints or one congestion level are not separable; ranking further small
  fixes needs several seeds (or `place_design -directive` sweeps) per variant.
- **Why +0.1 ns is not reached.** After V5b no group dominates: 45 near endpoints in 13 groups, the largest
  `hpwl_CU` loop internal (14, 4 levels), then m_axi `dout_vld` → grad_URAM 6, FSM → pos_URAM 5, pos_URAM → fold 5.
  Timing congestion 6 is unchanged by every fix here: the URAM columns are full (256 = the floor at 1 M slots) and
  every pass writes or reads all 32 banks per cycle, so the wiring into the URAM columns is structural, not a single
  bad path.
- **Resource cuts for `top.cpp`'s owner** (outside this brief's files): the `chunks` adapter spends ~7.5 RAMB36 +
  1.0 K LUT to read one descriptor per chunk; `num_read_outstanding=1 max_read_burst_length=2` should drop its BRAM
  FIFO (needs a routed check). Offset table 1024 → 256 (~8 RAMB36) needs a packer-side guard first.
- **Build L's +16 K load cycles**: not measurable here (needs the card, booked). V1's load split removes the stall
  coupling that would explain them; confirm with the counters build on the card.
- Floor: URAM 256 (pos + grad at 1 M slots, 4 URAM288 per float bank) and DSP 826 (the float ops) are fixed.

## Builds (250 MHz, standalone kernel)
| run | change | WNS | failing | near<0.1 | cong. global/timing | LUT / FF / DSP / RAMB36 (+RAMB18) / URAM | dir |
|---|---|---|---|---|---|---|---|
| L (11-05, counters) | two-port records, COUNTERS=1 | −0.015 | 4 | 420 | 5 / 6 | 150,243 / 227,511 / 826 / 210 / 256 | `tpr_cu/counters` |
| **base** | 66a4d16 production | −0.013 | 4 | 370 | <5 / 6 | 144,639 / 219,423 / 826 / 202 (+9) / 256 | `hcu_base` |
| V1 | load split (`slot_passes.hpp`), 7a82382 | −0.012 | 2 | 187 | 5 / 6 | 145,575 / 220,648 / 826 / 206.5 eq. / 256 | `hcu_v1` |
| V2 | V1 + free-running `wa_sums`/`wa_gradient` | −0.019 | 3 | 34 | <5 / 6 | 140,032 / 198,544 / 826 / 202 (+9) / 256 | `hcu_v2` |
| V3 | V2 + zero loop row/enable registered = 6048a22 | −0.001 | 1 | 136 | 6 / 6 | 140,655 / 198,545 / 826 / 202 (+9) / 256 | `hcu_v3` |
| **V5b** | **1dd1bac** = V3 + LUT 256 (R1) + adder→URAM regs (V4) | **+0.008** | **0** | **45** | 5 / 6 | **140,775 / 198,928** / 826 / **138 (+73)** / 256 | `hcu_v5b` |
| V6b | c243c6e = V5 + refresh DATAFLOW (reverted) | 0.000 | 0 | 298 | 6 / 6 | 141,859 / 202,784 / 826 / 138 (+73) / 256 | `hcu_v6b` |

All under `/pub/scratch/msears/` on `build`. `hcu_v5`/`hcu_v6` (first launches) stalled when their Kerberos ticket expired;
`b` = relaunch under `krenew`.

## Variants
- **V1 (7a82382)**: load = DDR reader → FIFO → `read_nb` pos writer, + own grad zeroer (`slot_passes.hpp`). New worst
  group after it: the zero loop's init → grad_URAM (44 endpoints, 6 levels).
- **V1b (in 6048a22)**: zero loop's row/enable through `pipe_reg`. V3 routed: zero loop gone from the near list.
- **V2 (in 6048a22)**: `wa_sums`/`wa_gradient` per-net reads `read_nb` + hold register, valid-gated state, outputs and
  scatter; `pipe_reg` on the windows before the reduction tree (without it HLS compressed the pipeline 73 → 56 stages and
  chained shift + select + fadd into a 4.0 ns est. stage). C-synth `wa_sums` depth 57, `wa_gradient` 58, worst est.
  2.995 ns (base 2.876).
- **R1 (ed08f8b)**: `GRAD_LUT_MAX` 1024 → 256; non-synthesis builds abort if a caller passes more.
- **V4 (20ed31c)**: refresh/fold adder outputs through `pipe_reg` before the URAM write ports.
- **V6 (c243c6e, reverted e5feed7)**: refresh as DATAFLOW. Targeted V2's gmem3 `dout_vld` → pos_URAM (11 endpoints).
  Co-sim PASS; routed no better (table).
- **V7 (not committed)**: fold as DATAFLOW. Bit-exact 3/3 in g++; HLS front end never finishes.
- **A1 (reverted)**: `chunks`/`hpwl_total_fixed` adapters at 1 outstanding, burst 2. C-synth only, inconclusive.

Verification of every landed change: `make -C pl test`, `make -C host/sw_flat check-record-stream`, `check-top` all
bit-exact; C-synth at 2.5 ns every loop II=1; RTL co-sim (capacity 1536, hazard 4) PASS — `hcu_v1_cs`, `hcu_v12b_cs`,
`hcu_v4_cs`, `hcu_v6_cs`.

## Ranking (near-critical groups, start → end)
- Base (370): `wa_gradient` enables ~100, load 69, `wa_sums` enables ~39, grad_URAM → drain/fold read regs 30,
  refresh/fold → pos_URAM ~40.
- Build L (420): `wa_sums` `first`-predicated bbox read → stage enables 164, load 60, fold CE ~45, DSP → URAM ~40.
- V5b (45): `hpwl_CU` loop internal 14, m_axi `dout_vld` → grad_URAM 6, FSM → pos_URAM 5, pos_URAM → fold 5, drain → grad_URAM 3+2.

## Utilization notes
Base LUT: `wa_gradient` 53.7 K, `hpwl_CU` 35.9 K, `wa_sums` 32.6 K, 8 m_axi ~8.7 K, fold 3.4 K, refresh 1.2 K.
Base RAMB36: beat loop 80, m_axi ~42, `lut_BRAM` ~64 (now ~32 after R1), offsets 16.
m_axi per adapter (V2 routed): 512-bit read 7 RAMB36 + 1 RAMB18 (gmem0/1/2/6), gmem3 5, gmem8 (write) 8, gmem5 1, gmem9 0.

## Flow
- Scripts (untracked): `.claude/2_ARTIFACTS/scratch_hcu/` — `send.sh <run> <link|verify|cosim> [freq]` (`REV=`, `FILES=`;
  jobs run under `krenew -K 30` with a private ticket cache), `hcu_build.sh` (production link + `worst.txt`, `.util`,
  `.hier`, `near.csv`), `hcu_verify.sh` (C-synth 2.5 ns, + co-sim), `group_near.py`.
- Congestion: `Route 35-448` (global; absent = below 5) and `Route 35-581` (timing) in the impl `runme.log`.
- Build server tickets live 1 h and die with the ssh session: an unwrapped `nohup` job stalls silently.
