---
title: "Merging pl_algo into main: divergence check"
author: Searsm8
date: 2026-11-05
branch: pl_algo
touches:
  - CLAUDE.md
---

## Decided
Nothing yet (2026-11-05): recommended merging pl_algo into main via a PR with a real merge commit, not a squash, because tasks.md, memory and learnings cite pl_algo hashes. Mark has not answered.

## Tried and ruled out
Merge conflicts with main: none. origin/main's only commit not in pl_algo is 04baa5c (PR #15 merge), which changes no files; both parents are already in pl_algo.

## Watch out
- The diff looks huge (about 4,950 files, -1.3M lines) mostly because #43 removed third_party/Limbo (lemon HTML docs). It is not a code rewrite.
- Local pl_algo was 24 commits ahead of origin/pl_algo, so push before opening the PR.
- origin/geert (Geert's AIE FFT work, vck5000/{host,aie}/src/v2) branches off main at a006500. It overlaps pl_algo in only .gitignore and vck5000/aie/Makefile, but plan #45 deletes vck5000/, so tell Geert before main moves.
- After the merge, CLAUDE.md's 'git branch pl_algo' line needs updating if work moves to main.
