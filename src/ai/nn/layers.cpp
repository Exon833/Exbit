// The layers, the network, the loss and Adam (layers.h).
#include "ai/nn/layers.h"

#include <cmath>
#include <stdexcept>

namespace nn {

namespace {
// a parameter of this shape: He-initialised values (deviation √(2 / fanIn); fanIn 0: zeros), zero gradient and moments
Parameter makeParameter(const std::string& name, const std::vector<int>& shape, int fanIn, gpu::Device* device,
                        std::mt19937& randomGenerator) {
    Parameter p;
    p.name = name;
    std::vector<float> values;
    std::normal_distribution<float> normal(0.f, fanIn > 0 ? std::sqrt(2.f / (float)fanIn) : 0.f);
    for (size_t i = 0, n = Tensor{shape}.size(); i < n; i++) values.push_back(fanIn > 0 ? normal(randomGenerator) : 0.f);
    p.value = tensorFrom(shape, values, device);
    p.gradient = makeTensor(shape, device), p.firstMoment = makeTensor(shape, device), p.secondMoment = makeTensor(shape, device);
    return p;
}

// the same values seen with another shape
Tensor reshaped(const Tensor& t, const std::vector<int>& shape) {
    Tensor view = t;
    view.shape = shape;
    if (view.size() != t.size()) throw std::runtime_error("nn: a reshape to another size");
    return view;
}
}  // namespace

Dense::Dense(const std::string& name, int inputs, int outputs, gpu::Device* device, std::mt19937& randomGenerator)
    : inputs_(inputs), outputs_(outputs), weight_(makeParameter(name + ".weight", {inputs, outputs}, inputs, device, randomGenerator)),
      bias_(makeParameter(name + ".bias", {outputs}, 0, device, randomGenerator)) {}

// y = x·W, then + b on every row
Tensor Dense::forward(const Tensor& input) {
    input_ = reshaped(input, {(int)input.rows(), inputs_});
    Tensor output = makeTensor({(int)input_.rows(), outputs_}, input.device);
    matmul(input_, weight_.value, output);
    elementwise(ELEMENTWISE_AXPBY, output, &bias_.value, output);
    return output;
}

// dW += xᵀ·dy, db += Σ dy, dx = dy·Wᵀ
Tensor Dense::backward(const Tensor& outputGradient) {
    matmul(input_, outputGradient, weight_.gradient, true, false, true);
    sumRows(outputGradient, bias_.gradient, true);
    Tensor inputGradient = makeTensor(input_.shape, outputGradient.device);
    matmul(outputGradient, weight_.value, inputGradient, false, true);
    return inputGradient;
}

Convolution::Convolution(const std::string& name, const ConvolutionShape& shape, int filters, gpu::Device* device,
                         std::mt19937& randomGenerator)
    : shape_(shape), filters_(filters) {
    const int patch = shape.kernelHeight * shape.kernelWidth * shape.channels;
    weight_ = makeParameter(name + ".weight", {patch, filters}, patch, device, randomGenerator);
    bias_ = makeParameter(name + ".bias", {filters}, 0, device, randomGenerator);
}

// the patches (im2col), · W, + b
Tensor Convolution::forward(const Tensor& input) {
    shape_.batch = input.shape.empty() ? 1 : input.shape[0];
    const int patch = shape_.kernelHeight * shape_.kernelWidth * shape_.channels;
    const int positions = shape_.batch * shape_.outHeight() * shape_.outWidth();
    columns_ = makeTensor({positions, patch}, input.device);
    imageToColumns(input, columns_, shape_);
    Tensor output = makeTensor({positions, filters_}, input.device);
    matmul(columns_, weight_.value, output);
    elementwise(ELEMENTWISE_AXPBY, output, &bias_.value, output);
    return reshaped(output, outputShape(shape_.batch));
}

// dW += patchesᵀ·dy, db += Σ dy, the patches' gradient back to the image (col2im)
Tensor Convolution::backward(const Tensor& outputGradient) {
    Tensor gradient = reshaped(outputGradient, {(int)columns_.rows(), filters_});
    matmul(columns_, gradient, weight_.gradient, true, false, true);
    sumRows(gradient, bias_.gradient, true);
    Tensor columnsGradient = makeTensor(columns_.shape, gradient.device);
    matmul(gradient, weight_.value, columnsGradient, false, true);
    Tensor inputGradient = makeTensor({shape_.batch, shape_.height, shape_.width, shape_.channels}, gradient.device);
    columnsToImage(columnsGradient, inputGradient, shape_);
    return inputGradient;
}

// the activation of every value (the input kept for the gradient)
Tensor Activation::forward(const Tensor& input) {
    input_ = input;
    Tensor output = makeTensor(input.shape, input.device);
    elementwise(operation_, input, nullptr, output);
    return output;
}

// (each activation's backward code follows its forward one by the same distance: kernel_codes.h)
Tensor Activation::backward(const Tensor& outputGradient) {
    Tensor inputGradient = makeTensor(input_.shape, input_.device);
    elementwise(operation_ - ELEMENTWISE_RELU + ELEMENTWISE_RELU_BACKWARD, outputGradient, &input_, inputGradient);
    return inputGradient;
}

// each row normalised (input and output kept for the gradient)
Tensor LayerNorm::forward(const Tensor& input) {
    input_ = input;
    output_ = makeTensor(input.shape, input.device);
    rowOperation(ROWS_LAYER_NORM, input, nullptr, nullptr, output_);
    return output_;
}

// the gradient through the normalisation (rows.comp's LAYER_NORM_BACKWARD)
Tensor LayerNorm::backward(const Tensor& outputGradient) {
    Tensor inputGradient = makeTensor(input_.shape, input_.device);
    rowOperation(ROWS_LAYER_NORM_BACKWARD, outputGradient, &output_, &input_, inputGradient);
    return inputGradient;
}

// batch × the rest (the shape kept, to give the gradient back in it)
Tensor Flatten::forward(const Tensor& input) {
    inputShape_ = input.shape;
    const int batch = input.shape.empty() ? 1 : input.shape[0];
    return reshaped(input, {batch, (int)(input.size() / (size_t)std::max(1, batch))});
}

Tensor Flatten::backward(const Tensor& outputGradient) { return reshaped(outputGradient, inputShape_); }

// each layer in turn
Tensor Network::forward(const Tensor& input) {
    Tensor x = input;
    for (auto& layer : layers_) x = layer->forward(x);
    return x;
}

// each layer in reverse, its parameters' gradients added to
void Network::backward(const Tensor& outputGradient) {
    Tensor g = outputGradient;
    for (size_t i = layers_.size(); i-- > 0;) g = layers_[i]->backward(g);
}

// every layer's parameters, in order (the order files keep)
std::vector<Parameter*> Network::parameters() {
    std::vector<Parameter*> all;
    for (auto& layer : layers_)
        for (Parameter* p : layer->parameters()) all.push_back(p);
    return all;
}

// the number of learned values
size_t Network::parameterCount() {
    size_t count = 0;
    for (Parameter* p : parameters()) count += p->value.size();
    return count;
}

// the gradient on the device; the loss itself from the values read back (one small download a step)
double meanSquaredError(const Tensor& prediction, const Tensor& target, Tensor& gradient) {
    const float scale = 2.f / (float)std::max<size_t>(1, prediction.size());
    elementwise(ELEMENTWISE_AXPBY, prediction, &target, gradient, scale, -scale);
    std::vector<float> p = prediction.values(), t = target.values();
    double sum = 0;
    for (size_t i = 0; i < p.size(); i++) sum += (double)(p[i] - t[i]) * (p[i] - t[i]);
    return p.empty() ? 0 : sum / (double)p.size();
}

// the bias-corrected step size worked out here, the update on the device
void Adam::step(const std::vector<Parameter*>& parameters) {
    steps++;
    const float stepSize = rate * std::sqrt(1 - std::pow(beta2, (float)steps)) / (1 - std::pow(beta1, (float)steps));
    for (Parameter* p : parameters) {
        adamStep(p->value, p->gradient, p->firstMoment, p->secondMoment, stepSize, beta1, beta2, epsilon);
        p->gradient.setZero();
    }
}

}  // namespace nn
