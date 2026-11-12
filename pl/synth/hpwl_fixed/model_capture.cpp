// model_capture.cpp -- compiles host/sw_flat/placer/wa_fixed.cpp UNCHANGED, with one hook: its only
// std::ldexp(q, -mul_frac) call is the final Q.mul_frac -> float conversion of each chunk slot's exact gradient, so
// routing ldexp through wa_capture_ldexp records every slot's int64 before the float rounds it. That
// lets wa_fixed_check compare against the model's integers, not its floats. Linked INSTEAD of
// sw_flat's build/wa_fixed.o. Built without -fopenmp, so the model's loops run serially and the
// captures arrive in chunk, slot, axis order. Meow.

#include "placer/placer.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <unordered_map>
#include <vector>

namespace wa_capture {
std::vector<int64_t>* sink = nullptr;
int frac = 24;   // the model's mul_frac: 24, or 22 for R22. Meow.
}

namespace std {
inline double wa_capture_ldexp(double value, int exponent)
{
    if (exponent == -wa_capture::frac && wa_capture::sink) wa_capture::sink->push_back((int64_t)value);
    return ::ldexp(value, exponent);
}
}

#define ldexp wa_capture_ldexp
#include "placer/wa_fixed.cpp"
#undef ldexp
