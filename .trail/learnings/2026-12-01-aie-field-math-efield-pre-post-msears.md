---
title: "AIE field math: efield pre/post + spectral scaling on AIE tiles"
author: Msears
date: 2026-12-01
touches:
  - pl/src/format/field_frame.hpp
---

## Decided
- efield's float math (spectral scaling, DCT/IDCT/IDXST reorder, twiddles, sign flip) moved to aie/efield_math; PL efield_aie_CU only moves data. Frame = 1024 floats + 2-word header LAST (mode word, forward_scale bits; pl/src/format/field_frame.hpp), 64-bit PLIO, 8 in + 8 out.
- Same float ops in the same order as efield_CU, so efield_aie_CU + lane model is bit-identical to efield_CU (pl/test/efield_aie_CU_test). AIE mac/msc round the product first, so they replace the PL's mul+add bit-exactly.
- Scaling is split over 4 tiles in series (a quarter line each, <= 2.2 K cycles); a lane is 9 tiles; 8 lanes in AIE cols 0-11, rows 0-5.

## Tried and ruled out
- One scaling tile: 7.9 K cycles a line (the compiler does not software-pipeline AIE1 float loops). Splitting into 3 loops: 9.9 K. Interleaving 2 or 4 vectors a step: 15-17 K (spills; AIE1 has eight 256-bit vector registers).

## Watch out
- Explicit template instantiations of a templated kernel break aiecompiler (it instantiates per kernel itself).
- A ternary between aie::neg(...) and a vector fails to compile for the hw target (x86sim accepts it); use if/else.
- The AIE returns +0 where x86 gives -0 for a zero product; kernel_check counts that apart.
- An ssh in a WSL loop eats a heredoc meant for a later ssh.
