// Tensors' storage on the CPU or a GPU (tensor.h).
#include "ai/nn/tensor.h"

#include <stdexcept>

namespace nn {

size_t Tensor::size() const {
    size_t count = 1;
    for (int d : shape) count *= (size_t)d;
    return count;
}

std::vector<float> Tensor::values() const {
    if (!device) return *host;
    std::vector<float> out(size());
    device->download(*buffer, out.data(), out.size());
    return out;
}

void Tensor::setValues(const std::vector<float>& values) {
    if (values.size() != size()) throw std::runtime_error("nn: a tensor given the wrong number of values");
    if (device) device->upload(*buffer, values.data(), values.size());
    else *host = values;
}

void Tensor::setZero() {
    if (device) device->zero(*buffer, size());
    else host->assign(size(), 0.f);
}

Tensor makeTensor(const std::vector<int>& shape, gpu::Device* device) {
    Tensor t;
    t.shape = shape, t.device = device;
    if (device) t.buffer = device->allocate(t.size());
    else t.host = std::make_shared<std::vector<float>>();
    t.setZero();
    return t;
}

Tensor tensorFrom(const std::vector<int>& shape, const std::vector<float>& values, gpu::Device* device) {
    Tensor t;
    t.shape = shape, t.device = device;
    if (device) t.buffer = device->allocate(t.size());
    else t.host = std::make_shared<std::vector<float>>();
    t.setValues(values);
    return t;
}

}  // namespace nn
