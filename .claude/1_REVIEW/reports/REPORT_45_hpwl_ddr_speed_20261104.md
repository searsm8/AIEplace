# #45: DDR speed of `hpwl_gradient_CU`, and which DDR fix is worth building (2026-11-04)

**Answer.** One 512-bit port on this card carries **12.5–13.6 GB/s** whatever its burst length or number of
outstanding reads, and the NoC compiler will not even accept a request above **16,000 MB/s per port**. The
CU needs 16 GB/s per stream (64 B per cycle at 250 MHz), so no link setting can feed one stream at one beat per cycle.
- **Honest QoS relink (build K): measured −25 K cycles, 4.663 → 4.562 ms per axis on bigblue4 (−2.2 %).**
  The beat loop moved (starved 137 K → 112 K, 1.218 → 1.178 c/beat). Load and drain did not (1.176 / 1.348).
  All 8 NMUs sit on the same sites in J and K, so the gain is the request, not a new placement.
- **Records over two ports: up to −112 K cycles (−10 %, ~4.11 ms)**, but only if both ports sit on the
  **same** INI. Two ports on different INIs hold only ~16.4 GB/s together, which is about zero margin. Cost: +1 port.
- **Drain/load overlap: about −105 K cycles (−9 %, bigblue4 only).** No port, no DSP, but no gain on 1-chunk designs.

None uses a DSP. Recommendation and costs: see "Ranked" below.

## Basis
- Bandwidth kernel `pl/synth/ddr_bandwidth/` v2: 16 read and 6 write ports enabled by bit mask, 250 MHz, built
  in `/pub/scratch/msears/ddr_bw2` (xclbin md5 `7e86b9b6`). Card `0000:c1:00.1`, median of 9, every checksum and
  written beat correct, exit 0. Log: `.claude/2_ARTIFACTS/ddr_bandwidth_20261104/card_c1.log`.
- Build K = build J's `.xo` (CU + counters) relinked with `pl/synth/hpwl_gradient_CU/noc_qos.tcl` through
  `--advanced.param compiler.userPostSysLinkOverlayTcl`. Routed WNS −0.001 ns (J: −0.001). xclbin md5 `35d991c3`.
  Card c1, live asserts: **PASS 4/4, exit 0, 0 FAIL lines, bit-exact as J**. Logs and table:
  `.claude/2_ARTIFACTS/hpwl_cycles_K250/` (`live_summary.txt`).
- Port → INI: read from the link (`automation_summary.txt` for the kernel; `.local/dr.bd.tcl` for J).

## 1. Bandwidth kernel: what one port, two ports and the CU's mix get (GB/s, all ports together)
| case | 256 MB per port | 20 MB (bigblue4's array) |
|---|---:|---:|
| 1 read port, default (16-beat bursts) | 12.5–13.6 | 12.2–13.2 |
| 1 read, burst 64 | 12.6 | 12.2 |
| 1 read, burst 64 + 32 outstanding | 12.5 | 12.2 |
| 1 read, 64 outstanding | 13.4 | 13.0 |
| 1 write, default / burst 64 + 32 outstanding | 11.2 / 11.5 | 10.9 / 11.2 |
| 2 reads, **same INI** (r0 with r3, r6, r9, r12) | **19.7–21.2** | **19.2–20.5** |
| 2 reads, different INIs (r0 with r1, r2, r4, r5, r7, r8, r10, r11, r13) | 16.1–16.8 | 15.8–16.4 |
| 1 read + 1 write, different INIs | 21.4–22.3 | 20.8–21.7 |
| 1 read + 1 write, same INI (r0 + w2, r0 + w5) | 18.9–21.0 | 18.7–20.5 |
| records + pos + grad together (r0, r1, w0) | 25.1 | 24.5 |

- **Burst length and outstanding count do not raise the one-port rate.** Single-port rates split in two groups,
  12.5 and 13.4–13.6, by port, not by INI and not by shape (r0 and r3 are both on M00: 12.5 vs 13.6). The likely
  cause is the NMU's place in the NoC (inferred: this kernel's NMU sites and hop counts were not read; see §2b).
- **The NoC compiler caps a 512-bit NMU at 16,000 MB/s requested (read + write)** and books a 16,000 MB/s write as
  17,004 (`ERROR [VPL 75-886]`, `.claude/2_ARTIFACTS/ddr_bandwidth_20261104/K_link_16000_failed.log`). So the
  documented 16 GB/s lane is a hard ceiling per port, and the measured 78–85 % of it is what one port gets.
- **Why 1 → 2 reads gained only 3 GB/s on 2026-11-02:** that case paired r0 (M00) with r1 (M01), two *different*
  INIs. Ports on the same INI do better together. Why is not known; different INIs presumably meet in the DDR
  NoC or at the controller. About 10 % of the different-INI runs reached 24.7–25.0 GB/s, so the limit is
  intermittent, not a fixed path.
- **Rates move between builds.** The same cases on the 2026-11-02 build: 1R 13.6 (now 12.5 on the same port
  name), 4R 33.7 (now 27.9), 5W 24.0 (now 31.0). A new link can move a port's rate by ±15 %.
- Records + pos + grad at 25.1 GB/s is irrelevant to today's CU, which runs load, beat loop and drain one after
  another. It matters only once drain and load overlap (#2 below).

## 2. Build K: the CU with honest NoC requests, bigblue4, per axis (median of 5)
J's link asked for 459 MB/s read on `records` (S02, M02_INI, shared with `grad` on S05) and 599 MB/s on `pos`
(S03, M01_INI). K asks records 15,000 read, pos 15,000 read, grad 14,000 write: the largest that place, given the cap.

| | J (2026-11-02) | K (2026-11-04) | change |
|---|---:|---:|---:|
| total cycles, axis 0 | 1,165,812 | 1,140,380 | −25,432 (−2.2 %) |
| ms at 250 MHz / host timer | 4.663 / 4.748 | 4.562 / 4.654 | |
| load, c/beat | 1.176 | 1.176 | 0 |
| beat loop, c/beat | 1.218 | **1.178** | −3.3 % |
| beat-loop starved, DDR→A | 137,003 | **111,567** | −18.6 % |
| drain, c/beat | 1.347 | 1.348 | 0 |
| blocked, all three streams | 0 | 0 | |

mms/adaptec1 123,314 → 120,575 (−2.2 %); mgc_fft_a 14,392 → 14,183. **Falsifier result:** the beat loop
moved, load and drain did not. The beat loop now reads at 64 B / 1.178 cycles = 13.6 GB/s, the top of the
one-port range above; J's 13.1 sat inside it.

**It is the request, not placement.** Vivado on both routed checkpoints: all 8 kernel NMUs sit on identical
sites in J and K (records S02 at `NOC_NMU512_X0Y1`, pos S03 at `X1Y2`, grad S05 at `X0Y0`). So the 459 MB/s
best-effort request did cost records ~0.5 GB/s. The NoC route and its arbitration weight follow the request;
which of the two matters was not separated. Load (pos, 15,000 requested) and drain (grad, 14,000) gained nothing,
so a stream that already reaches its one-port rate gets nothing more from QoS.

## 2b. Where one port's speed is lost (added 2026-11-05)
Read from the platform XSA (`platform_top.hwh`) and K's routed NoC solution (`get_noc_logical_paths` /
`get_noc_net_routes`; dump `K_noc_paths_routes.log`, both in `.claude/2_ARTIFACTS/ddr_bandwidth_20261104/`):
- **DDR: 4 controllers, not 3.** DDR4-3200, 64 data bits + ECC each (25.6 GB/s peak each, **102.4 GB/s total**),
  **interleaved every 4 KB**. So one sequential stream already rotates over all four, ~3.4 GB/s per controller at
  13.6 GB/s. [[REPORT_45_ddr_bandwidth_20261102.md]]'s "76.8 GB/s of 3 channels" is wrong; its rates stand.
- **NoC clock 1000 MHz** (`PMC_CRP_NOC_REF_CTRL_ACT_FREQMHZ`): a link is the full 16 GB/s. Not the cause.
- **Kernel INI → controller port:** M00_INI → MC port 1, M01_INI → port 2, M02_INI → port 3, each the same port
  on all 4 controllers; port 0 carries the host. The platform reserves 17,280 MB/s per kernel INI. So "same INI"
  means the same controller port; "different INIs" means the controller arbitrates between its ports.
- **pos has its full request and still gets 13.6 GB/s.** The compiler grants pos 3,750 MB/s to each controller
  (= its 15,000), over 8-12 switch hops, and pos runs alone during load. Records is granted only **2,026 per
  controller (8.1 GB/s)**, because its links also carry grad's 14,000 MB/s write request (granted ~10.8). On the card
  records still gets 13.6 GB/s, because grad is idle during the beat loop. So the compiler's static grant does
  not set the ceiling either.

**What is left:** the ceiling sits between the port and the DDR, below the link rate, below the controllers'
capacity, and below the compiler's grant, with nothing else running. Bursts and outstanding reads in the HLS
adapter do not move it. The best remaining explanation is a limit on reads in flight inside the NoC entry point
(NMU) or at the controller port, so that rate = bytes in flight / round-trip time. That would also explain why
the rate differs by port: routes run 6 to 13 hops. **This is inferred, not measured.** Checking it means
correlating each bandwidth-kernel port's rate with its hop count. Neither this nor the NMU's documented read
limits has been done.

## 3. Ranked (bigblue4 one axis from K's 1,140 K cycles; estimates from the measured rates above, none built)
| # | fix | saves | to | ports | DSP | other cost |
|---|---|---:|---:|---:|---:|---|
| 1 | **QoS overlay in the link** (build K) | 25 K, 2.2 %, **measured** | 4.56 ms | 0 | 0 | one Tcl file + one v++ flag; helps only where a port is under its one-port rate (the beat loop here) |
| 2 | **Overlap drain(k) with load(k+1)** | ~105 K, ~9 % | ~4.14 ms | 0 | 0 | drain writes zeros back so load stops zeroing `grad`; dataflow rework. bigblue4 and other multi-chunk designs only |
| 3 | **Records over 2 ports, same INI** | up to ~112 K, ~10 % | ~4.11 ms | **+1** | 0 | beat merge (even/odd 4 KB blocks), INI pinned in the overlay (untested); host unchanged if both ports read one buffer |
| – | longer bursts / more outstanding | 0 | | 0 | 0 | measured: no gain |

**Recommendation.** Take #1 into the normal link: it is free and measured. Build #2 next: it needs no port and
no DSP, which matters with 3 CUs at 37 of 30 ports and ~53 DSP free; it helps only designs with more than one
chunk. Leave #3 until the port plan frees a port. Every DSP-free saving above stacks: 1 + 2 + 3 ≈ 924 K cycles
≈ **3.70 ms**, just under the old 3.78 ms "no-stall" floor, because #2 runs load and drain beats concurrently.

How #2 and #3 were estimated:
- #2: per chunk, load ~54.5 K beats and drain ~50.9 K. Overlapped at the measured 1R + 1W rate (~10.9 GB/s each,
  1.47 c/beat): ~80 K cycles per boundary instead of ~133 K sequential. Two boundaries in 3 chunks: ~105 K.
- #3: a same-INI pair carries 19.2–21.2 GB/s against 16 needed, so the beat loop can reach 1 c/beat: K's 112 K
  starved cycles go. On different INIs (16.4 at 20 MB) the gain is about zero.

## Not known
- Whether K's gain comes from the NoC route or from the arbitration weight (both follow the request).
- Why one port stops at 12.5-13.6 GB/s (§2b: probably reads in flight vs route length, not shown).
- Why two ports on one INI (one controller port) beat two on different INIs (controller port arbitration, not shown).
- The 34.4 GB/s of r13 + r14 + w5 (long bursts, three different INIs) vs 25.1 for r0 + r1 + w0. r13 + r14 alone is
  16.75, so burst shape does not explain it. Not followed up: today's CU never runs these three streams together.

Links: [[REPORT_45_hpwl_gradient_cycles_20261102.md]], [[REPORT_45_ddr_bandwidth_20261102.md]],
[[PLAN_45_update_ports_20261102.md]]

Meow.
