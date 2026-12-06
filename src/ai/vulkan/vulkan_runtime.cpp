// The Vulkan compute runtime (vulkan_runtime.h): the loader opened at run time, the GPUs found, a device per GPU
// with a pipeline per kernel, pooled buffers, recorded work. The flow follows the usual minimal compute samples
// (google/uVkCompute, Glavnokoman/vulkan-compute-example), with buffer device addresses in place of descriptors.
#include "ai/vulkan/vulkan_runtime.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <mutex>
#include <stdexcept>

#include "ai/vulkan/vulkan_declarations.h"
#include "core/os.h"
#include "core/program_environment.h"
#include "core/util.h"

namespace gpu {

namespace {
// the few enumeration values used (vulkan_core.h's)
constexpr int32_t TYPE_APPLICATION_INFO = 0, TYPE_INSTANCE_CREATE_INFO = 1, TYPE_DEVICE_QUEUE_CREATE_INFO = 2,
                  TYPE_DEVICE_CREATE_INFO = 3, TYPE_SUBMIT_INFO = 4, TYPE_MEMORY_ALLOCATE_INFO = 5,
                  TYPE_FENCE_CREATE_INFO = 8, TYPE_QUERY_POOL_CREATE_INFO = 11, TYPE_BUFFER_CREATE_INFO = 12,
                  TYPE_SHADER_MODULE_CREATE_INFO = 16, TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO = 18,
                  TYPE_COMPUTE_PIPELINE_CREATE_INFO = 29, TYPE_PIPELINE_LAYOUT_CREATE_INFO = 30,
                  TYPE_COMMAND_POOL_CREATE_INFO = 39, TYPE_COMMAND_BUFFER_ALLOCATE_INFO = 40,
                  TYPE_COMMAND_BUFFER_BEGIN_INFO = 42, TYPE_MEMORY_BARRIER = 46, TYPE_FEATURES_2 = 1000059000,
                  TYPE_MEMORY_ALLOCATE_FLAGS_INFO = 1000060000, TYPE_BUFFER_DEVICE_ADDRESS_FEATURES = 1000257000,
                  TYPE_BUFFER_DEVICE_ADDRESS_INFO = 1000244001;
constexpr uint32_t API_VERSION_1_2 = (1u << 22) | (2u << 12);
constexpr int32_t DEVICE_TYPE_DISCRETE = 2, DEVICE_TYPE_CPU = 4, QUERY_TIMESTAMP = 2, BIND_COMPUTE = 1;
constexpr uint32_t QUEUE_COMPUTE = 0x2, STAGE_COMPUTE_SHADER = 0x20, MEMORY_DEVICE_LOCAL = 0x1,
                   MEMORY_HOST_VISIBLE = 0x2, MEMORY_HOST_COHERENT = 0x4, MEMORY_HOST_CACHED = 0x8,
                   PIPELINE_TOP = 0x1, PIPELINE_COMPUTE = 0x800, PIPELINE_TRANSFER = 0x1000, PIPELINE_BOTTOM = 0x2000,
                   PIPELINE_HOST = 0x4000, ACCESS_SHADER_READ = 0x20, ACCESS_SHADER_WRITE = 0x40,
                   ACCESS_TRANSFER_READ = 0x800, ACCESS_TRANSFER_WRITE = 0x1000, ACCESS_HOST_READ = 0x2000,
                   USAGE_TRANSFER_SOURCE = 0x1, USAGE_TRANSFER_DESTINATION = 0x2, USAGE_STORAGE = 0x20,
                   USAGE_DEVICE_ADDRESS = 0x20000, ALLOCATE_DEVICE_ADDRESS = 0x2, POOL_RESET_BUFFERS = 0x2,
                   ONE_TIME_SUBMIT = 0x1, RESULT_64_BITS = 0x1, RESULT_WAIT = 0x2;
constexpr uint32_t ARGUMENT_BYTES = 128;  // every kernel's push constants fit (the least any device allows)

#define VULKAN_FUNCTION(name) PFN_##name name = nullptr;
// the instance's functions, and the library's one entry point
struct InstanceFunctions {
    VULKAN_FUNCTION(vkGetInstanceProcAddr) VULKAN_FUNCTION(vkCreateInstance) VULKAN_FUNCTION(vkEnumeratePhysicalDevices)
    VULKAN_FUNCTION(vkGetPhysicalDeviceProperties) VULKAN_FUNCTION(vkGetPhysicalDeviceQueueFamilyProperties)
    VULKAN_FUNCTION(vkGetPhysicalDeviceMemoryProperties) VULKAN_FUNCTION(vkGetPhysicalDeviceFeatures2)
    VULKAN_FUNCTION(vkCreateDevice) VULKAN_FUNCTION(vkGetDeviceProcAddr)
};
// a device's functions
struct DeviceFunctions {
    VULKAN_FUNCTION(vkGetDeviceQueue) VULKAN_FUNCTION(vkCreateBuffer) VULKAN_FUNCTION(vkDestroyBuffer)
    VULKAN_FUNCTION(vkGetBufferMemoryRequirements) VULKAN_FUNCTION(vkAllocateMemory) VULKAN_FUNCTION(vkFreeMemory)
    VULKAN_FUNCTION(vkBindBufferMemory) VULKAN_FUNCTION(vkMapMemory) VULKAN_FUNCTION(vkGetBufferDeviceAddress)
    VULKAN_FUNCTION(vkCreateShaderModule) VULKAN_FUNCTION(vkDestroyShaderModule) VULKAN_FUNCTION(vkCreatePipelineLayout)
    VULKAN_FUNCTION(vkCreateComputePipelines) VULKAN_FUNCTION(vkCreateCommandPool) VULKAN_FUNCTION(vkAllocateCommandBuffers)
    VULKAN_FUNCTION(vkBeginCommandBuffer) VULKAN_FUNCTION(vkEndCommandBuffer) VULKAN_FUNCTION(vkCmdBindPipeline)
    VULKAN_FUNCTION(vkCmdPushConstants) VULKAN_FUNCTION(vkCmdDispatch) VULKAN_FUNCTION(vkCmdPipelineBarrier)
    VULKAN_FUNCTION(vkCmdCopyBuffer) VULKAN_FUNCTION(vkCmdFillBuffer) VULKAN_FUNCTION(vkQueueSubmit)
    VULKAN_FUNCTION(vkCreateFence) VULKAN_FUNCTION(vkWaitForFences) VULKAN_FUNCTION(vkResetFences)
    VULKAN_FUNCTION(vkCreateQueryPool) VULKAN_FUNCTION(vkCmdResetQueryPool) VULKAN_FUNCTION(vkCmdWriteTimestamp)
    VULKAN_FUNCTION(vkGetQueryPoolResults)
};
#undef VULKAN_FUNCTION

// a failed Vulkan call: thrown (the AI's work catches it and goes on on the CPU)
void check(VkResult result, const char* what) {
    if (result < 0) throw std::runtime_error(std::string("Vulkan: ") + what + " failed (" + std::to_string(result) + ")");
}

// the loader, the instance and the suitable GPUs, found once
struct Loader {
    InstanceFunctions f;
    VkInstance instance = nullptr;
    std::vector<VkPhysicalDevice> physicalDevices;
    std::vector<DeviceDescription> descriptions;
    std::vector<uint32_t> computeQueueFamilies;
    std::string failure;
};

// does this GPU have Vulkan 1.2, buffer device addresses and a compute queue? (its compute queue family, or -1)
int suitableQueueFamily(Loader& l, VkPhysicalDevice physical, const VkPhysicalDeviceProperties& properties) {
    if (properties.deviceType == DEVICE_TYPE_CPU || properties.apiVersion < API_VERSION_1_2 || !l.f.vkGetPhysicalDeviceFeatures2)
        return -1;
    VkPhysicalDeviceBufferDeviceAddressFeatures addresses{};
    addresses.sType = TYPE_BUFFER_DEVICE_ADDRESS_FEATURES;
    VkPhysicalDeviceFeatures2 features{};
    features.sType = TYPE_FEATURES_2, features.pNext = &addresses;
    l.f.vkGetPhysicalDeviceFeatures2(physical, &features);
    if (!addresses.bufferDeviceAddress) return -1;
    uint32_t families = 0;
    l.f.vkGetPhysicalDeviceQueueFamilyProperties(physical, &families, nullptr);
    std::vector<VkQueueFamilyProperties> family(families);
    l.f.vkGetPhysicalDeviceQueueFamilyProperties(physical, &families, family.data());
    for (uint32_t i = 0; i < families; i++)
        if (family[i].queueFlags & QUEUE_COMPUTE) return (int)i;
    return -1;
}

// the library opened, an instance made and the GPUs listed (failure says why not)
Loader makeLoader() {
    Loader l;
    const char* disabled = environment::readProgramVariable("NO_VULKAN");
    if (disabled && *disabled && std::strcmp(disabled, "0") != 0) {
        l.failure = "Vulkan is switched off (EXBIT_NO_VULKAN)";
        return l;
    }
#ifdef _WIN32
    void* library = os::openLibrary("vulkan-1.dll", &l.failure);
#else
    void* library = os::openLibrary("libvulkan.so.1", &l.failure);
    if (!library) library = os::openLibrary("libvulkan.so", &l.failure);
#endif
    if (!library) {
        l.failure = "no Vulkan driver here (" + l.failure + ")";
        return l;
    }
    l.f.vkGetInstanceProcAddr = (PFN_vkGetInstanceProcAddr)os::librarySymbol(library, "vkGetInstanceProcAddr");
    if (!l.f.vkGetInstanceProcAddr) {
        l.failure = "the Vulkan library has no vkGetInstanceProcAddr";
        return l;
    }
    l.f.vkCreateInstance = (PFN_vkCreateInstance)l.f.vkGetInstanceProcAddr(nullptr, "vkCreateInstance");
    VkApplicationInfo application{};
    application.sType = TYPE_APPLICATION_INFO, application.pApplicationName = "Exbit", application.apiVersion = API_VERSION_1_2;
    VkInstanceCreateInfo create{};
    create.sType = TYPE_INSTANCE_CREATE_INFO, create.pApplicationInfo = &application;
    if (!l.f.vkCreateInstance || l.f.vkCreateInstance(&create, nullptr, &l.instance) < 0) {
        l.failure = "Vulkan 1.2 could not be started (driver too old?)";
        return l;
    }
#define LOAD(name) l.f.name = (PFN_##name)l.f.vkGetInstanceProcAddr(l.instance, #name)
    LOAD(vkEnumeratePhysicalDevices), LOAD(vkGetPhysicalDeviceProperties), LOAD(vkGetPhysicalDeviceQueueFamilyProperties);
    LOAD(vkGetPhysicalDeviceMemoryProperties), LOAD(vkGetPhysicalDeviceFeatures2), LOAD(vkCreateDevice), LOAD(vkGetDeviceProcAddr);
#undef LOAD
    uint32_t count = 0;
    l.f.vkEnumeratePhysicalDevices(l.instance, &count, nullptr);
    std::vector<VkPhysicalDevice> all(count);
    l.f.vkEnumeratePhysicalDevices(l.instance, &count, all.data());
    for (VkPhysicalDevice physical : all) {
        VkPhysicalDeviceProperties properties;
        l.f.vkGetPhysicalDeviceProperties(physical, &properties);
        int family = suitableQueueFamily(l, physical, properties);
        util::debugf("gpu: found %s (type %d, Vulkan %u.%u)%s\n", properties.deviceName, properties.deviceType,
                     properties.apiVersion >> 22, (properties.apiVersion >> 12) & 0x3ff, family < 0 ? ": not suitable" : "");
        if (family < 0) continue;
        l.descriptions.push_back({(int)l.physicalDevices.size(), properties.deviceName, properties.deviceType == DEVICE_TYPE_DISCRETE});
        l.physicalDevices.push_back(physical);
        l.computeQueueFamilies.push_back((uint32_t)family);
    }
    if (l.physicalDevices.empty()) l.failure = "no GPU here can run Exbit's AI (Vulkan 1.2 with buffer device addresses)";
    return l;
}

// the loader, made on first use
Loader& loader() {
    static Loader l = makeLoader();
    return l;
}

// guards the open devices and the preferred name
std::mutex& devicesMutex() {
    static std::mutex m;
    return m;
}
// the AI dialog's choice of GPU
std::string& preferredName() {
    static std::string name;
    return name;
}
}  // namespace

struct Buffer {
    VkBuffer buffer = nullptr;
    VkDeviceMemory memory = nullptr;
    uint64_t address = 0;
    size_t bytes = 0;
    bool hostVisible = false;
    void* mapped = nullptr;
};

struct Device::State {
    std::string name;
    VkDevice device = nullptr;
    VkQueue queue = nullptr;
    DeviceFunctions f;
    uint32_t deviceMemoryType = 0, hostMemoryType = 0;
    VkPipelineLayout layout = nullptr;
    VkPipeline pipelines[KERNEL_COUNT] = {};
    VkCommandBuffer commands = nullptr;
    VkFence fence = nullptr;
    VkQueryPool timestamps = nullptr;
    double nanosecondsPerTick = 0;  // 0: the queue can't time its work
    bool recording = false;
    int recorded = 0;
    double lastMilliseconds = -1;
    std::mutex poolMutex;  // (buffers may be given up on another thread)
    std::map<std::pair<bool, size_t>, std::vector<Buffer*>> freeBuffers;
    std::vector<Buffer*> givenUpWhileRecording;
    std::vector<BufferPtr> stagingInUse;

    // a memory type with all of `wanted`'s flags (and as many of `nice`'s as possible) the buffer can use
    uint32_t memoryType(const VkPhysicalDeviceMemoryProperties& memory, uint32_t wanted, uint32_t nice) {
        int best = -1;
        for (uint32_t i = 0; i < memory.memoryTypeCount; i++) {
            uint32_t flags = memory.memoryTypes[i].propertyFlags;
            if ((flags & wanted) != wanted) continue;
            if (best < 0 || ((flags & nice) && !(memory.memoryTypes[best].propertyFlags & nice))) best = (int)i;
        }
        if (best < 0) throw std::runtime_error("Vulkan: no suitable memory type");
        return (uint32_t)best;
    }

    // a new buffer of `bytes`, device memory or (hostVisible) mapped host memory
    Buffer* createBuffer(size_t bytes, bool hostVisible) {
        auto* b = new Buffer;
        b->bytes = bytes, b->hostVisible = hostVisible;
        VkBufferCreateInfo create{};
        create.sType = TYPE_BUFFER_CREATE_INFO, create.size = bytes;
        create.usage = USAGE_STORAGE | USAGE_TRANSFER_SOURCE | USAGE_TRANSFER_DESTINATION | USAGE_DEVICE_ADDRESS;
        check(f.vkCreateBuffer(device, &create, nullptr, &b->buffer), "vkCreateBuffer");
        VkMemoryRequirements requirements;
        f.vkGetBufferMemoryRequirements(device, b->buffer, &requirements);
        VkMemoryAllocateFlagsInfo flags{};
        flags.sType = TYPE_MEMORY_ALLOCATE_FLAGS_INFO, flags.flags = ALLOCATE_DEVICE_ADDRESS;
        VkMemoryAllocateInfo allocate{};
        allocate.sType = TYPE_MEMORY_ALLOCATE_INFO, allocate.pNext = &flags, allocate.allocationSize = requirements.size;
        allocate.memoryTypeIndex = hostVisible ? hostMemoryType : deviceMemoryType;
        check(f.vkAllocateMemory(device, &allocate, nullptr, &b->memory), "vkAllocateMemory (out of GPU memory?)");
        check(f.vkBindBufferMemory(device, b->buffer, b->memory, 0), "vkBindBufferMemory");
        if (hostVisible) check(f.vkMapMemory(device, b->memory, 0, bytes, 0, &b->mapped), "vkMapMemory");
        VkBufferDeviceAddressInfo addressInfo{};
        addressInfo.sType = TYPE_BUFFER_DEVICE_ADDRESS_INFO, addressInfo.buffer = b->buffer;
        b->address = f.vkGetBufferDeviceAddress(device, &addressInfo);
        return b;
    }

    // a buffer of at least `bytes` (sizes rounded up to powers of two, so given-up ones fit the next ask)
    BufferPtr takeBuffer(size_t bytes, bool hostVisible) {
        size_t rounded = 256;
        while (rounded < bytes) rounded *= 2;
        Buffer* b = nullptr;
        {
            std::lock_guard<std::mutex> lock(poolMutex);
            std::vector<Buffer*>& free = freeBuffers[{hostVisible, rounded}];
            if (!free.empty()) b = free.back(), free.pop_back();
        }
        if (!b) b = createBuffer(rounded, hostVisible);
        return BufferPtr(b, [this](Buffer* given) {
            std::lock_guard<std::mutex> lock(poolMutex);
            if (recording) givenUpWhileRecording.push_back(given);
            else freeBuffers[{given->hostVisible, given->bytes}].push_back(given);
        });
    }

    // the command buffer begun (and the start timed) if it isn't; else a barrier after the last command
    void beforeCommand() {
        if (!recording) {
            VkCommandBufferBeginInfo begin{};
            begin.sType = TYPE_COMMAND_BUFFER_BEGIN_INFO, begin.flags = ONE_TIME_SUBMIT;
            check(f.vkBeginCommandBuffer(commands, &begin), "vkBeginCommandBuffer");
            if (nanosecondsPerTick > 0) {
                f.vkCmdResetQueryPool(commands, timestamps, 0, 2);
                f.vkCmdWriteTimestamp(commands, PIPELINE_TOP, timestamps, 0);
            }
            std::lock_guard<std::mutex> lock(poolMutex);
            recording = true, recorded = 0;
        } else {
            barrier(PIPELINE_COMPUTE | PIPELINE_TRANSFER, ACCESS_SHADER_READ | ACCESS_SHADER_WRITE | ACCESS_TRANSFER_READ | ACCESS_TRANSFER_WRITE);
        }
        recorded++;
    }

    // every earlier compute or transfer write seen by what follows in `stages`
    void barrier(uint32_t stages, uint32_t access) {
        VkMemoryBarrier memory{};
        memory.sType = TYPE_MEMORY_BARRIER, memory.srcAccessMask = ACCESS_SHADER_WRITE | ACCESS_TRANSFER_WRITE;
        memory.dstAccessMask = access;
        f.vkCmdPipelineBarrier(commands, PIPELINE_COMPUTE | PIPELINE_TRANSFER, stages, 0, 1, &memory, 0, nullptr, 0, nullptr);
    }

    // submit, wait, time it, and give the buffers given up meanwhile back to their pools
    void flush() {
        if (!recording) return;
        barrier(PIPELINE_HOST, ACCESS_HOST_READ);
        if (nanosecondsPerTick > 0) f.vkCmdWriteTimestamp(commands, PIPELINE_BOTTOM, timestamps, 1);
        check(f.vkEndCommandBuffer(commands), "vkEndCommandBuffer");
        VkSubmitInfo submit{};
        submit.sType = TYPE_SUBMIT_INFO, submit.commandBufferCount = 1, submit.pCommandBuffers = &commands;
        VkResult submitted = f.vkQueueSubmit(queue, 1, &submit, fence);
        VkResult waited = submitted < 0 ? submitted : f.vkWaitForFences(device, 1, &fence, 1, UINT64_MAX);
        f.vkResetFences(device, 1, &fence);
        {
            std::lock_guard<std::mutex> lock(poolMutex);
            recording = false;
            for (Buffer* b : givenUpWhileRecording) freeBuffers[{b->hostVisible, b->bytes}].push_back(b);
            givenUpWhileRecording.clear();
        }
        stagingInUse.clear();
        check(submitted, "vkQueueSubmit"), check(waited, "vkWaitForFences (GPU lost?)");
        uint64_t ticks[2] = {0, 0};
        lastMilliseconds = nanosecondsPerTick > 0 && f.vkGetQueryPoolResults(device, timestamps, 0, 2, sizeof ticks, ticks, 8,
                                                                            RESULT_64_BITS | RESULT_WAIT) >= 0
                               ? (double)(ticks[1] - ticks[0]) * nanosecondsPerTick / 1e6
                               : -1;
    }
};

// the device on a GPU: its queue, memory types, a pipeline per kernel, a command buffer, a fence, timestamps
static Device* openDevice(int index) {
    Loader& l = loader();
    VkPhysicalDevice physical = l.physicalDevices[(size_t)index];
    auto state = std::make_unique<Device::State>();
    Device::State& s = *state;
    s.name = l.descriptions[(size_t)index].name;
    float priority = 1;
    VkDeviceQueueCreateInfo queueCreate{};
    queueCreate.sType = TYPE_DEVICE_QUEUE_CREATE_INFO, queueCreate.queueFamilyIndex = l.computeQueueFamilies[(size_t)index];
    queueCreate.queueCount = 1, queueCreate.pQueuePriorities = &priority;
    VkPhysicalDeviceBufferDeviceAddressFeatures addresses{};
    addresses.sType = TYPE_BUFFER_DEVICE_ADDRESS_FEATURES, addresses.bufferDeviceAddress = 1;
    VkDeviceCreateInfo create{};
    create.sType = TYPE_DEVICE_CREATE_INFO, create.pNext = &addresses, create.queueCreateInfoCount = 1;
    create.pQueueCreateInfos = &queueCreate;
    check(l.f.vkCreateDevice(physical, &create, nullptr, &s.device), "vkCreateDevice");
#define LOAD(name) s.f.name = (PFN_##name)l.f.vkGetDeviceProcAddr(s.device, #name)
    LOAD(vkGetDeviceQueue), LOAD(vkCreateBuffer), LOAD(vkDestroyBuffer), LOAD(vkGetBufferMemoryRequirements);
    LOAD(vkAllocateMemory), LOAD(vkFreeMemory), LOAD(vkBindBufferMemory), LOAD(vkMapMemory), LOAD(vkGetBufferDeviceAddress);
    LOAD(vkCreateShaderModule), LOAD(vkDestroyShaderModule), LOAD(vkCreatePipelineLayout), LOAD(vkCreateComputePipelines);
    LOAD(vkCreateCommandPool), LOAD(vkAllocateCommandBuffers), LOAD(vkBeginCommandBuffer), LOAD(vkEndCommandBuffer);
    LOAD(vkCmdBindPipeline), LOAD(vkCmdPushConstants), LOAD(vkCmdDispatch), LOAD(vkCmdPipelineBarrier), LOAD(vkCmdCopyBuffer);
    LOAD(vkCmdFillBuffer), LOAD(vkQueueSubmit), LOAD(vkCreateFence), LOAD(vkWaitForFences), LOAD(vkResetFences);
    LOAD(vkCreateQueryPool), LOAD(vkCmdResetQueryPool), LOAD(vkCmdWriteTimestamp), LOAD(vkGetQueryPoolResults);
#undef LOAD
    if (!s.f.vkGetBufferDeviceAddress) throw std::runtime_error("Vulkan: no vkGetBufferDeviceAddress");
    s.f.vkGetDeviceQueue(s.device, queueCreate.queueFamilyIndex, 0, &s.queue);

    VkPhysicalDeviceMemoryProperties memory;
    l.f.vkGetPhysicalDeviceMemoryProperties(physical, &memory);
    s.deviceMemoryType = s.memoryType(memory, MEMORY_DEVICE_LOCAL, 0);
    s.hostMemoryType = s.memoryType(memory, MEMORY_HOST_VISIBLE | MEMORY_HOST_COHERENT, MEMORY_HOST_CACHED);

    VkPushConstantRange range{STAGE_COMPUTE_SHADER, 0, ARGUMENT_BYTES};
    VkPipelineLayoutCreateInfo layout{};
    layout.sType = TYPE_PIPELINE_LAYOUT_CREATE_INFO, layout.pushConstantRangeCount = 1, layout.pPushConstantRanges = &range;
    check(s.f.vkCreatePipelineLayout(s.device, &layout, nullptr, &s.layout), "vkCreatePipelineLayout");
    for (int k = 0; k < KERNEL_COUNT; k++) {
        const std::vector<uint32_t>& code = kernelCode((Kernel)k);
        VkShaderModuleCreateInfo module{};
        module.sType = TYPE_SHADER_MODULE_CREATE_INFO, module.codeSize = code.size() * 4, module.pCode = code.data();
        VkShaderModule shader = nullptr;
        check(s.f.vkCreateShaderModule(s.device, &module, nullptr, &shader), "vkCreateShaderModule");
        VkComputePipelineCreateInfo pipeline{};
        pipeline.sType = TYPE_COMPUTE_PIPELINE_CREATE_INFO, pipeline.layout = s.layout;
        pipeline.stage.sType = TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, pipeline.stage.stage = STAGE_COMPUTE_SHADER;
        pipeline.stage.module = shader, pipeline.stage.pName = "main";
        VkResult made = s.f.vkCreateComputePipelines(s.device, nullptr, 1, &pipeline, nullptr, &s.pipelines[k]);
        s.f.vkDestroyShaderModule(s.device, shader, nullptr);
        check(made, kernelName((Kernel)k));
    }
    VkCommandPoolCreateInfo pool{};
    pool.sType = TYPE_COMMAND_POOL_CREATE_INFO, pool.flags = POOL_RESET_BUFFERS, pool.queueFamilyIndex = queueCreate.queueFamilyIndex;
    VkCommandPool commandPool = nullptr;
    check(s.f.vkCreateCommandPool(s.device, &pool, nullptr, &commandPool), "vkCreateCommandPool");
    VkCommandBufferAllocateInfo allocate{};
    allocate.sType = TYPE_COMMAND_BUFFER_ALLOCATE_INFO, allocate.commandPool = commandPool, allocate.commandBufferCount = 1;
    check(s.f.vkAllocateCommandBuffers(s.device, &allocate, &s.commands), "vkAllocateCommandBuffers");
    VkFenceCreateInfo fence{};
    fence.sType = TYPE_FENCE_CREATE_INFO;
    check(s.f.vkCreateFence(s.device, &fence, nullptr, &s.fence), "vkCreateFence");

    VkPhysicalDeviceProperties properties;
    l.f.vkGetPhysicalDeviceProperties(physical, &properties);
    uint32_t families = 0;
    l.f.vkGetPhysicalDeviceQueueFamilyProperties(physical, &families, nullptr);
    std::vector<VkQueueFamilyProperties> family(families);
    l.f.vkGetPhysicalDeviceQueueFamilyProperties(physical, &families, family.data());
    VkQueryPoolCreateInfo queries{};
    queries.sType = TYPE_QUERY_POOL_CREATE_INFO, queries.queryType = QUERY_TIMESTAMP, queries.queryCount = 2;
    if (family[queueCreate.queueFamilyIndex].timestampValidBits && properties.limits.timestampPeriod > 0 &&
        s.f.vkCreateQueryPool(s.device, &queries, nullptr, &s.timestamps) >= 0)
        s.nanosecondsPerTick = properties.limits.timestampPeriod;
    util::debugf("gpu: opened %s (%zu kernels; memory types %u device, %u host; timing %s)\n", s.name.c_str(),
                 (size_t)KERNEL_COUNT, s.deviceMemoryType, s.hostMemoryType, s.nanosecondsPerTick > 0 ? "on" : "off");
    return new Device(std::move(state));
}

std::vector<DeviceDescription> availableDevices() { return loader().descriptions; }

std::string unavailableReason() { return loader().failure; }

// the GPU of an index, opened once (failures logged, and null)
Device* Device::open(int index) {
    std::lock_guard<std::mutex> lock(devicesMutex());
    static std::map<int, Device*> opened;  // (kept until the program ends: tensors may still hold their buffers)
    if (index < 0 || index >= (int)loader().physicalDevices.size()) return nullptr;
    auto found = opened.find(index);
    if (found != opened.end()) return found->second;
    Device* device = nullptr;
    try {
        device = openDevice(index);
    } catch (const std::exception& e) {
        util::debugf("gpu: %s could not be opened: %s\n", loader().descriptions[(size_t)index].name.c_str(), e.what());
    }
    return opened[index] = device;
}

// EXBIT_GPU, the preferred name, the first discrete GPU, the first
Device* Device::shared() {
    std::vector<DeviceDescription> devices = availableDevices();
    if (devices.empty()) return nullptr;
    int chosen = -1;
    if (const char* wanted = environment::readProgramVariable("GPU")) {
        std::string text = util::lower(wanted);
        for (const DeviceDescription& d : devices)
            if (text == std::to_string(d.index) || (!text.empty() && util::lower(d.name).find(text) != std::string::npos))
                chosen = d.index;
    }
    std::string preferred;
    {
        std::lock_guard<std::mutex> lock(devicesMutex());
        preferred = preferredName();
    }
    for (const DeviceDescription& d : devices)
        if (chosen < 0 && d.name == preferred) chosen = d.index;
    for (const DeviceDescription& d : devices)
        if (chosen < 0 && d.discrete) chosen = d.index;
    return open(chosen < 0 ? 0 : chosen);
}

// the name shared() looks for first (after EXBIT_GPU)
void Device::setPreferredDevice(const std::string& name) {
    std::lock_guard<std::mutex> lock(devicesMutex());
    preferredName() = name;
}

// a device around its state (openDevice made it)
Device::Device(std::unique_ptr<State> state) : state_(std::move(state)) {}
Device::~Device() = default;

const std::string& Device::name() const { return state_->name; }

BufferPtr Device::allocate(size_t floats) { return state_->takeBuffer(std::max<size_t>(1, floats) * sizeof(float), false); }

uint64_t Device::address(const Buffer& buffer) const { return buffer.address; }

// through a mapped staging buffer, copied by the GPU when the work runs
void Device::upload(Buffer& buffer, const float* values, size_t count, size_t offset) {
    if (!count) return;
    BufferPtr staging = state_->takeBuffer(count * sizeof(float), true);
    std::memcpy(staging->mapped, values, count * sizeof(float));
    state_->beforeCommand();
    VkBufferCopy region{0, offset * sizeof(float), count * sizeof(float)};
    state_->f.vkCmdCopyBuffer(state_->commands, staging->buffer, buffer.buffer, 1, &region);
    state_->stagingInUse.push_back(staging);
}

// a fill of zeros, recorded
void Device::zero(Buffer& buffer, size_t count) {
    if (!count) return;
    state_->beforeCommand();
    state_->f.vkCmdFillBuffer(state_->commands, buffer.buffer, 0, count * sizeof(float), 0);
}

// copied to a mapped staging buffer by the GPU, after everything recorded before
void Device::download(const Buffer& buffer, float* values, size_t count, size_t offset) {
    if (!count) return;
    BufferPtr staging = state_->takeBuffer(count * sizeof(float), true);
    state_->beforeCommand();
    VkBufferCopy region{offset * sizeof(float), 0, count * sizeof(float)};
    state_->f.vkCmdCopyBuffer(state_->commands, buffer.buffer, staging->buffer, 1, &region);
    state_->flush();
    std::memcpy(values, staging->mapped, count * sizeof(float));
}

// the pipeline bound, the arguments pushed, the workgroups dispatched: recorded
void Device::dispatch(Kernel kernel, const void* arguments, uint32_t argumentBytes, uint32_t groupsX, uint32_t groupsY) {
    if (argumentBytes > ARGUMENT_BYTES) throw std::runtime_error("gpu: a kernel's arguments are too long");
    state_->beforeCommand();
    state_->f.vkCmdBindPipeline(state_->commands, BIND_COMPUTE, state_->pipelines[kernel]);
    state_->f.vkCmdPushConstants(state_->commands, state_->layout, STAGE_COMPUTE_SHADER, 0, argumentBytes, arguments);
    state_->f.vkCmdDispatch(state_->commands, std::max(1u, groupsX), std::max(1u, groupsY), 1);
}

void Device::flush() { state_->flush(); }

double Device::lastFlushMilliseconds() const { return state_->lastMilliseconds; }

}  // namespace gpu
