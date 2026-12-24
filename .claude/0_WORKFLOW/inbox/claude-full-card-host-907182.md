# claude/full-card-host-907182 (#45)

**State (2026-12-24):** full_card_12 runs on the card and matches sw_flat: each kernel alone (31 launches), the loop on fft_a (2 chunks) for
1 and 10 iterations and adaptec1 for 10. Bit-exact but for the field and gradient, which are within their bounds. No kernel change needed.
**Measured:** bigblue4, grid 1024, 200 MHz: 97.4 ms an iteration (estimate 60.7-68.6). STEP 13.0, gradient 34.4 beside deposit 15.5 + field 2.8,
gathers 27.5, COMBINE 18.6, host schedule 3.6. STEP, gathers and COMBINE are 1.7-2.7x their estimates.
**Validity:** bigblue4's 29-iteration trace matches sw_flat as closely as sw_flat matches itself (HPWL 1.3e-5 at the end). No finished placement yet: overflow 0.869.
**Cause:** STEP's next_probe writes and COMBINE's next_grad reads do not burst, with 4 requests in flight (~7.8 cycles a beat); the gathers doubled with the 4 -> 2 lane cut.
**Milestone candidate:** 2026-12-24, first run of the whole routed design on a VCK5000, bit-exact loop vs sw_flat.
**Done, not timed on the card:** the gathers start right after the field (host only, est. ~81 ms); offline gates pass, bit-exact.
**Next:** time it on the card; burst those two streams in update_CU (est. ~69 ms with both; new link).
**Card queue:** `run_card.sh` with the earlier gathers (bigblue4 timing, gradient alone, bigblue4 1 iteration vs sw_flat, adaptec1 to convergence). Staged and READY.
On vck: `cd ~/full_card_host && bash pl/synth/full_card/run_card.sh`. Book 1 hour; it repeats the short steps first (about 1.5 min).
**Evidence:** [[REPORT_45_full_card_host_20261223.md]], logs `~/full_card_host/card_runs/20261224_195047/`
