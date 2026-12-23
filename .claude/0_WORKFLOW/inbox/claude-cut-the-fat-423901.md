# claude/cut-the-fat-423901 (#45)

**State (2026-12-23):** the full design is routed. full_card_12: 834,438 of 834,438 nets, 200 MHz, setup +0.005 ns, hold 0.000 ns, no
failing endpoint (signoff), xclbin written. Four cuts did it: update_CU 23 -> 8 memory ports (removes 15 SmartConnects), density
4 -> 2 lanes, 250 -> 200 MHz, update_CU scheduled for 250 not 400 MHz. Results stay bit-exact against the C gates and RTL co-sim.
**Next:** a host program for full_card, then the card run. Speed list, in order: report section 6.
**Waiting on Mark:** nothing.
**Card queue:** full_card_12 smoke run, once a host exists. xclbin on build02:
`/pub/scratch/msears/full_card_12/build/full_card.xclbin` (sha256 `186791292d2ae397bdea8fd9807b810cc735f7df27d2b4e98bd6f82b7c494e9e`).
Want: every kernel finishes and matches the golden, then ms per phase. Its field mover is built from this branch, not the card-tested run 8.
**Evidence:** [[REPORT_45_cut_the_fat_20261222.md]]
