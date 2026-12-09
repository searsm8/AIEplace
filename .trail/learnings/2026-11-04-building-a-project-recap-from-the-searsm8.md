---
title: Building a project recap from the workflow files
author: Searsm8
date: 2026-11-04
branch: pl_algo
---

## Decided
- A month recap comes from: git log --since (dates + subjects), milestones.md (verified landmarks), summary.md (current state), and the Active Task header in tasks.md. That is enough; history.md and journal.md were not needed. Output: .claude/1_REVIEW/reports/REPORT_month_recap_20261104.md.
- Frame it as a per-module status table (golden / RTL co-sim / Vivado timing / card), plus the decisions waiting on Mark. Mark asked for orientation, not completeness.

## Tried and ruled out
- Reading tasks.md whole: 1,345 lines, mostly evidence. The headers (grep '^## #') plus the #45/#48 sections are enough.

## Watch out
- As of 2026-11-04 the resource budget (1,915/1,968 DSP, 37/30 ports, before force gather and the field solve) and the decisions pending with Mark are scattered across reports. No single file states them. Check the recap report before re-deriving them.
