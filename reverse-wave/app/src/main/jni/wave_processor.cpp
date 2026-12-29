#include <jni.h>
#include <vulkan/vulkan.h>
#include <android/log.h>

#include "dsp.h"

#include <dlfcn.h>
#include <cstdint>
#include <cstring>
#include <exception>
#include <limits>
#include <memory>
#include <string>
#include <vector>

#define LOG_TAG "OndaReversa"
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN, LOG_TAG, __VA_ARGS__)

namespace {

// All entry points are resolved at runtime. In particular, do not link the
// native library against libvulkan.so: devices without Vulkan must still load.
struct VulkanApi {
    PFN_vkGetInstanceProcAddr vkGetInstanceProcAddr = nullptr;
    PFN_vkCreateInstance vkCreateInstance = nullptr;
    PFN_vkDestroyInstance vkDestroyInstance = nullptr;
    PFN_vkEnumeratePhysicalDevices vkEnumeratePhysicalDevices = nullptr;
    PFN_vkGetPhysicalDeviceQueueFamilyProperties vkGetPhysicalDeviceQueueFamilyProperties = nullptr;
    PFN_vkGetPhysicalDeviceMemoryProperties vkGetPhysicalDeviceMemoryProperties = nullptr;
    PFN_vkGetPhysicalDeviceProperties vkGetPhysicalDeviceProperties = nullptr;
    PFN_vkCreateDevice vkCreateDevice = nullptr;
    PFN_vkGetDeviceProcAddr vkGetDeviceProcAddr = nullptr;

    PFN_vkDestroyDevice vkDestroyDevice = nullptr;
    PFN_vkDeviceWaitIdle vkDeviceWaitIdle = nullptr;
    PFN_vkGetDeviceQueue vkGetDeviceQueue = nullptr;
    PFN_vkCreateShaderModule vkCreateShaderModule = nullptr;
    PFN_vkDestroyShaderModule vkDestroyShaderModule = nullptr;
    PFN_vkCreateDescriptorSetLayout vkCreateDescriptorSetLayout = nullptr;
    PFN_vkDestroyDescriptorSetLayout vkDestroyDescriptorSetLayout = nullptr;
    PFN_vkCreatePipelineLayout vkCreatePipelineLayout = nullptr;
    PFN_vkDestroyPipelineLayout vkDestroyPipelineLayout = nullptr;
    PFN_vkCreateComputePipelines vkCreateComputePipelines = nullptr;
    PFN_vkDestroyPipeline vkDestroyPipeline = nullptr;
    PFN_vkCreateDescriptorPool vkCreateDescriptorPool = nullptr;
    PFN_vkDestroyDescriptorPool vkDestroyDescriptorPool = nullptr;
    PFN_vkAllocateDescriptorSets vkAllocateDescriptorSets = nullptr;
    PFN_vkUpdateDescriptorSets vkUpdateDescriptorSets = nullptr;
    PFN_vkCreateBuffer vkCreateBuffer = nullptr;
    PFN_vkDestroyBuffer vkDestroyBuffer = nullptr;
    PFN_vkGetBufferMemoryRequirements vkGetBufferMemoryRequirements = nullptr;
    PFN_vkAllocateMemory vkAllocateMemory = nullptr;
    PFN_vkFreeMemory vkFreeMemory = nullptr;
    PFN_vkBindBufferMemory vkBindBufferMemory = nullptr;
    PFN_vkMapMemory vkMapMemory = nullptr;
    PFN_vkUnmapMemory vkUnmapMemory = nullptr;
    PFN_vkFlushMappedMemoryRanges vkFlushMappedMemoryRanges = nullptr;
    PFN_vkInvalidateMappedMemoryRanges vkInvalidateMappedMemoryRanges = nullptr;
    PFN_vkCreateCommandPool vkCreateCommandPool = nullptr;
    PFN_vkDestroyCommandPool vkDestroyCommandPool = nullptr;
    PFN_vkAllocateCommandBuffers vkAllocateCommandBuffers = nullptr;
    PFN_vkResetCommandBuffer vkResetCommandBuffer = nullptr;
    PFN_vkBeginCommandBuffer vkBeginCommandBuffer = nullptr;
    PFN_vkCmdBindPipeline vkCmdBindPipeline = nullptr;
    PFN_vkCmdBindDescriptorSets vkCmdBindDescriptorSets = nullptr;
    PFN_vkCmdPushConstants vkCmdPushConstants = nullptr;
    PFN_vkCmdDispatch vkCmdDispatch = nullptr;
    PFN_vkCmdPipelineBarrier vkCmdPipelineBarrier = nullptr;
    PFN_vkEndCommandBuffer vkEndCommandBuffer = nullptr;
    PFN_vkCreateFence vkCreateFence = nullptr;
    PFN_vkDestroyFence vkDestroyFence = nullptr;
    PFN_vkResetFences vkResetFences = nullptr;
    PFN_vkWaitForFences vkWaitForFences = nullptr;
    PFN_vkQueueSubmit vkQueueSubmit = nullptr;
};

class VulkanInverter {
public:
    VulkanInverter() = default;
    ~VulkanInverter() {
        cleanup();
    }

    bool initialize(int maxFrames, const std::vector<uint8_t>& spirv) {
        if (maxFrames <= 0 || spirv.empty() || spirv.size() % sizeof(uint32_t) != 0) {
            return fail("SPIR-V inválido ou bloco de áudio inválido");
        }
        maxFrames_ = static_cast<size_t>(maxFrames);
        if (maxFrames_ > std::numeric_limits<VkDeviceSize>::max() / sizeof(int32_t)) {
            return fail("Bloco de áudio grande demais");
        }
        bufferSize_ = static_cast<VkDeviceSize>(maxFrames_ * sizeof(int32_t));
        shaderWords_.resize(spirv.size() / sizeof(uint32_t));
        std::memcpy(shaderWords_.data(), spirv.data(), spirv.size());

        if (!loadLibrary() || !createInstance() || !selectPhysicalDevice()
                || !createLogicalDevice() || !createPipeline()
                || !createBuffers() || !createDescriptors() || !createCommandObjects()) {
            return false;
        }
        initialized_ = true;
        return true;
    }

    bool process(const int16_t* input, int16_t* output, uint32_t count) {
        if (!initialized_ || input == nullptr || output == nullptr || count == 0
                || count > maxFrames_) {
            return fail("Bloco inválido para o processador Vulkan");
        }

        int32_t* inputData = static_cast<int32_t*>(inputMapped_);
        int32_t* outputData = static_cast<int32_t*>(outputMapped_);
        for (uint32_t i = 0; i < count; ++i) {
            inputData[i] = input[i];
        }
        if (!flushInput()) {
            return false;
        }

        if (!check(api_.vkResetCommandBuffer(commandBuffer_, 0),
                   "vkResetCommandBuffer")) {
            return false;
        }
        VkCommandBufferBeginInfo beginInfo{};
        beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        if (!check(api_.vkBeginCommandBuffer(commandBuffer_, &beginInfo),
                   "vkBeginCommandBuffer")) {
            return false;
        }

        // Host writes -> shader reads.
        VkMemoryBarrier toShader{};
        toShader.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        toShader.srcAccessMask = VK_ACCESS_HOST_WRITE_BIT;
        toShader.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        api_.vkCmdPipelineBarrier(commandBuffer_, VK_PIPELINE_STAGE_HOST_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &toShader,
                0, nullptr, 0, nullptr);

        api_.vkCmdBindPipeline(commandBuffer_, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_);
        api_.vkCmdBindDescriptorSets(commandBuffer_, VK_PIPELINE_BIND_POINT_COMPUTE,
                pipelineLayout_, 0, 1, &descriptorSet_, 0, nullptr);
        uint32_t shaderCount = count;
        api_.vkCmdPushConstants(commandBuffer_, pipelineLayout_,
                VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(shaderCount), &shaderCount);
        api_.vkCmdDispatch(commandBuffer_, (count + 255) / 256, 1, 1);

        // Shader writes -> host reads.
        VkMemoryBarrier toHost{};
        toHost.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        toHost.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        toHost.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        api_.vkCmdPipelineBarrier(commandBuffer_, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &toHost, 0, nullptr, 0, nullptr);
        if (!check(api_.vkEndCommandBuffer(commandBuffer_), "vkEndCommandBuffer")) {
            return false;
        }

        if (!check(api_.vkResetFences(device_, 1, &fence_), "vkResetFences")) {
            return false;
        }
        VkSubmitInfo submitInfo{};
        submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submitInfo.commandBufferCount = 1;
        submitInfo.pCommandBuffers = &commandBuffer_;
        if (!check(api_.vkQueueSubmit(queue_, 1, &submitInfo, fence_), "vkQueueSubmit")
                || !check(api_.vkWaitForFences(device_, 1, &fence_, VK_TRUE,
                        std::numeric_limits<uint64_t>::max()), "vkWaitForFences")) {
            return false;
        }
        if (!invalidateOutput()) {
            return false;
        }
        for (uint32_t i = 0; i < count; ++i) {
            output[i] = static_cast<int16_t>(outputData[i]);
        }
        return true;
    }

    const std::string& error() const {
        return error_;
    }

    const std::string& deviceName() const {
        return deviceName_;
    }

private:
    bool fail(const std::string& message) {
        if (error_.empty()) {
            error_ = message;
        }
        return false;
    }

    bool check(VkResult result, const char* operation) {
        if (result != VK_SUCCESS) {
            return fail(std::string(operation) + " falhou (VkResult "
                    + std::to_string(static_cast<int>(result)) + ")");
        }
        return true;
    }

    bool loadLibrary() {
        library_ = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
        if (library_ == nullptr) {
            const char* error = dlerror();
            return fail(std::string("Vulkan indisponível: ")
                    + (error == nullptr ? "loader não encontrado" : error));
        }
        api_.vkGetInstanceProcAddr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(
                dlsym(library_, "vkGetInstanceProcAddr"));
        if (api_.vkGetInstanceProcAddr == nullptr) {
            return fail("vkGetInstanceProcAddr não encontrado");
        }
        api_.vkCreateInstance = reinterpret_cast<PFN_vkCreateInstance>(
                api_.vkGetInstanceProcAddr(VK_NULL_HANDLE, "vkCreateInstance"));
        if (api_.vkCreateInstance == nullptr) {
            return fail("vkCreateInstance não encontrado");
        }
        return true;
    }

    bool createInstance() {
#define LOAD_INSTANCE(member, type, name) \
        do { \
            api_.member = reinterpret_cast<type>(api_.vkGetInstanceProcAddr(instance_, name)); \
            if (api_.member == nullptr) return fail(std::string(name) + " não encontrado"); \
        } while (false)
        // vkCreateInstance was loaded with a null instance above.
        VkApplicationInfo appInfo{};
        appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
        appInfo.pApplicationName = "Onda Reversa";
        appInfo.applicationVersion = VK_MAKE_VERSION(1, 0, 0);
        appInfo.pEngineName = "OndaReversa";
        appInfo.engineVersion = VK_MAKE_VERSION(1, 0, 0);
        appInfo.apiVersion = VK_API_VERSION_1_0;
        VkInstanceCreateInfo createInfo{};
        createInfo.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
        createInfo.pApplicationInfo = &appInfo;
        if (!check(api_.vkCreateInstance(&createInfo, nullptr, &instance_),
                   "vkCreateInstance")) {
            return false;
        }

        LOAD_INSTANCE(vkDestroyInstance, PFN_vkDestroyInstance, "vkDestroyInstance");
        LOAD_INSTANCE(vkEnumeratePhysicalDevices, PFN_vkEnumeratePhysicalDevices,
                "vkEnumeratePhysicalDevices");
        LOAD_INSTANCE(vkGetPhysicalDeviceQueueFamilyProperties,
                PFN_vkGetPhysicalDeviceQueueFamilyProperties,
                "vkGetPhysicalDeviceQueueFamilyProperties");
        LOAD_INSTANCE(vkGetPhysicalDeviceMemoryProperties,
                PFN_vkGetPhysicalDeviceMemoryProperties, "vkGetPhysicalDeviceMemoryProperties");
        LOAD_INSTANCE(vkGetPhysicalDeviceProperties, PFN_vkGetPhysicalDeviceProperties,
                "vkGetPhysicalDeviceProperties");
        LOAD_INSTANCE(vkCreateDevice, PFN_vkCreateDevice, "vkCreateDevice");
        LOAD_INSTANCE(vkGetDeviceProcAddr, PFN_vkGetDeviceProcAddr, "vkGetDeviceProcAddr");
#undef LOAD_INSTANCE
        return true;
    }

    bool selectPhysicalDevice() {
        uint32_t count = 0;
        if (!check(api_.vkEnumeratePhysicalDevices(instance_, &count, nullptr),
                   "vkEnumeratePhysicalDevices") || count == 0) {
            return fail("Nenhum dispositivo Vulkan.compute encontrado");
        }
        std::vector<VkPhysicalDevice> devices(count);
        if (!check(api_.vkEnumeratePhysicalDevices(instance_, &count, devices.data()),
                   "vkEnumeratePhysicalDevices")) {
            return false;
        }
        for (uint32_t deviceIndex = 0; deviceIndex < count; ++deviceIndex) {
            VkPhysicalDevice candidate = devices[deviceIndex];
            uint32_t familyCount = 0;
            api_.vkGetPhysicalDeviceQueueFamilyProperties(candidate, &familyCount, nullptr);
            std::vector<VkQueueFamilyProperties> families(familyCount);
            if (familyCount > 0) {
                api_.vkGetPhysicalDeviceQueueFamilyProperties(candidate, &familyCount,
                        families.data());
            }
            for (uint32_t family = 0; family < familyCount; ++family) {
                if ((families[family].queueFlags & VK_QUEUE_COMPUTE_BIT) != 0) {
                    physicalDevice_ = candidate;
                    queueFamily_ = family;
                    VkPhysicalDeviceProperties properties{};
                    api_.vkGetPhysicalDeviceProperties(candidate, &properties);
                    deviceName_ = properties.deviceName;
                    return true;
                }
            }
        }
        return fail("Nenhuma fila de compute Vulkan encontrada");
    }

    bool createLogicalDevice() {
        float priority = 1.0f;
        VkDeviceQueueCreateInfo queueInfo{};
        queueInfo.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        queueInfo.queueFamilyIndex = queueFamily_;
        queueInfo.queueCount = 1;
        queueInfo.pQueuePriorities = &priority;
        VkDeviceCreateInfo createInfo{};
        createInfo.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
        createInfo.queueCreateInfoCount = 1;
        createInfo.pQueueCreateInfos = &queueInfo;
        if (!check(api_.vkCreateDevice(physicalDevice_, &createInfo, nullptr, &device_),
                   "vkCreateDevice")) {
            return false;
        }

#define LOAD_DEVICE(member, type, name) \
        do { \
            api_.member = reinterpret_cast<type>(api_.vkGetDeviceProcAddr(device_, name)); \
            if (api_.member == nullptr) return fail(std::string(name) + " não encontrado"); \
        } while (false)
        LOAD_DEVICE(vkDestroyDevice, PFN_vkDestroyDevice, "vkDestroyDevice");
        LOAD_DEVICE(vkDeviceWaitIdle, PFN_vkDeviceWaitIdle, "vkDeviceWaitIdle");
        LOAD_DEVICE(vkGetDeviceQueue, PFN_vkGetDeviceQueue, "vkGetDeviceQueue");
        LOAD_DEVICE(vkCreateShaderModule, PFN_vkCreateShaderModule, "vkCreateShaderModule");
        LOAD_DEVICE(vkDestroyShaderModule, PFN_vkDestroyShaderModule, "vkDestroyShaderModule");
        LOAD_DEVICE(vkCreateDescriptorSetLayout, PFN_vkCreateDescriptorSetLayout,
                "vkCreateDescriptorSetLayout");
        LOAD_DEVICE(vkDestroyDescriptorSetLayout, PFN_vkDestroyDescriptorSetLayout,
                "vkDestroyDescriptorSetLayout");
        LOAD_DEVICE(vkCreatePipelineLayout, PFN_vkCreatePipelineLayout, "vkCreatePipelineLayout");
        LOAD_DEVICE(vkDestroyPipelineLayout, PFN_vkDestroyPipelineLayout,
                "vkDestroyPipelineLayout");
        LOAD_DEVICE(vkCreateComputePipelines, PFN_vkCreateComputePipelines,
                "vkCreateComputePipelines");
        LOAD_DEVICE(vkDestroyPipeline, PFN_vkDestroyPipeline, "vkDestroyPipeline");
        LOAD_DEVICE(vkCreateDescriptorPool, PFN_vkCreateDescriptorPool, "vkCreateDescriptorPool");
        LOAD_DEVICE(vkDestroyDescriptorPool, PFN_vkDestroyDescriptorPool,
                "vkDestroyDescriptorPool");
        LOAD_DEVICE(vkAllocateDescriptorSets, PFN_vkAllocateDescriptorSets,
                "vkAllocateDescriptorSets");
        LOAD_DEVICE(vkUpdateDescriptorSets, PFN_vkUpdateDescriptorSets, "vkUpdateDescriptorSets");
        LOAD_DEVICE(vkCreateBuffer, PFN_vkCreateBuffer, "vkCreateBuffer");
        LOAD_DEVICE(vkDestroyBuffer, PFN_vkDestroyBuffer, "vkDestroyBuffer");
        LOAD_DEVICE(vkGetBufferMemoryRequirements, PFN_vkGetBufferMemoryRequirements,
                "vkGetBufferMemoryRequirements");
        LOAD_DEVICE(vkAllocateMemory, PFN_vkAllocateMemory, "vkAllocateMemory");
        LOAD_DEVICE(vkFreeMemory, PFN_vkFreeMemory, "vkFreeMemory");
        LOAD_DEVICE(vkBindBufferMemory, PFN_vkBindBufferMemory, "vkBindBufferMemory");
        LOAD_DEVICE(vkMapMemory, PFN_vkMapMemory, "vkMapMemory");
        LOAD_DEVICE(vkUnmapMemory, PFN_vkUnmapMemory, "vkUnmapMemory");
        LOAD_DEVICE(vkFlushMappedMemoryRanges, PFN_vkFlushMappedMemoryRanges,
                "vkFlushMappedMemoryRanges");
        LOAD_DEVICE(vkInvalidateMappedMemoryRanges, PFN_vkInvalidateMappedMemoryRanges,
                "vkInvalidateMappedMemoryRanges");
        LOAD_DEVICE(vkCreateCommandPool, PFN_vkCreateCommandPool, "vkCreateCommandPool");
        LOAD_DEVICE(vkDestroyCommandPool, PFN_vkDestroyCommandPool, "vkDestroyCommandPool");
        LOAD_DEVICE(vkAllocateCommandBuffers, PFN_vkAllocateCommandBuffers,
                "vkAllocateCommandBuffers");
        LOAD_DEVICE(vkResetCommandBuffer, PFN_vkResetCommandBuffer, "vkResetCommandBuffer");
        LOAD_DEVICE(vkBeginCommandBuffer, PFN_vkBeginCommandBuffer, "vkBeginCommandBuffer");
        LOAD_DEVICE(vkCmdBindPipeline, PFN_vkCmdBindPipeline, "vkCmdBindPipeline");
        LOAD_DEVICE(vkCmdBindDescriptorSets, PFN_vkCmdBindDescriptorSets,
                "vkCmdBindDescriptorSets");
        LOAD_DEVICE(vkCmdPushConstants, PFN_vkCmdPushConstants, "vkCmdPushConstants");
        LOAD_DEVICE(vkCmdDispatch, PFN_vkCmdDispatch, "vkCmdDispatch");
        LOAD_DEVICE(vkCmdPipelineBarrier, PFN_vkCmdPipelineBarrier, "vkCmdPipelineBarrier");
        LOAD_DEVICE(vkEndCommandBuffer, PFN_vkEndCommandBuffer, "vkEndCommandBuffer");
        LOAD_DEVICE(vkCreateFence, PFN_vkCreateFence, "vkCreateFence");
        LOAD_DEVICE(vkDestroyFence, PFN_vkDestroyFence, "vkDestroyFence");
        LOAD_DEVICE(vkResetFences, PFN_vkResetFences, "vkResetFences");
        LOAD_DEVICE(vkWaitForFences, PFN_vkWaitForFences, "vkWaitForFences");
        LOAD_DEVICE(vkQueueSubmit, PFN_vkQueueSubmit, "vkQueueSubmit");
#undef LOAD_DEVICE
        api_.vkGetDeviceQueue(device_, queueFamily_, 0, &queue_);
        return queue_ != VK_NULL_HANDLE ? true : fail("Fila Vulkancompute indisponível");
    }

    bool createPipeline() {
        VkShaderModuleCreateInfo shaderInfo{};
        shaderInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        shaderInfo.codeSize = shaderWords_.size() * sizeof(uint32_t);
        shaderInfo.pCode = shaderWords_.data();
        if (!check(api_.vkCreateShaderModule(device_, &shaderInfo, nullptr, &shaderModule_),
                   "vkCreateShaderModule")) {
            return false;
        }

        VkDescriptorSetLayoutBinding bindings[2]{};
        for (uint32_t i = 0; i < 2; ++i) {
            bindings[i].binding = i;
            bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            bindings[i].descriptorCount = 1;
            bindings[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        }
        VkDescriptorSetLayoutCreateInfo setLayoutInfo{};
        setLayoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        setLayoutInfo.bindingCount = 2;
        setLayoutInfo.pBindings = bindings;
        if (!check(api_.vkCreateDescriptorSetLayout(device_, &setLayoutInfo, nullptr,
                   &descriptorSetLayout_), "vkCreateDescriptorSetLayout")) {
            return false;
        }

        VkPushConstantRange pushConstant{};
        pushConstant.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        pushConstant.offset = 0;
        pushConstant.size = sizeof(uint32_t);
        VkPipelineLayoutCreateInfo pipelineLayoutInfo{};
        pipelineLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        pipelineLayoutInfo.setLayoutCount = 1;
        pipelineLayoutInfo.pSetLayouts = &descriptorSetLayout_;
        pipelineLayoutInfo.pushConstantRangeCount = 1;
        pipelineLayoutInfo.pPushConstantRanges = &pushConstant;
        if (!check(api_.vkCreatePipelineLayout(device_, &pipelineLayoutInfo, nullptr,
                   &pipelineLayout_), "vkCreatePipelineLayout")) {
            return false;
        }

        VkComputePipelineCreateInfo pipelineInfo{};
        pipelineInfo.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
        pipelineInfo.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        pipelineInfo.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        pipelineInfo.stage.module = shaderModule_;
        pipelineInfo.stage.pName = "main";
        pipelineInfo.layout = pipelineLayout_;
        return check(api_.vkCreateComputePipelines(device_, VK_NULL_HANDLE, 1,
                &pipelineInfo, nullptr, &pipeline_), "vkCreateComputePipelines");
    }

    bool findMemoryType(uint32_t typeBits, VkMemoryPropertyFlags required,
            uint32_t* result) {
        VkPhysicalDeviceMemoryProperties properties{};
        api_.vkGetPhysicalDeviceMemoryProperties(physicalDevice_, &properties);
        for (uint32_t i = 0; i < properties.memoryTypeCount; ++i) {
            if ((typeBits & (1u << i)) != 0
                    && (properties.memoryTypes[i].propertyFlags & required) == required) {
                *result = i;
                return true;
            }
        }
        return false;
    }

    bool createBuffer(VkBuffer* buffer, VkDeviceMemory* memory, void** mapped,
            bool* coherent) {
        VkBufferCreateInfo bufferInfo{};
        bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bufferInfo.size = bufferSize_;
        bufferInfo.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        if (!check(api_.vkCreateBuffer(device_, &bufferInfo, nullptr, buffer),
                   "vkCreateBuffer")) {
            return false;
        }
        VkMemoryRequirements requirements{};
        api_.vkGetBufferMemoryRequirements(device_, *buffer, &requirements);
        uint32_t memoryType = 0;
        *coherent = true;
        if (!findMemoryType(requirements.memoryTypeBits,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                &memoryType)) {
            *coherent = false;
            if (!findMemoryType(requirements.memoryTypeBits,
                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT, &memoryType)) {
                return fail("Nenhuma memória Vulkan host-visible encontrada");
            }
        }
        VkMemoryAllocateInfo allocateInfo{};
        allocateInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        allocateInfo.allocationSize = requirements.size;
        allocateInfo.memoryTypeIndex = memoryType;
        if (!check(api_.vkAllocateMemory(device_, &allocateInfo, nullptr, memory),
                   "vkAllocateMemory")
                || !check(api_.vkBindBufferMemory(device_, *buffer, *memory, 0),
                        "vkBindBufferMemory")
                || !check(api_.vkMapMemory(device_, *memory, 0, requirements.size, 0, mapped),
                        "vkMapMemory")) {
            return false;
        }
        return true;
    }

    bool createBuffers() {
        return createBuffer(&inputBuffer_, &inputMemory_, &inputMapped_, &inputCoherent_)
                && createBuffer(&outputBuffer_, &outputMemory_, &outputMapped_,
                        &outputCoherent_);
    }

    bool flushInput() {
        if (inputCoherent_) {
            return true;
        }
        VkMappedMemoryRange range{};
        range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
        range.memory = inputMemory_;
        range.offset = 0;
        range.size = VK_WHOLE_SIZE;
        return check(api_.vkFlushMappedMemoryRanges(device_, 1, &range),
                "vkFlushMappedMemoryRanges");
    }

    bool invalidateOutput() {
        if (outputCoherent_) {
            return true;
        }
        VkMappedMemoryRange range{};
        range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
        range.memory = outputMemory_;
        range.offset = 0;
        range.size = VK_WHOLE_SIZE;
        return check(api_.vkInvalidateMappedMemoryRanges(device_, 1, &range),
                "vkInvalidateMappedMemoryRanges");
    }

    bool createDescriptors() {
        VkDescriptorPoolSize poolSize{};
        poolSize.type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        poolSize.descriptorCount = 2;
        VkDescriptorPoolCreateInfo poolInfo{};
        poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        poolInfo.maxSets = 1;
        poolInfo.poolSizeCount = 1;
        poolInfo.pPoolSizes = &poolSize;
        if (!check(api_.vkCreateDescriptorPool(device_, &poolInfo, nullptr, &descriptorPool_),
                   "vkCreateDescriptorPool")) {
            return false;
        }
        VkDescriptorSetAllocateInfo allocateInfo{};
        allocateInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        allocateInfo.descriptorPool = descriptorPool_;
        allocateInfo.descriptorSetCount = 1;
        allocateInfo.pSetLayouts = &descriptorSetLayout_;
        if (!check(api_.vkAllocateDescriptorSets(device_, &allocateInfo, &descriptorSet_),
                   "vkAllocateDescriptorSets")) {
            return false;
        }

        VkDescriptorBufferInfo inputInfo{};
        inputInfo.buffer = inputBuffer_;
        inputInfo.offset = 0;
        inputInfo.range = bufferSize_;
        VkDescriptorBufferInfo outputInfo{};
        outputInfo.buffer = outputBuffer_;
        outputInfo.offset = 0;
        outputInfo.range = bufferSize_;
        VkWriteDescriptorSet writes[2]{};
        for (uint32_t i = 0; i < 2; ++i) {
            writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[i].dstSet = descriptorSet_;
            writes[i].dstBinding = i;
            writes[i].descriptorCount = 1;
            writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        }
        writes[0].pBufferInfo = &inputInfo;
        writes[1].pBufferInfo = &outputInfo;
        api_.vkUpdateDescriptorSets(device_, 2, writes, 0, nullptr);
        return true;
    }

    bool createCommandObjects() {
        VkCommandPoolCreateInfo poolInfo{};
        poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        poolInfo.queueFamilyIndex = queueFamily_;
        if (!check(api_.vkCreateCommandPool(device_, &poolInfo, nullptr, &commandPool_),
                   "vkCreateCommandPool")) {
            return false;
        }
        VkCommandBufferAllocateInfo allocateInfo{};
        allocateInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        allocateInfo.commandPool = commandPool_;
        allocateInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocateInfo.commandBufferCount = 1;
        if (!check(api_.vkAllocateCommandBuffers(device_, &allocateInfo, &commandBuffer_),
                   "vkAllocateCommandBuffers")) {
            return false;
        }
        VkFenceCreateInfo fenceInfo{};
        fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        return check(api_.vkCreateFence(device_, &fenceInfo, nullptr, &fence_),
                "vkCreateFence");
    }

    void cleanup() {
        if (device_ != VK_NULL_HANDLE) {
            if (api_.vkDeviceWaitIdle != nullptr) {
                api_.vkDeviceWaitIdle(device_);
            }
            if (inputMapped_ != nullptr && api_.vkUnmapMemory != nullptr) {
                api_.vkUnmapMemory(device_, inputMemory_);
                inputMapped_ = nullptr;
            }
            if (outputMapped_ != nullptr && api_.vkUnmapMemory != nullptr) {
                api_.vkUnmapMemory(device_, outputMemory_);
                outputMapped_ = nullptr;
            }
            if (fence_ != VK_NULL_HANDLE && api_.vkDestroyFence != nullptr) {
                api_.vkDestroyFence(device_, fence_, nullptr);
                fence_ = VK_NULL_HANDLE;
            }
            if (commandPool_ != VK_NULL_HANDLE && api_.vkDestroyCommandPool != nullptr) {
                api_.vkDestroyCommandPool(device_, commandPool_, nullptr);
                commandPool_ = VK_NULL_HANDLE;
                commandBuffer_ = VK_NULL_HANDLE;
            }
            if (descriptorPool_ != VK_NULL_HANDLE && api_.vkDestroyDescriptorPool != nullptr) {
                api_.vkDestroyDescriptorPool(device_, descriptorPool_, nullptr);
                descriptorPool_ = VK_NULL_HANDLE;
            }
            if (pipeline_ != VK_NULL_HANDLE && api_.vkDestroyPipeline != nullptr) {
                api_.vkDestroyPipeline(device_, pipeline_, nullptr);
                pipeline_ = VK_NULL_HANDLE;
            }
            if (pipelineLayout_ != VK_NULL_HANDLE && api_.vkDestroyPipelineLayout != nullptr) {
                api_.vkDestroyPipelineLayout(device_, pipelineLayout_, nullptr);
                pipelineLayout_ = VK_NULL_HANDLE;
            }
            if (descriptorSetLayout_ != VK_NULL_HANDLE
                    && api_.vkDestroyDescriptorSetLayout != nullptr) {
                api_.vkDestroyDescriptorSetLayout(device_, descriptorSetLayout_, nullptr);
                descriptorSetLayout_ = VK_NULL_HANDLE;
            }
            if (shaderModule_ != VK_NULL_HANDLE && api_.vkDestroyShaderModule != nullptr) {
                api_.vkDestroyShaderModule(device_, shaderModule_, nullptr);
                shaderModule_ = VK_NULL_HANDLE;
            }
            if (inputBuffer_ != VK_NULL_HANDLE && api_.vkDestroyBuffer != nullptr) {
                api_.vkDestroyBuffer(device_, inputBuffer_, nullptr);
                inputBuffer_ = VK_NULL_HANDLE;
            }
            if (outputBuffer_ != VK_NULL_HANDLE && api_.vkDestroyBuffer != nullptr) {
                api_.vkDestroyBuffer(device_, outputBuffer_, nullptr);
                outputBuffer_ = VK_NULL_HANDLE;
            }
            if (inputMemory_ != VK_NULL_HANDLE && api_.vkFreeMemory != nullptr) {
                api_.vkFreeMemory(device_, inputMemory_, nullptr);
                inputMemory_ = VK_NULL_HANDLE;
            }
            if (outputMemory_ != VK_NULL_HANDLE && api_.vkFreeMemory != nullptr) {
                api_.vkFreeMemory(device_, outputMemory_, nullptr);
                outputMemory_ = VK_NULL_HANDLE;
            }
            if (api_.vkDestroyDevice != nullptr) {
                api_.vkDestroyDevice(device_, nullptr);
            }
            device_ = VK_NULL_HANDLE;
        }
        if (instance_ != VK_NULL_HANDLE && api_.vkDestroyInstance != nullptr) {
            api_.vkDestroyInstance(instance_, nullptr);
            instance_ = VK_NULL_HANDLE;
        }
        if (library_ != nullptr) {
            dlclose(library_);
            library_ = nullptr;
        }
        initialized_ = false;
    }

    VulkanApi api_{};
    void* library_ = nullptr;
    VkInstance instance_ = VK_NULL_HANDLE;
    VkPhysicalDevice physicalDevice_ = VK_NULL_HANDLE;
    VkDevice device_ = VK_NULL_HANDLE;
    VkQueue queue_ = VK_NULL_HANDLE;
    uint32_t queueFamily_ = 0;
    std::string deviceName_;
    std::string error_;

    size_t maxFrames_ = 0;
    VkDeviceSize bufferSize_ = 0;
    std::vector<uint32_t> shaderWords_;
    bool initialized_ = false;

    VkShaderModule shaderModule_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout descriptorSetLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout_ = VK_NULL_HANDLE;
    VkPipeline pipeline_ = VK_NULL_HANDLE;
    VkDescriptorPool descriptorPool_ = VK_NULL_HANDLE;
    VkDescriptorSet descriptorSet_ = VK_NULL_HANDLE;
    VkBuffer inputBuffer_ = VK_NULL_HANDLE;
    VkBuffer outputBuffer_ = VK_NULL_HANDLE;
    VkDeviceMemory inputMemory_ = VK_NULL_HANDLE;
    VkDeviceMemory outputMemory_ = VK_NULL_HANDLE;
    void* inputMapped_ = nullptr;
    void* outputMapped_ = nullptr;
    bool inputCoherent_ = true;
    bool outputCoherent_ = true;
    VkCommandPool commandPool_ = VK_NULL_HANDLE;
    VkCommandBuffer commandBuffer_ = VK_NULL_HANDLE;
    VkFence fence_ = VK_NULL_HANDLE;
};

class WaveProcessorImpl {
public:
    WaveProcessorImpl(int maxFrames, const std::vector<uint8_t>& shader) {
        if (!shader.empty()) {
            std::unique_ptr<VulkanInverter> candidate(new VulkanInverter());
            if (candidate->initialize(maxFrames, shader)) {
                gpu_ = std::move(candidate);
                detail_ = "GPU: " + gpu_->deviceName();
            } else {
                detail_ = candidate->error().empty() ? "Vulkan indisponível; CPU ativo"
                        : candidate->error() + "; CPU ativo";
                LOGW("Vulkan init failed; using CPU: %s", detail_.c_str());
            }
        } else {
            detail_ = "Shader Vulkan ausente; CPU ativo";
        }
    }

    int process(const int16_t* input, int16_t* output, uint32_t count) {
        if (gpu_ != nullptr && gpu_->process(input, output, count)) {
            return 1;
        }
        if (gpu_ != nullptr) {
            detail_ = gpu_->error().empty() ? "Falha Vulkan; CPU ativo"
                    : gpu_->error() + "; CPU ativo";
            LOGW("Vulkan processing failed; switching to CPU: %s", detail_.c_str());
            gpu_.reset();
        }
        onda::invertCpu(input, output, count);
        return 0;
    }

    const char* backend() const {
        return gpu_ == nullptr ? "CPU" : "Vulkan GPU";
    }

    const std::string& detail() const {
        return detail_;
    }

private:
    std::unique_ptr<VulkanInverter> gpu_;
    std::string detail_ = "CPU ativo";
};

WaveProcessorImpl* fromHandle(jlong handle) {
    return reinterpret_cast<WaveProcessorImpl*>(static_cast<intptr_t>(handle));
}

} // namespace

extern "C" {

JNIEXPORT jlong JNICALL
Java_com_enzo_reversewave_WaveProcessor_nativeCreate(JNIEnv* env, jobject,
        jint maxFrames, jbyteArray shaderSpirv) {
    if (maxFrames <= 0 || maxFrames > 1024 * 1024) {
        return 0;
    }
    try {
        std::vector<uint8_t> shader;
        if (shaderSpirv != nullptr) {
            jsize size = env->GetArrayLength(shaderSpirv);
            shader.resize(static_cast<size_t>(size));
            if (size > 0) {
                env->GetByteArrayRegion(shaderSpirv, 0, size,
                        reinterpret_cast<jbyte*>(shader.data()));
                if (env->ExceptionCheck()) {
                    return 0;
                }
            }
        }
        return static_cast<jlong>(reinterpret_cast<intptr_t>(
                new WaveProcessorImpl(maxFrames, shader)));
    } catch (const std::exception& error) {
        LOGE("nativeCreate exception: %s", error.what());
        return 0;
    } catch (...) {
        LOGE("nativeCreate unknown exception");
        return 0;
    }
}

JNIEXPORT void JNICALL
Java_com_enzo_reversewave_WaveProcessor_nativeDestroy(JNIEnv*, jobject, jlong handle) {
    delete fromHandle(handle);
}

JNIEXPORT jint JNICALL
Java_com_enzo_reversewave_WaveProcessor_nativeProcess(JNIEnv* env, jobject, jlong handle,
        jshortArray input, jshortArray output, jint count) {
    WaveProcessorImpl* processor = fromHandle(handle);
    if (processor == nullptr || input == nullptr || output == nullptr || count < 0
            || count > env->GetArrayLength(input) || count > env->GetArrayLength(output)) {
        return 0;
    }
    jshort* inputData = env->GetShortArrayElements(input, nullptr);
    jshort* outputData = env->GetShortArrayElements(output, nullptr);
    if (inputData == nullptr || outputData == nullptr) {
        if (inputData != nullptr) env->ReleaseShortArrayElements(input, inputData, JNI_ABORT);
        if (outputData != nullptr) env->ReleaseShortArrayElements(output, outputData, JNI_ABORT);
        return 0;
    }
    int result = processor->process(reinterpret_cast<const int16_t*>(inputData),
            reinterpret_cast<int16_t*>(outputData), static_cast<uint32_t>(count));
    env->ReleaseShortArrayElements(input, inputData, JNI_ABORT);
    env->ReleaseShortArrayElements(output, outputData, 0);
    return result;
}

JNIEXPORT jstring JNICALL
Java_com_enzo_reversewave_WaveProcessor_nativeBackend(JNIEnv* env, jobject, jlong handle) {
    WaveProcessorImpl* processor = fromHandle(handle);
    return env->NewStringUTF(processor == nullptr ? "CPU" : processor->backend());
}

JNIEXPORT jstring JNICALL
Java_com_enzo_reversewave_WaveProcessor_nativeDetail(JNIEnv* env, jobject, jlong handle) {
    WaveProcessorImpl* processor = fromHandle(handle);
    return env->NewStringUTF(processor == nullptr ? "CPU ativo" : processor->detail().c_str());
}

} // extern "C"
