# #45: where `hpwl_gradient_CU` spends its time on the card (2026-11-02)

**Answer.** bigblue4 takes **4.67 ms per axis** (1.168 M cycles at 250 MHz, 4.75 ms on the host timer).
81 % of that is the work itself: 945 K beats at one beat per cycle. The other 19 % (222 K cycles) is
memory: the beat loop waits 139 K cycles for DDR, drain and load lose 83 K. The compute pipeline never
stalls anything (0 blocked cycles on all three streams). **Removing every stall gets 3.78 ms at best.**
Going below that needs fewer beats or a faster clock, not better memory.

Build J = build I's CU + counters, 250 MHz, `-DPL_HPWL_COUNTERS`, card `0000:c1:00.1`. Raw logs,
corrected table and script: `.claude/2_ARTIFACTS/hpwl_cycles_J250/`.

## Correction to the brief
The brief said build I had no timings and quoted ~7.6 ms per axis / ~15 ms both axes. Build I's logs
on `build` already read 4.9 / 4.8 ms for bigblue4, and J agrees. The 7.6-8.4 ms figures are from older
builds. **Both axes are 9.3 ms**, not 15. This CU no longer includes the borrowed exchange (#47 D);
that time now belongs to `iteration_update_CU`, so 9.3 ms is not comparable with a whole XPlace iteration.

## Cycles per stage (median of 5 runs, axis 0; axis 1 is within 0.3 %)
| stage | bigblue4 (3 chunks) | c/beat | mms/adaptec1 | c/beat | mgc_fft_a | c/beat | synthetic (16 chunks) | c/beat |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| offset table + exp LUT | 445 | | 430 | | 397 | | 410 | |
| load | 192,302 | 1.176 | 16,841 | 1.183 | 2,751 | 1.272 | 4,690 | 4.327 |
| refresh macro pins | 0 | | 1,702 | 1.415 | 0 | | 1,720 | 3.667 |
| group ends | 321 | | 32 | | 107 | | 812 | |
| **beat loop** | **769,018** | **1.222** | 84,306 | 1.229 | 8,319 | 1.248 | 3,477 | 4.164 |
| fold macro pins | 0 | | 1,528 | 1.270 | 0 | | 2,879 | 6.139 |
| drain | 205,742 | 1.348 | 19,130 | 1.347 | 2,768 | 1.445 | 1,364 | 1.314 |
| finish | 74 | | 72 | | 72 | | 72 | |
| **total** | **1,167,872** | | 124,058 | | 14,415 | | 15,531 | |
| ms at 250 MHz / host timer | 4.671 / 4.753 | | 0.496 / 0.538 | | 0.058 / 0.094 | | 0.062 / 0.132 | |
| beat-loop starved, DDR→A | 139,256 | | 15,628 | | 1,552 | | 1,162 | |
| blocked, all three streams | 0 | | 0 | | 0 | | 0 | |

Beat counts are the packer's, and the probes forwarded exactly those. Run-to-run spread is ±0.2 % on
bigblue4. Host overhead is a fixed ~0.04-0.08 ms: the "1 ms unexplained" in the build I timer was
stalls, not XRT.

Synthetic's 4+ c/beat is short transfers paying latency per chunk (16 chunks, ~70 beats each). Real
designs do not behave this way, so it should not drive any decision.

## Basis, and what was not asserted on the card
- **The card ran the checker before its stamp fix, so the run reports exit 1.** All its FAIL lines are
  that one defect: `MARK_BEAT_LOOP` carries a constant, HLS schedules it early, so the beat loop read 5
  cycles and its time landed in the next span. The kernel is unchanged and the data is intact:
  `correct_card_logs.py` moves the time back using the probes, which count it independently, and asserts
  stages sum to the total, probes forward the exact beats, and stage ≥ beats on all 10 runs per design.
  That is a replay of the logs, not the fixed binary on the card. **A rerun takes minutes but needs vck,
  which is closed.** On multi-chunk designs the replay assumes the time moves per stage in aggregate.
- **Bit-exact on the card, all 4 designs:** 0 slots differ from the g++ CU, HPWL equal, 0 differ from
  sw_flat on fft_a, mms/adaptec1, bigblue4.
- **Earlier gates:** tier 1 5/5, `check-record-stream` 6/6, sw_emu 3/3, C-synth all loops II=1 (est.
  347.7 MHz at 2.5 ns). **hw_emu with the fixed checker:** see Status.
- Beat-loop time ends when the last beat enters stage C; stage C's ~60-cycle tail is in the next span.

## Cost of the counters
Absent unless `COUNTERS=1`; the normal build is untouched. J routed at 250 MHz: **WNS −0.001 ns** (build I
0.000), hold +0.010, near-critical endpoints (<0.1 ns) **531** vs build I's 247. Worst path is a
`grad_URAM` input, not the counters. So J technically misses by 1 ps; it ran bit-exact, and its cycles match
build I's timer. Routed kernel area: 147.9 K LUT, 224.2 K FF, 187 BRAM, 256 URAM. Against I at C-synth:
DSP 826 = 826, URAM 64 = 64, BRAM 218 → 221. I have no routed area report for I, so the routed delta is unknown.

## The limiting factor
1. **Beat count at one beat per cycle** is 81 % of the time. Beat loop 629 K (54 %), load 164 K, drain 153 K.
2. **Read supply into the beat loop:** 139 K cycles (12 %). Evidence: starved is the same at all three
   probes (139.3 K / 139.3 K / 139.6 K) and blocked is 0, so stalls enter at DDR and pass straight through.
3. **Load and drain overhead:** 29 K + 53 K (7 %).

**What this does not show:** why reads run at 1/1.22 of a beat per cycle. The port, the NoC, the DDR
controllers and the requested QoS all sit behind that one number. See below.

## NoC: is one port limited to ~16 GB/s?
- **Documented:** one NoC lane carries 16.0 GB/s read raw; write 15.06 GB/s at 256-byte and 12.8 GB/s
  at 64-byte transfers at this speed grade (PG313). "Typically 16,000 MB/s". PG313 and the sources I could reach
  do not state outright that one NMU equals one lane, and **AM011 was not reachable**, so that mapping
  stays an inference. A published Versal study also quotes about 16 GB/s as the link ceiling.
- **Measured here, one port running, 250 MHz:** records read **13.1 GB/s**, pos read **13.6 GB/s**,
  grad write **11.9 GB/s**.
- **Consequence:** the 64-byte port at 250 MHz needs exactly 16 GB/s, so there is no spare margin in the
  docs, and we sustain 75-85 % of it. A clock above 250 MHz will not raise DDR-limited stages without a
  second port.
- **Open:** v++ was asked for only ~459 MB/s on `records`, best-effort, and shares M02_INI with `grad`.
  PG313 warns against under-constraining. Whether a truthful request closes the gap is untested.
  `pl/synth/ddr_bandwidth/` (untracked, built 11-02 by another session) measures port shape directly.
  It has not run, as far as I can find.

## Next actions, ranked (bigblue4, one axis; estimates, none built)
| # | action | saves | to | cost / risk |
|---|---|---:|---:|---|
| 1 | Run `ddr_bandwidth` on the card, one port and two | 0 | | minutes on vck; decides #3 and #4, so do it first |
| 2 | Overlap chunk k's drain with chunk k+1's load | ~128 K, 11 % | 4.2 ms | pos and grad are separate memories, but load zeroes grad, so it needs an interlock. No gain on 1-chunk designs (fft_a, adaptec1) |
| 3 | Honest NoC bandwidth requests | ≤ 139 K + 82 K, ≤ 19 % | ≥ 3.8 ms | a relink, no RTL change; may gain nothing |
| 4 | Split `records` over two ports | ≤ 139 K, 12 % | 4.1 ms | one extra port and a beat merge; ceiling is real only if #1 shows a per-port limit |
| 5 | Raise the clock | proportional, beat count only | | 250 MHz already has WNS 0.000; DDR stalls grow with it |
| 6 | More lanes | up to ~half of beat loop | | not affordable: 3 CUs already use 1,923 of 1,968 DSP, and needs #4 |

2 and 3-4 stack only partly. All together roughly 3.3-3.5 ms.

## Status
**hw_emu with the fixed checker: PASS** (synthetic, 16 chunks; live asserts, 0 slots differ, HPWL equal;
15,342 cycles, close to the card's 15,531). The stamp reads ~8 cycles per chunk above the probe sum, so the
replay's beat loop is low by that (bigblue4: 24 cycles, negligible). Rerun the card when vck reopens, one command, to replace the replay with a live assert:
`COUNTERS=1 XRT_DEVICE_BDF=0000:c1:00.1 TARGET=hw XCLBIN=... bash host/sw_flat/test/hpwl_gradient_xrt.sh`
after rebuilding the host on vck. Build J: `/pub/scratch/msears/expJ/pl/build/run/`.

Links: [[REPORT_41_ddr_bundles_20261001.md]], [[REPORT_41_next_steps_20261002.md]], [[REPORT_47_pass_removal_20261029.md]]
Sources: [PG313 raw bandwidth](https://docs.amd.com/r/en-US/pg313-network-on-chip/Physical-Link-Raw-Bandwidth),
[PG313 read and write](https://docs.amd.com/r/en-US/pg313-network-on-chip/Read-and-Write-Bandwidth),
[Demystifying FPGA Hard NoC Performance](https://ar5iv.labs.arxiv.org/html/2503.10861).
