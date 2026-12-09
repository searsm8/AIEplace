# inbox: claude/aie-vs-pl-grad-1567b6 (#45, AIE vs PL WA gradient), 2026-12-09

- **State:**
  - **The AIE gradient is I/O-bound, not compute-bound.** Model: `make -C host/sw_flat aie-pump-sim`, the pump plus
    112 tiles, cycle-stepped on the real record stream, tile cost fitted to aiesim. On bigblue4, axis 0: tiles are
    46 % busy, compute x2 moves the beat loop +0.6 %, and 56 tiles do as well as 112. The answers leave one tile at a
    time through each PLIO's pktmerge.
  - At aiesim's tile I/O rate (2 AIE cycles a word) the model explains 45 % of the card's time: 6.99 vs 15.7 ms on
    bigblue4, 0.80 vs 2.06 on adaptec1, 0.17 vs 0.41 on fft_a. A tile I/O rate of 5.4 cycles a word reproduces
    bigblue4 (15.85 ms, +1 %); adaptec1 lands at -15 % and fft_a at -34 %, where the rest fits a fixed per-launch
    cost (the exp LUT sent to every tile every call; the LUT never changes).
  - **Cause of the card's 2.7x slower I/O path: unknown.** It is the open finding.
  - Best case: 8 PLIO pairs (same 112 tiles), receiver not blocking (rows depth 64), two records ports, I/O at aiesim's
    rate or better. That gives 4.3-4.5 ms on bigblue4, **parity with the PL's 4.26 ms, never better**: both share the
    16-lane URAM gather and scatter. With 4 PLIO pairs the ceiling is 5.0 ms.
  - PL budget: fully explained by build L's counters (beat loop 1.002 c/beat).
  - Merge of `claude/aie-hpwl-grad-38318e` done on this branch. The semantic fixes are in `05bfa34`. All gates pass:
    `make -C pl test`, `check-aie-gradient`, `check-record-stream`, `test-regress`.
- **Next:** the card queue below (items 1-3 explain the 2.7x). Then aiesim with 28 tiles per PLIO at
  `--pl-freq=250` on the build server, which was unreachable 12-09.
- **Waiting on Mark:**
  - **Which gradient goes into `placer_pl`.** Recommendation: PL R24n36, with the AIE gradient kept as the swap if
    the top does not fit.
  - Whether the thesis carries "the WA gradient is boundary-bound on the VC1902" as a characterization result.
  - Merging this branch into `pl_algo` (it carries the AIE branch's merge).
- **Card queue** (details in the report):
  1. `xbutil examine -d 0000:c1:00.1 -r aie` with `/pub/scratch/msears/aie_card_1/build/combined_card/combined_card.xclbin`
     loaded, to read the AIE clock (plus `xclbinutil --info` on the build server).
  2. Pass-through tile build (no math, right answer lengths), then `make -C host/sw_flat card-aie-gradient
     XCLBIN=<it>`; read the `[info] card: ... ms a launch` line. Needs a build first.
  3. Pump counters build (serializer blocked cycles, answer beats per active cycle, release stalls, per PLIO).
     Needs a build first.
  4. Power: add a `[bench]` loop to `aie_gradient_check` first, then sample as `pl/card/run.sh` does, for this
     xclbin and build L's.
- **Evidence:** [[REPORT_45_aie_vs_pl_gradient_20261209.md]]; logs in `.claude/2_ARTIFACTS/aie_vs_pl_grad_20261209/`.
