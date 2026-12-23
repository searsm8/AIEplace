# claude/cut-the-fat-423901 (#45)

**State (2026-12-22):** full_card_10's area measured. 15 SmartConnects that v++ added are the third-largest block (18.3 K
slices). Cut 1 (update_CU 23 -> 8 m_axi bundles, fd9d801) and cut 2 (density 4 -> 2 lanes, c8411bf) are committed; both pass their
C gates and RTL co-sim. full_card_11 (cuts 1-4, 200 MHz) placed: worst congestion level 5 (full_card_10: level 6), setup +0.040 ns
before routing. Routed from its checkpoint: one net short (platform bus awaddr[1]), setup and hold 0.000 ns, no failing path.
**Next:** full_card_12 (same settings, full build) routed every net at 200 MHz: setup +0.027, hold 0.000 ns (router estimate). Signoff timing and
the xclbin are not written: build02 ran out of memory at about 02:00 on 12-23 and the job crawls. Its route is not saved to disk yet.
**Waiting on Mark:** nothing.
**Card queue:** nothing.
**Evidence:** [[REPORT_45_cut_the_fat_20261222.md]]
