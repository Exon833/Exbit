// The operation codes the GPU kernels (*.comp) and their CPU twins (ai/nn/tensor_ops.cpp) share: plain #defines,
// read by both the C++ compiler and glslc.
#ifndef EXBIT_KERNEL_CODES_H
#define EXBIT_KERNEL_CODES_H
// elementwise.comp: out[i] = f(a[i], b[i % bLength])
#define ELEMENTWISE_AXPBY 0               // alpha·a + beta·b
#define ELEMENTWISE_MULTIPLY 1            // alpha·a·b
#define ELEMENTWISE_RELU 2
#define ELEMENTWISE_GELU 3                // (the tanh approximation)
#define ELEMENTWISE_TANH 4
#define ELEMENTWISE_SIGMOID 5
#define ELEMENTWISE_RELU_BACKWARD 6       // a: the output's gradient, b: the forward input; out: the input's gradient
#define ELEMENTWISE_GELU_BACKWARD 7
#define ELEMENTWISE_TANH_BACKWARD 8
#define ELEMENTWISE_SIGMOID_BACKWARD 9
#define ELEMENTWISE_PAIR_MAGNITUDE 10     // rows of 2·columns (real parts, then imaginary): out = |re + i·im| per column
// rows.comp: one row of `columns` values per workgroup
#define ROWS_SOFTMAX 0
#define ROWS_SOFTMAX_BACKWARD 1           // a: dy, b: y
#define ROWS_LAYER_NORM 2                 // (no scale or shift of its own: the next layer's weights do that)
#define ROWS_LAYER_NORM_BACKWARD 3        // a: dy, b: y, c: x
#endif
