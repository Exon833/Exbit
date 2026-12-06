// The AI's GPU: a small Vulkan compute runtime (Phase 1 of docs/research/ai-recreation-plan.md).
//
// NOTHING TO INSTALL OR LINK: the Vulkan loader (libvulkan.so.1; Windows: vulkan-1.dll) is opened at run time and
// every call found through vkGetInstanceProcAddr / vkGetDeviceProcAddr, as Khronos's own Vulkan-Tools "cube" does;
// the few declarations used are vendored (vulkan_declarations.h). No loader, no driver, no GPU able to run the
// kernels, or EXBIT_NO_VULKAN=1: Device::shared() is null and every operation runs on the CPU instead (ai/nn).
//
// NO DESCRIPTOR SETS: buffers are passed to the kernels as their device addresses in push constants
// (VK_KHR_buffer_device_address, core in Vulkan 1.2; GL_EXT_buffer_reference in the GLSL), so a kernel's whole
// argument list is one plain struct. The kernels (kernels/*.comp → SPIR-V, vulkan_kernels.cpp) and the order of
// their arguments: kernels/*.comp and ai/nn/tensor_ops.cpp.
//
// WORK IS RECORDED, THEN RUN: dispatch() and upload() only record into a command buffer (each command after a
// barrier on the one before); flush() submits it and waits; download() flushes first. So a training step is one
// submission. Buffers are kept in pools by size and reused; a buffer given up while recorded work may still use it
// goes back to its pool only after the next flush. GPU time of each flush is measured (timestamps) for the debug log.
//
// Which GPU: EXBIT_GPU (its index in availableDevices(), or part of its name), else the one chosen in the AI
// dialog (setPreferredDevice), else the first discrete GPU, else the first other one (CPU "GPUs" such as llvmpipe
// are left out: the CPU path is faster). One thread at a time uses a Device.
#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace gpu {

enum Kernel : int { MATMUL, ELEMENTWISE, REDUCE_COLUMNS, ROWS, ADAM, IM2COL, COL2IM, KERNEL_COUNT };
// a kernel's SPIR-V (vulkan_kernels.cpp: compiled from kernels/*.comp by glslc, kept in the sources)
const std::vector<uint32_t>& kernelCode(Kernel kernel);
const char* kernelName(Kernel kernel);

struct DeviceDescription {
    int index = 0;         // in availableDevices()
    std::string name;
    bool discrete = false;
};
// the GPUs here that can run the kernels (empty: no Vulkan, none suitable, or EXBIT_NO_VULKAN=1)
std::vector<DeviceDescription> availableDevices();
// why there is no GPU ("" when there is one)
std::string unavailableReason();

struct Buffer;  // device memory (vulkan_runtime.cpp)
using BufferPtr = std::shared_ptr<Buffer>;

class Device {
public:
    // the GPU in use (see above), opened on first use; null: none (the CPU does the work)
    static Device* shared();
    // the GPU of that index in availableDevices(), opened once and kept until the program ends; null: none
    static Device* open(int index);
    // the AI dialog's choice (a device's name; "": automatic); EXBIT_GPU still wins
    static void setPreferredDevice(const std::string& name);

    const std::string& name() const;
    // `floats` floats of device memory (contents undefined)
    BufferPtr allocate(size_t floats);
    // the address a kernel's arguments give for the buffer
    uint64_t address(const Buffer& buffer) const;
    // record: the values copied into the buffer (from `offset` floats on)
    void upload(Buffer& buffer, const float* values, size_t count, size_t offset = 0);
    // record: the buffer's first `count` floats set to 0
    void zero(Buffer& buffer, size_t count);
    // run what was recorded, then copy the values out (waits)
    void download(const Buffer& buffer, float* values, size_t count, size_t offset = 0);
    // record a kernel: its argument struct (the push constants, at most 128 bytes), its workgroups (x × y)
    void dispatch(Kernel kernel, const void* arguments, uint32_t argumentBytes, uint32_t groupsX, uint32_t groupsY = 1);
    // run what was recorded, and wait for it
    void flush();
    // the GPU time of the last flush (ms; -1 when the GPU can't time its work)
    double lastFlushMilliseconds() const;

    struct State;  // (vulkan_runtime.cpp)
    explicit Device(std::unique_ptr<State> state);
    ~Device();

private:
    std::unique_ptr<State> state_;
};

}  // namespace gpu
