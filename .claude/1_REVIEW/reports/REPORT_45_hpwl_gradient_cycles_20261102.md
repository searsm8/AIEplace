# #45: where `hpwl_gradient_CU` spends its time on the card (2026-11-02)

**Answer.** bigblue4 takes **4.67 ms per axis** (1.166 M cycles at 250 MHz, 4.75 ms on the host timer; live asserts PASS 4/4).
81 % of that is the work itself: 945 K beats at one beat per cycle. The other 19 % (220 K cycles) is
memory: the beat loop waits 137 K cycles for DDR, drain and load lose 82 K. The compute pipeline never
stalls anything (0 blocked cycles on all three streams). **Removing every stall gets 3.78 ms at best.**
Going below that needs fewer beats or a faster clock, not better memory.

Build J = build I's CU + counters, 250 MHz, `-DPL_HPWL_COUNTERS`, card `0000:c1:00.1`. Live logs
`.claude/2_ARTIFACTS/hpwl_cycles_J250/live/`, table `live_summary.txt`; the first run's logs sit beside them.

## Correction to the brief
The brief said build I had no timings and quoted ~7.6 ms per axis / ~15 ms both axes. Build I's logs
on `build` already read 4.9 / 4.8 ms for bigblue4, and J agrees. The 7.6-8.4 ms figures are from older
builds. **Both axes are 9.3 ms**, not 15. This CU no longer includes the borrowed exchange (#47 D);
that time now belongs to `iteration_update_CU`, so 9.3 ms is not comparable with a whole XPlace iteration.

## Cycles per stage (live run, median of 5, axis 0; bigblue4 axis 1 is 1,166,709 = 4.667 ms)
| stage | bigblue4 (3 chunks) | c/beat | mms/adaptec1 | c/beat | mgc_fft_a | c/beat | synthetic (16 chunks) | c/beat |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| offset table + exp LUT | 445 | | 430 | | 397 | | 410 | |
| load | 192,411 | 1.176 | 16,922 | 1.189 | 2,809 | 1.299 | 4,810 | 4.437 |
| refresh macro pins | 0 | | 1,621 | 1.347 | 0 | | 1,661 | 3.542 |
| group ends | 321 | | 32 | | 107 | | 812 | |
| **beat loop** | **766,791** | **1.218** | 83,714 | 1.221 | 8,260 | 1.239 | 3,538 | 4.237 |
| fold macro pins | 0 | | 1,490 | 1.239 | 0 | | 2,690 | 5.736 |
| drain | 205,683 | 1.347 | 19,122 | 1.346 | 2,703 | 1.411 | 1,364 | 1.314 |
| finish | 74 | | 72 | | 72 | | 72 | |
| **total** | **1,165,812** | | 123,314 | | 14,392 | | 15,421 | |
| ms at 250 MHz / host timer | 4.663 / 4.748 | | 0.493 / 0.536 | | 0.058 / 0.092 | | 0.062 / 0.140 | |
| beat-loop starved, DDR→A | 137,003 | | 15,027 | | 1,485 | | 1,095 | |
| blocked, all three streams | 0 | | 0 | | 0 | | 0 | |

Beat counts are the packer's, and the probes forwarded exactly those. Run-to-run spread is ±0.2 % on
bigblue4. Host overhead is a fixed ~0.04-0.08 ms: the "1 ms unexplained" in the build I timer was
stalls, not XRT.

Synthetic's 4+ c/beat is short transfers paying latency per chunk (16 chunks, ~70 beats each). Real
designs do not behave this way, so it should not drive any decision.

## Basis
- **Live on the card (2026-11-02, 23:19, fixed checker, build J xclbin md5 `5727c753`): PASS 4/4, exit 0, 0 FAIL
  lines.** Every one of the 10 runs per design passes in code: marks in order, stages sum to the total,
  each stage ≥ its beats, probes forward the exact beats and agree with the stamps within 256 cycles.
- The first card run used the checker before its stamp fix and exited 1 on that defect alone. Its logs,
  corrected by `correct_card_logs.py`, agree with the live table within 0.2 % on bigblue4.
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
2. **Read supply into the beat loop:** 137 K cycles (12 %). Evidence: starved is the same at all three
   probes (137.0 K / 137.1 K / 137.3 K) and blocked is 0, so stalls enter at DDR and pass straight through.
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
  [[REPORT_45_ddr_bandwidth_20261102.md]] has since run on the card: one read port matches the 13.1-13.6 GB/s
  here, and going from 1 to 2 reads gains only ~3 GB/s. So #4 below is unlikely to reach its full ceiling.

## Next actions, ranked (bigblue4, one axis; estimates, none built)
| # | action | saves | to | cost / risk |
|---|---|---:|---:|---|
| 1 | Done: `ddr_bandwidth` ran on the card | 0 | | 1 -> 2 reads gains ~3 GB/s, enough to matter for #4 only partly |
| 2 | Overlap chunk k's drain with chunk k+1's load | ~128 K, 11 % | 4.2 ms | pos and grad are separate memories, but load zeroes grad, so it needs an interlock. No gain on 1-chunk designs (fft_a, adaptec1) |
| 3 | Honest NoC bandwidth requests | ≤ 137 K + 82 K, ≤ 19 % | ≥ 3.8 ms | a relink, no RTL change; may gain nothing |
| 4 | Split `records` over two ports | ≤ 137 K, 12 % | 4.1 ms | one extra port and a beat merge; ceiling is real only if #1 shows a per-port limit |
| 5 | Raise the clock | proportional, beat count only | | 250 MHz already has WNS 0.000; DDR stalls grow with it |
| 6 | More lanes | up to ~half of beat loop | | not affordable: 3 CUs already use 1,923 of 1,968 DSP, and needs #4 |

2 and 3-4 stack only partly. All together roughly 3.3-3.5 ms.

## Status
**hw_emu with the fixed checker: PASS** (synthetic, 16 chunks). **Card with live asserts: PASS 4/4.** Nothing open
on this measurement; the actions above await Mark. Build J: `/pub/scratch/msears/expJ/pl/build/run/`.

Links: [[REPORT_41_ddr_bundles_20261001.md]], [[REPORT_41_next_steps_20261002.md]], [[REPORT_47_pass_removal_20261029.md]]
Sources: [PG313 raw bandwidth](https://docs.amd.com/r/en-US/pg313-network-on-chip/Physical-Link-Raw-Bandwidth),
[PG313 read and write](https://docs.amd.com/r/en-US/pg313-network-on-chip/Read-and-Write-Bandwidth),
[Demystifying FPGA Hard NoC Performance](https://ar5iv.labs.arxiv.org/html/2503.10861).
