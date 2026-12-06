// A tensor: a shape and its float values, kept on a GPU (ai/vulkan/vulkan_runtime.h) or, with none, on the CPU
// (Phase 2 of docs/research/ai-recreation-plan.md). Values are laid out row-major; an image batch is
// batch × height × width × channels (channels last), so a dense layer and a convolution's im2col are both matmuls.
// The operations on tensors (tensor_ops.h) run where their tensors are; tensors of two places never mix. A copy of a
// tensor shares its values (as a shared_ptr does), wherever they are.
#pragma once
#include <cstddef>
#include <memory>
#include <vector>

#include "ai/vulkan/vulkan_runtime.h"

namespace nn {

struct Tensor {
    std::vector<int> shape;
    std::shared_ptr<std::vector<float>> host;  // the values, on the CPU
    gpu::BufferPtr buffer;            // the values, on a GPU
    gpu::Device* device = nullptr;    // that GPU (null: the CPU)

    size_t size() const;
    int columns() const { return shape.empty() ? 1 : shape.back(); }  // the last dimension
    size_t rows() const { return columns() ? size() / (size_t)columns() : 0; }  // the others, multiplied
    float* data() const { return host->data(); }  // (the CPU's values)
    // a copy of the values (from a GPU: after its recorded work has run)
    std::vector<float> values() const;
    // the values replaced (as many as size())
    void setValues(const std::vector<float>& values);
    // every value 0
    void setZero();
};

// zeros of this shape on `device` (null: the CPU)
Tensor makeTensor(const std::vector<int>& shape, gpu::Device* device);
// these values (as many as the shape holds) on `device`
Tensor tensorFrom(const std::vector<int>& shape, const std::vector<float>& values, gpu::Device* device);

}  // namespace nn
