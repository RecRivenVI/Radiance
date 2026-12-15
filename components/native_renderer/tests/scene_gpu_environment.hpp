#pragma once
struct Buffer {
    VkBuffer handle{};
    VmaAllocation allocation{};
    void *mapped{};
    VkDeviceAddress address{};
};
struct Environment {
    VkInstance instance{};
    VkPhysicalDevice physical{};
    VkDevice device{};
    VkQueue queue{};
    uint32_t family{};
    uint32_t timestampBits{};
    float timestampPeriod{};
    uint64_t scratchAlignment{};
    VmaAllocator allocator{};
    VkCommandPool pool{};
    VkSemaphore timeline{}, binary{};
    VkQueryPool sizes{}, timestamps{};
    std::shared_ptr<vk::StagingRing> ring;
    std::vector<Buffer> buffers;
    std::vector<VkAccelerationStructureKHR> structures;
    ~Environment() {
        if (device) {
            // Even a failed assertion must not destroy a recorded source before completion.
            vkDeviceWaitIdle(device);
            ring.reset();
            for (auto structure : structures) vkDestroyAccelerationStructureKHR(device, structure, nullptr);
            for (const auto &buffer : buffers) vmaDestroyBuffer(allocator, buffer.handle, buffer.allocation);
            if (sizes) vkDestroyQueryPool(device, sizes, nullptr);
            if (timestamps) vkDestroyQueryPool(device, timestamps, nullptr);
            if (timeline) vkDestroySemaphore(device, timeline, nullptr);
            if (binary) vkDestroySemaphore(device, binary, nullptr);
            if (pool) vkDestroyCommandPool(device, pool, nullptr);
            if (allocator) vmaDestroyAllocator(allocator);
            vkDestroyDevice(device, nullptr);
        }
        if (instance) vkDestroyInstance(instance, nullptr);
    }
    bool initialize(bool rayTracing = false, bool uiMrt = false, bool synchronization2 = false) {
        check(volkInitialize());
        VkApplicationInfo application{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        application.apiVersion = VK_API_VERSION_1_3;
        VkInstanceCreateInfo info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        info.pApplicationInfo = &application;
        check(vkCreateInstance(&info, nullptr, &instance));
        volkLoadInstance(instance);
        uint32_t count = 0;
        check(vkEnumeratePhysicalDevices(instance, &count, nullptr));
        std::vector<VkPhysicalDevice> devices(count);
        check(vkEnumeratePhysicalDevices(instance, &count, devices.data()));
        VkPhysicalDeviceVulkan12Features features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
        VkPhysicalDeviceAccelerationStructureFeaturesKHR acceleration{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR};
        VkPhysicalDeviceRayTracingPipelineFeaturesKHR ray{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_FEATURES_KHR};
        acceleration.pNext = rayTracing ? &ray : nullptr;
        VkPhysicalDeviceVulkan13Features modern{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES, &acceleration};
        features.pNext = &modern;
        for (auto candidate : devices) {
            VkPhysicalDeviceFeatures2 query{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &features};
            vkGetPhysicalDeviceFeatures2(candidate, &query);
            if (!features.timelineSemaphore || !features.bufferDeviceAddress || !acceleration.accelerationStructure ||
                (uiMrt && !modern.shaderDemoteToHelperInvocation) || (rayTracing && !ray.rayTracingPipeline) ||
                (synchronization2 && !modern.synchronization2))
                continue;
            vkGetPhysicalDeviceQueueFamilyProperties(candidate, &count, nullptr);
            std::vector<VkQueueFamilyProperties> families(count);
            vkGetPhysicalDeviceQueueFamilyProperties(candidate, &count, families.data());
            for (uint32_t i = 0; i < count; ++i)
                if ((families[i].queueFlags & (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT)) ==
                        (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT) &&
                    families[i].timestampValidBits) {
                    physical = candidate;
                    family = i;
                    timestampBits = families[i].timestampValidBits;
                    break;
                }
            if (physical) break;
        }
        if (!physical) return false;
        const auto demote = modern.shaderDemoteToHelperInvocation;
        modern = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES, &acceleration};
        modern.shaderDemoteToHelperInvocation = demote;
        modern.synchronization2 = synchronization2;
        features = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, &modern};
        features.timelineSemaphore = features.bufferDeviceAddress = VK_TRUE;
        VkPhysicalDeviceFeatures basic{};
        vkGetPhysicalDeviceFeatures(physical, &basic);
        if (!basic.shaderFloat64 || !basic.shaderStorageImageExtendedFormats || (uiMrt && !basic.independentBlend))
            return false;
        const auto independentBlend = basic.independentBlend;
        basic = {};
        basic.shaderFloat64 = VK_TRUE;
        basic.independentBlend = independentBlend;
        basic.shaderStorageImageExtendedFormats = VK_TRUE;
        acceleration = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR};
        acceleration.accelerationStructure = VK_TRUE;
        if (rayTracing) {
            ray = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_FEATURES_KHR};
            ray.rayTracingPipeline = VK_TRUE;
            acceleration.pNext = &ray;
        }
        const float priority = 1;
        VkDeviceQueueCreateInfo queueInfo{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        queueInfo.queueFamilyIndex = family;
        queueInfo.queueCount = 1;
        queueInfo.pQueuePriorities = &priority;
        const char *extensions[]{VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME,
                                 VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME, VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME,
                                 VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME};
        VkDeviceCreateInfo deviceInfo{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &features};
        deviceInfo.queueCreateInfoCount = 1;
        deviceInfo.pQueueCreateInfos = &queueInfo;
        deviceInfo.enabledExtensionCount = rayTracing ? 4u : 3u;
        deviceInfo.ppEnabledExtensionNames = extensions;
        deviceInfo.pEnabledFeatures = &basic;
        check(vkCreateDevice(physical, &deviceInfo, nullptr, &device));
        volkLoadDevice(device);
        vkGetDeviceQueue(device, family, 0, &queue);
        VkPhysicalDeviceAccelerationStructurePropertiesKHR asProperties{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR};
        VkPhysicalDeviceProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &asProperties};
        vkGetPhysicalDeviceProperties2(physical, &properties);
        timestampPeriod = properties.properties.limits.timestampPeriod;
        scratchAlignment = asProperties.minAccelerationStructureScratchOffsetAlignment;
        VmaVulkanFunctions functions{};
        VmaAllocatorCreateInfo allocatorInfo{};
        allocatorInfo.flags = VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT;
        allocatorInfo.instance = instance;
        allocatorInfo.physicalDevice = physical;
        allocatorInfo.device = device;
        allocatorInfo.vulkanApiVersion = VK_API_VERSION_1_2;
        check(vmaImportVulkanFunctionsFromVolk(&allocatorInfo, &functions));
        allocatorInfo.pVulkanFunctions = &functions;
        check(vmaCreateAllocator(&allocatorInfo, &allocator));
        ring = std::make_shared<vk::StagingRing>(
            allocator, device, std::max<VkDeviceSize>(256, properties.properties.limits.nonCoherentAtomSize));
        VkCommandPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        poolInfo.queueFamilyIndex = family;
        check(vkCreateCommandPool(device, &poolInfo, nullptr, &pool));
        VkSemaphoreTypeCreateInfo type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
        type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
        VkSemaphoreCreateInfo semaphoreInfo{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &type};
        check(vkCreateSemaphore(device, &semaphoreInfo, nullptr, &timeline));
        semaphoreInfo.pNext = nullptr;
        check(vkCreateSemaphore(device, &semaphoreInfo, nullptr, &binary));
        return true;
    }
    Buffer buffer(uint64_t bytes, VkBufferUsageFlags usage, bool host = false) {
        VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        info.size = bytes;
        info.usage = usage;
        VmaAllocationCreateInfo memory{};
        memory.usage = host ? VMA_MEMORY_USAGE_AUTO_PREFER_HOST : VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        if (host) memory.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT | VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT;
        Buffer result;
        VmaAllocationInfo allocation{};
        check(vmaCreateBuffer(allocator, &info, &memory, &result.handle, &result.allocation, &allocation));
        result.mapped = allocation.pMappedData;
        if (usage & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT) {
            VkBufferDeviceAddressInfo address{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
            address.buffer = result.handle;
            result.address = vkGetBufferDeviceAddress(device, &address);
        }
        buffers.push_back(result);
        return result;
    }
    VkCommandBuffer begin() {
        VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        allocate.commandPool = pool;
        allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocate.commandBufferCount = 1;
        VkCommandBuffer command;
        check(vkAllocateCommandBuffers(device, &allocate, &command));
        VkCommandBufferBeginInfo info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        check(vkBeginCommandBuffer(command, &info));
        return command;
    }
    void submit(VkCommandBuffer command, uint64_t value, bool signalBinary = false, bool waitBinary = false) {
        if (value <= 2) {
            VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
            vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0,
                                 nullptr, 0, nullptr);
        }
        check(vkEndCommandBuffer(command));
        VkPipelineStageFlags stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &command;
        if (signalBinary) {
            submit.signalSemaphoreCount = 1;
            submit.pSignalSemaphores = &binary;
        }
        if (waitBinary) {
            submit.waitSemaphoreCount = 1;
            submit.pWaitSemaphores = &binary;
            submit.pWaitDstStageMask = &stage;
        }
        vk::QueueSignalBatch completion({&submit, 1}, timeline, value);
        auto batches = completion.submissions();
        check(vkQueueSubmit(queue, uint32_t(batches.size()), batches.data(), VK_NULL_HANDLE));
        VkSemaphoreWaitInfo wait{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
        wait.semaphoreCount = 1;
        wait.pSemaphores = &timeline;
        wait.pValues = &value;
        check(vkWaitSemaphores(device, &wait, UINT64_MAX));
        uint64_t completed = 0;
        check(vkGetSemaphoreCounterValue(device, timeline, &completed));
        assert(completed >= value);
    }
    VkAccelerationStructureKHR
    acceleration(const Buffer &storage,
                 uint64_t bytes,
                 VkAccelerationStructureTypeKHR type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR) {
        VkAccelerationStructureCreateInfoKHR create{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
        create.buffer = storage.handle;
        create.size = bytes;
        create.type = type;
        VkAccelerationStructureKHR result;
        check(vkCreateAccelerationStructureKHR(device, &create, nullptr, &result));
        structures.push_back(result);
        return result;
    }
};
