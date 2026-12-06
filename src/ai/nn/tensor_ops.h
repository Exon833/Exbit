// The operations networks are made of, each on the GPU (a kernel: ai/vulkan/kernels/*.comp) or, for tensors on the
// CPU, by its CPU twin (spread over the processor's cores with a workers::Pool). The same results either way, within
// rounding (tests/test_ai_vulkan.cpp). Operation codes: ai/vulkan/kernels/kernel_codes.h. Tensors are read as
// matrices: rows() × columns() (the last dimension).
#pragma once
#include "ai/nn/tensor.h"
#include "ai/vulkan/kernels/kernel_codes.h"

namespace nn {

// c = op(a) · op(b) (+ c when accumulating); op: as stored, or transposed
void matmul(const Tensor& a, const Tensor& b, Tensor& c, bool transposeA = false, bool transposeB = false,
            bool accumulate = false);
// out[i] = f(a[i], b[i % b.size()]) (ELEMENTWISE_*; b may be null for the one-input ones; out may be a)
void elementwise(int operation, const Tensor& a, const Tensor* b, Tensor& out, float alpha = 1, float beta = 1);
// out[column] = the sum of a's rows in that column (+ out when accumulating): a bias's gradient
void sumRows(const Tensor& a, Tensor& out, bool accumulate = false);
// a ROWS_* operation on each row of a (b, c: the other inputs it names, else null)
void rowOperation(int operation, const Tensor& a, const Tensor* b, const Tensor* c, Tensor& out, float epsilon = 1e-5f);
// one Adam step: the moments m and v updated, the parameters moved by stepSize (bias-corrected rate)
void adamStep(Tensor& parameters, const Tensor& gradients, Tensor& m, Tensor& v, float stepSize, float beta1, float beta2,
              float epsilon);

// a convolution's geometry: the input batch × height × width × channels, the kernel, the strides and padding
struct ConvolutionShape {
    int batch = 1, height = 1, width = 1, channels = 1, kernelHeight = 1, kernelWidth = 1, strideHeight = 1,
        strideWidth = 1, padHeight = 0, padWidth = 0;
    int outHeight() const { return (height + 2 * padHeight - kernelHeight) / strideHeight + 1; }
    int outWidth() const { return (width + 2 * padWidth - kernelWidth) / strideWidth + 1; }
};
// the input's patches as rows (batch·outHeight·outWidth × kernelHeight·kernelWidth·channels)
void imageToColumns(const Tensor& input, Tensor& columns, const ConvolutionShape& shape);
// imageToColumns' gradient: each input value's, the sum of its copies' (+ the input gradient when accumulating)
void columnsToImage(const Tensor& columns, Tensor& inputGradient, const ConvolutionShape& shape, bool accumulate = false);

}  // namespace nn
