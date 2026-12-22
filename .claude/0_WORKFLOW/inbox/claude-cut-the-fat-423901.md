# claude/cut-the-fat-423901 (#45)

**State (2026-12-22):** full_card_10's area measured. 15 SmartConnects that v++ added are the third-largest block (18.3 K
slices). Cut 1 (update_CU 23 -> 8 m_axi bundles, fd9d801) and cut 2 (density 4 -> 2 lanes, c8411bf) are committed; both pass their
C gates and RTL co-sim. full_card_11 (both cuts, 200 MHz) is building place-only on build02.
**Next:** read full_card_11's placement: no `axi_ic_axi_noc_kernel0_*` in `dr.bd.tcl`, congestion windows. Then a full route.
**Waiting on Mark:** nothing.
**Card queue:** nothing.
**Evidence:** [[REPORT_45_cut_the_fat_20261222.md]]
