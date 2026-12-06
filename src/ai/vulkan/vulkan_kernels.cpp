// The GPU kernels' SPIR-V, compiled from kernels/*.comp by glslc (the Makefile; the .spv.inc files are kept in the
// sources, so building needs no glslc).
#include "ai/vulkan/vulkan_runtime.h"

namespace gpu {

// the words of each kernel, in Kernel's order
const std::vector<uint32_t>& kernelCode(Kernel kernel) {
    static const std::vector<uint32_t> codes[KERNEL_COUNT] = {
        {
#include "ai/vulkan/kernels/matmul.spv.inc"
        },
        {
#include "ai/vulkan/kernels/elementwise.spv.inc"
        },
        {
#include "ai/vulkan/kernels/reduce_columns.spv.inc"
        },
        {
#include "ai/vulkan/kernels/rows.spv.inc"
        },
        {
#include "ai/vulkan/kernels/adam.spv.inc"
        },
        {
#include "ai/vulkan/kernels/im2col.spv.inc"
        },
        {
#include "ai/vulkan/kernels/col2im.spv.inc"
        },
    };
    return codes[kernel];
}

// a kernel's name, for the debug log
const char* kernelName(Kernel kernel) {
    static const char* names[KERNEL_COUNT] = {"matmul", "elementwise", "reduce_columns", "rows", "adam", "im2col", "col2im"};
    return names[kernel];
}

}  // namespace gpu
