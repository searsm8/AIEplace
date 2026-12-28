---
title: "iteration animation: timing facts, palette, and worktree traps"
author: Msears
date: 2026-12-24
---

## Decided
- Iteration animation (pl/synth/full_card/animation): every number lives in iteration_timing.json; storyboards.py draws concepts A (timeline), B (chip map), C (dial). Mark has not picked yet.
- Kernel colours #2370cd update, #f2a600 gradient, #00b894 density, #a02c6b field pass the dataviz validator for all pairs.
- Card run 20261224_195047: gather x and y are timed separately; gradient x+y and COMBINE x+y are one timed block each.

## Tried and ruled out
- The Okabe-Ito four (blue, orange, green, pink): green and pink only reach the CVD warning band.
- sw_only bigblue4 dump at iteration 20 for the picture: iteration 40 (overflow 0.858) is closer to the card's 0.869.

## Watch out
- The 3.6 ms host schedule is two pieces (before the gathers, after COMBINE) with only the total recorded. Probably mostly the schedule_trace.csv append on NFS: inferred, not measured.
- The 0.3 ms residual is kernel-argument writes and scalar reads, about 0.38 ms an iteration on the longest path.
- In a worktree made by the Windows app, git works from Windows only: .git holds a //wsl.localhost path.
- SendUserFile refuses UNC paths: copy the file to C: first. A find over the whole repo takes over 2 minutes.
- No ffmpeg in WSL or on the Windows PATH, so no MP4 without an install.
