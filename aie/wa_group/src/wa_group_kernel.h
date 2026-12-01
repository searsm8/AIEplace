#ifndef AIE_WA_GROUP_KERNEL_H
#define AIE_WA_GROUP_KERNEL_H

#include <adf.h>
#include "aie_api/aie.hpp"
#include "aie_api/aie_adf.hpp"
#include "wa_group_format.hpp"

void wa_group_kernel(input_stream<float>* __restrict in, output_stream<float>* __restrict out);

#endif // AIE_WA_GROUP_KERNEL_H
