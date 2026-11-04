---
title: Vivado OOC synth of a committed CU on the build server
author: Searsm8
date: 2026-11-04
branch: pl_algo
---

## Decided
- To run Vivado OOC synthesis of a committed CU on the build server without touching the server's own `~/AIEplace` checkout (it sits at another commit), ship the exact commit: `git archive <sha> pl/src <top.cpp> | ssh build 'tar -x -C /pub/scratch/msears/<run>/src'`, scp the tcl next to the top, and have the tcl find its sources from `[file dirname [file normalize [info script]]]` so it runs from any scratch folder.
- Launch with nohup from a script file on the server (writes impl.log and impl.done), so a dropped tunnel does not kill the run.

## Tried and ruled out
- Inline `$(...)` or `\$VAR` inside a PowerShell `wsl -e bash -c "..."` call: PowerShell expands them itself (backslash is not its escape). Use PowerShell single quotes, or put the commands in a .sh file and run `wsl -e bash /tmp/file.sh`.

## Watch out
- WSL disk is nearly full (~3 GB); keep HLS/Vivado projects on /pub/scratch, not in the WSL checkout.
