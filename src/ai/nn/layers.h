// The neural-network library (Phase 2 of docs/research/ai-recreation-plan.md): layers with their forward and backward
// passes on tensor_ops.h (so on a GPU or the CPU alike), a network of layers in a row, the mean-squared-error loss
// and the Adam optimiser. A layer's forward pass keeps what its backward pass needs; backward() ADDS to its
// parameters' gradients (Adam::step uses them and sets them back to 0) and returns the gradient of its input.
// Weights start from a seeded generator (He initialisation, He et al. 2015, arXiv 1502.01852), so a training run is
// the same every time. Files of weights and checkpoints: network_file.h.
#pragma once
#include <memory>
#include <random>
#include <string>
#include <vector>

#include "ai/nn/tensor_ops.h"

namespace nn {

// a learned tensor, its gradient and Adam's two moments
struct Parameter {
    std::string name;
    Tensor value, gradient, firstMoment, secondMoment;
};

class Layer {
public:
    virtual ~Layer() = default;
    virtual Tensor forward(const Tensor& input) = 0;
    virtual Tensor backward(const Tensor& outputGradient) = 0;
    virtual std::vector<Parameter*> parameters() { return {}; }
};

// y = x·W + b over the last dimension (inputs → outputs)
class Dense : public Layer {
public:
    Dense(const std::string& name, int inputs, int outputs, gpu::Device* device, std::mt19937& randomGenerator);
    Tensor forward(const Tensor& input) override;
    Tensor backward(const Tensor& outputGradient) override;
    std::vector<Parameter*> parameters() override { return {&weight_, &bias_}; }

private:
    int inputs_, outputs_;
    Parameter weight_, bias_;
    Tensor input_;
};

// a 2-D convolution (channels last: batch × height × width × channels in, batch × outHeight × outWidth × filters
// out) as im2col then a matmul; a 1-D one is the same with height 1
class Convolution : public Layer {
public:
    // `shape`: the input's geometry and the kernel (its batch is set by each input)
    Convolution(const std::string& name, const ConvolutionShape& shape, int filters, gpu::Device* device, std::mt19937& randomGenerator);
    Tensor forward(const Tensor& input) override;
    Tensor backward(const Tensor& outputGradient) override;
    std::vector<Parameter*> parameters() override { return {&weight_, &bias_}; }
    std::vector<int> outputShape(int batch) const { return {batch, shape_.outHeight(), shape_.outWidth(), filters_}; }

private:
    ConvolutionShape shape_;
    int filters_;
    Parameter weight_, bias_;
    Tensor columns_;
};

// an activation (ELEMENTWISE_RELU, _GELU, _TANH or _SIGMOID)
class Activation : public Layer {
public:
    explicit Activation(int operation) : operation_(operation) {}
    Tensor forward(const Tensor& input) override;
    Tensor backward(const Tensor& outputGradient) override;

private:
    int operation_;
    Tensor input_;
};

// each row (the last dimension) normalised to mean 0, deviation 1
class LayerNorm : public Layer {
public:
    Tensor forward(const Tensor& input) override;
    Tensor backward(const Tensor& outputGradient) override;

private:
    Tensor input_, output_;
};

// batch × anything → batch × (the rest multiplied): the same values, a flat shape
class Flatten : public Layer {
public:
    Tensor forward(const Tensor& input) override;
    Tensor backward(const Tensor& outputGradient) override;

private:
    std::vector<int> inputShape_;
};

// layers one after another
class Network {
public:
    void add(std::unique_ptr<Layer> layer) { layers_.push_back(std::move(layer)); }
    Tensor forward(const Tensor& input);
    void backward(const Tensor& outputGradient);
    std::vector<Parameter*> parameters();
    size_t parameterCount();

private:
    std::vector<std::unique_ptr<Layer>> layers_;
};

// the mean of (prediction − target)², and its gradient (2/n)(prediction − target) into `gradient`
double meanSquaredError(const Tensor& prediction, const Tensor& target, Tensor& gradient);

// Adam (Kingma & Ba 2014): each step moves every parameter by its gradients' moments, then zeroes the gradients
struct Adam {
    float rate = 1e-3f, beta1 = 0.9f, beta2 = 0.999f, epsilon = 1e-8f;
    int steps = 0;
    void step(const std::vector<Parameter*>& parameters);
};

}  // namespace nn
