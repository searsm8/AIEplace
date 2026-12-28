// efield_math_graph.cpp -- the field-math graph alone (efield_math_graph.h has the lanes and the switches). Meow.

#include "efield_math_graph.h"

EfieldMathGraph efield_math;

#if defined(__AIESIM__) || defined(__X86SIM__)
int main() {
    efield_math.init();
    efield_math.run(FRAMES);
    efield_math.wait();
    efield_math.end();
    return 0;
}
#endif
