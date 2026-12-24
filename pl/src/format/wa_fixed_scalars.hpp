#ifndef PL_FORMAT_WA_FIXED_SCALARS_HPP
#define PL_FORMAT_WA_FIXED_SCALARS_HPP

// The per-iteration host scalars of hpwl_gradient_CU built with PL_WA_FIXED (the R24 model,
// host/sw_flat/placer/wa_fixed.cpp), in place of the float build's inv_gamma and inv_lut_step. The host
// computes them as the model does (host/sw_flat/wa_fixed_device.hpp). Plain C++: host code includes it. Meow.

#include <cstdint>

// Bits of one on-chip slot word (pos_URAM, grad_URAM), the model's node_bits. 36 packs two words per URAM row on
// Versal. UltraScale+ URAM is 72 bits wide with byte writes only, so the U55C builds with -DPL_SLOT_BITS=32
// (R24n32), which packs two words there: ISPD gradients need at most 29 bits, MMS up to 35 (not covered). Meow.
#ifndef PL_SLOT_BITS
#define PL_SLOT_BITS 36
#endif
#if PL_SLOT_BITS == 36
#define WA_FIXED_WIDTHS_NAME "R24n36"   // the wa_widths set the host must run beside this build
#elif PL_SLOT_BITS == 32
#define WA_FIXED_WIDTHS_NAME "R24n32"
#else
#error "PL_SLOT_BITS must be 36 or 32"
#endif

namespace pinrec {

struct WaFixedScalars {
    uint32_t lut_mult_lo;   // the LUT-index scale's 24-bit mantissa minus its MSB (the model's lut_scale.mult - 2^23)
    int32_t  lut_shift;     // and its right shift (the model's lut_scale.shift, >= 0)
    uint64_t d_sat;         // a pin at least this far (Q.P) from the net's extreme pin has a = 0: the table's end
    int32_t  d_shift;       // bits d drops to fit the multiplier's 27-bit port
    int32_t  pos_frac;      // P: positions are Q.P, P = min(31 - ceil(log2(2 die)), 24)
};

} // namespace pinrec

#endif // PL_FORMAT_WA_FIXED_SCALARS_HPP
