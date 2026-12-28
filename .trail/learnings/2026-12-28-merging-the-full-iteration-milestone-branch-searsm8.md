---
title: "Merging the full-iteration milestone: branch map and conflicts"
author: Searsm8
date: 2026-12-28
branch: pl_algo
touches:
  - ".manuscript/density_math"
  - aie/wa_group/Makefile
  - aie/wa_group/env.sh
  - aie/wa_group/remote_aiesim.sh
  - aie/wa_group/src/graph.cpp
  - aie/wa_group/src/wa_group_format.hpp
  - aie/wa_group/src/wa_group_kernel.cpp
  - aie/wa_group/src/wa_group_kernel.h
  - aie/wa_group/src/wa_group_model.hpp
  - aie/wa_group/test/compare_streams.py
---

## Decided
Nothing merged or pushed yet (2026-12-28); proposed to Mark, awaiting an answer. Proposed order: push backups of the local-only branches; merge claude/full-card-host-907182 into pl_algo; then claude/aie-vs-pl-grad-1567b6; then claude/iteration-animation-5b5f29; run the gates; tag; push pl_algo. The PR to main stays on hold until Mark has talked to Geert; use a merge commit, not a squash.

## Tried and ruled out
Dry runs with git merge-tree (no refs or files changed):
- full-card-host into pl_algo: conflicts in summary.md, tasks.md, host/sw_flat/test/efield_card.cpp.
- aie-vs-pl-grad against full-card-host: conflicts in host/sw_flat/Makefile, pl/test/Makefile, efield_card.cpp.
- iteration-animation, u55c-migration-plan, update-margin against full-card-host: clean.
- pl_algo or full-card-host into origin/main: clean.
- origin/geert against full-card-host: conflicts in .gitignore, vck5000/Makefile, vck5000/common.mk, vck5000/pl/Makefile.

## Watch out
- full-card-host already contains density-squeeze, cut-the-fat, aie-field-math and placer-pl. It does NOT contain aie/wa_group: build_combined.sh fetches it at WA_REV from the aie-hpwl-grad line, which aie-vs-pl-grad contains.
- The untracked aie/wa_group/ in the main checkout differs from the branch version and would block that merge; move it aside first.
- Windows git lists 23 tracked files as modified there; WSL git shows no diff.
- An empty .git/refs/remotes/origin/HEAD.lock (2026-11-30) makes git fetch report an error.
