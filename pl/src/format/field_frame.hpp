#ifndef FIELD_FRAME_HPP
#define FIELD_FRAME_HPP

// field_frame.hpp -- one line of the field solve as it crosses from efield_aie_CU (PL) to the AIE lane that does its
// math (aie/efield_math): the contract both sides compile against. Plain C++: g++, Vitis HLS and aiecompiler.
//
// A frame is FRAME_WORDS 32-bit words, 64-bit PLIO beats of two words, word 0 in bits 31:0:
//   words 0 .. 1023   the line's 1024 floats in row order (point v = word v), unscaled, untransformed
//   word  1024        mode_word(transform, scale, u)
//   word  1025        forward_scale as float bits (1/N^2 under dct_normalize, else 1)
// The header goes LAST so the line starts 32-byte aligned in the AIE window. No RTP: XRT 2.18 on the card gives the
// graph no runtime parameters, so every frame says what it is. The way back is the transformed line alone, 1024
// floats in row order (512 beats), no header. Meow.

namespace fieldframe {

constexpr int POINTS       = 1024;
constexpr int HEADER_WORDS = 2;
constexpr int FRAME_WORDS  = POINTS + HEADER_WORDS;   // 1026, 513 beats
constexpr int MODE_WORD    = POINTS;
constexpr int SCALE_WORD   = POINTS + 1;

// The same values as efield_CU's Transform / Scale. Meow.
enum Transform { TF_DCT = 0, TF_IDCT = 1, TF_IDXST = 2 };
enum Scale     { SCALE_NONE = 0, SCALE_X = 1, SCALE_Y = 2 };

// u is the line's row of A (0 .. 1023); the spectral scaling needs it, the transforms do not. Meow.
inline unsigned mode_word(int transform, int scale, int u) { return (unsigned)transform | (unsigned)scale << 2 | (unsigned)u << 4; }
inline int transform_of(unsigned mode) { return (int)(mode & 3); }
inline int scale_of(unsigned mode)     { return (int)((mode >> 2) & 3); }
inline int row_of(unsigned mode)       { return (int)(mode >> 4); }

} // namespace fieldframe

#endif
