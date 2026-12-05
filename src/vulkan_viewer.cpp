#include "vulkan_viewer.hpp"
#include "feature_info.hpp"

#include <SDL.h>
#include <SDL_vulkan.h>
#include <vulkan/vulkan.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

namespace chart {
namespace {

void check(VkResult result, const char* operation) {
    if (result != VK_SUCCESS) {
        throw std::runtime_error(std::string(operation) + " failed (VkResult " +
                                 std::to_string(result) + ")");
    }
}

template<class T>
T vk_struct(VkStructureType type) {
    T value{};
    value.sType = type;
    return value;
}

template<class T, class Query>
std::vector<T> enumerate(Query query, const char* operation) {
    for (;;) {
        std::uint32_t count{};
        check(query(&count, static_cast<T*>(nullptr)), operation);
        if (!count) {
            return {};
        }
        std::vector<T> result(count);
        const auto status = query(&count, result.data());
        if (status == VK_INCOMPLETE) {
            continue;
        }
        check(status, operation);
        result.resize(count);
        return result;
    }
}

std::uint32_t draw_count(std::size_t count) {
    if (count > std::numeric_limits<std::uint32_t>::max()) {
        throw std::runtime_error("Chart exceeds Vulkan's draw count limit");
    }
    return static_cast<std::uint32_t>(count);
}

struct PushConstants {
    std::array<float, 2> center;
    std::array<float, 2> world_to_clip;
    std::array<float, 2> pixel_to_clip;
    float scale_denominator;
    float pixel_ratio;
    std::uint32_t srgb_attachment;
};

static_assert(sizeof(PushConstants) == 36);
constexpr VkShaderStageFlags push_stages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

struct Buffer {
    VkBuffer handle{};
    VkDeviceMemory memory{};

    void destroy(VkDevice device) {
        vkDestroyBuffer(device, handle, nullptr);
        vkFreeMemory(device, memory, nullptr);
        *this = {};
    }
};

struct FamilyIndices {
    std::uint32_t graphics{VK_QUEUE_FAMILY_IGNORED};
    std::uint32_t present{VK_QUEUE_FAMILY_IGNORED};

    bool valid() const {
        return graphics != VK_QUEUE_FAMILY_IGNORED && present != VK_QUEUE_FAMILY_IGNORED;
    }
};

struct SwapImage {
    VkImageView view{};
    VkFramebuffer framebuffer{};
    VkSemaphore present_ready{};
};

float srgb_to_linear(float color) {
    return color <= 0.04045F ? color / 12.92F : std::pow((color + 0.055F) / 1.055F, 2.4F);
}

bool is_srgb(VkFormat format) {
    return format == VK_FORMAT_B8G8R8A8_SRGB || format == VK_FORMAT_R8G8B8A8_SRGB ||
           format == VK_FORMAT_A8B8G8R8_SRGB_PACK32;
}

std::string dialog_preview(std::string_view details) {
    constexpr std::size_t line_width = 68;
    constexpr int line_budget = 17;
    std::string message;
    for (int line = 0; line < line_budget && !details.empty(); ++line) {
        const auto newline = details.find('\n');
        auto count = std::min({newline, line_width, details.size()});
        if (count == line_width && count < details.size() && newline > count) {
            if (const auto space = details.rfind(' ', count); space != details.npos && space > line_width / 2) {
                count = space;
            } else {
                while ((static_cast<unsigned char>(details[count]) & 0xc0U) == 0x80U) {
                    --count;
                }
            }
        }
        message.append(details.substr(0, count));
        message += '\n';
        details.remove_prefix(count);
        if (details.starts_with(' ') || details.starts_with('\n')) {
            details.remove_prefix(1);
        }
    }
    if (!details.empty()) {
        message += "Copy details for the complete record.";
    }
    return message;
}

class Viewer {
public:
    Viewer(const RenderScene& scene, const ViewerOptions& options)
        : scene_(scene), options_(options) {}

    Viewer(const Viewer&) = delete;
    Viewer& operator=(const Viewer&) = delete;

    ~Viewer() {
        if (device_) {
            vkDeviceWaitIdle(device_);
            destroy_swapchain();
            vkDestroySampler(device_, atlas_sampler_, nullptr);
            vkDestroyImageView(device_, atlas_view_, nullptr);
            vkDestroyImage(device_, atlas_image_, nullptr);
            vkFreeMemory(device_, atlas_memory_, nullptr);
            vkDestroyPipelineLayout(device_, pipeline_layout_, nullptr);
            vkDestroyDescriptorPool(device_, descriptor_pool_, nullptr);
            vkDestroyDescriptorSetLayout(device_, descriptor_layout_, nullptr);
            triangle_buffer_.destroy(device_);
            line_buffer_.destroy(device_);
            symbol_buffer_.destroy(device_);
            vkDestroySemaphore(device_, image_available_, nullptr);
            vkDestroyFence(device_, frame_fence_, nullptr);
            vkDestroyCommandPool(device_, command_pool_, nullptr);
            vkDestroyDevice(device_, nullptr);
        }

        if (instance_) {
            vkDestroySurfaceKHR(instance_, surface_, nullptr);
            vkDestroyInstance(instance_, nullptr);
        }
        if (window_) {
            SDL_DestroyWindow(window_);
        }
        if (sdl_initialized_) {
            SDL_Quit();
        }
    }

    void initialize() {
        if (!scene_.symbols.empty() &&
            (scene_.atlas.width == 0 || scene_.atlas.height == 0 ||
             scene_.atlas.rgba.size() % 4U != 0 ||
             scene_.atlas.rgba.size() / 4U / scene_.atlas.width != scene_.atlas.height ||
             scene_.atlas.rgba.size() / 4U % scene_.atlas.width != 0)) {
            throw std::runtime_error("Chart symbol atlas has invalid RGBA dimensions");
        }
        if (options_.width == 0 || options_.height == 0 ||
            options_.width > static_cast<unsigned>(std::numeric_limits<int>::max()) ||
            options_.height > static_cast<unsigned>(std::numeric_limits<int>::max())) {
            throw std::runtime_error("Invalid viewer window size");
        }

        if (SDL_Init(SDL_INIT_VIDEO) != 0) {
            throw std::runtime_error(std::string("SDL video initialization failed: ") + SDL_GetError());
        }
        sdl_initialized_ = true;
        int width = static_cast<int>(options_.width);
        int height = static_cast<int>(options_.height);
        SDL_Rect desktop{};
        if (SDL_GetDisplayUsableBounds(0, &desktop) == 0) {
            width = std::min(width, std::max(240, desktop.w - 32));
            height = std::min(height, std::max(160, desktop.h - 48));
        }
        window_ = SDL_CreateWindow(options_.title.c_str(), SDL_WINDOWPOS_CENTERED,
                                   SDL_WINDOWPOS_CENTERED, width, height,
                                   SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
        if (!window_) {
            throw std::runtime_error(std::string("SDL Vulkan window creation failed: ") + SDL_GetError());
        }
        SDL_SetWindowMinimumSize(window_, 240, 160);
        create_instance();
        choose_device();
        create_device();
        create_commands();
        create_descriptors();
        upload_scene();
        fit_chart();
    }

    void run() {
        bool running = true;
        bool dirty = true;
        unsigned shown{};
        while (running) {
            if (dirty && !minimized_) {
                if (present()) {
                    ++shown;
                    if (options_.frames && shown >= options_.frames) {
                        return;
                    }
                    dirty = options_.frames != 0;
                }
            }

            SDL_Event event;
            if ((!dirty || minimized_) && SDL_WaitEvent(&event)) {
                handle_event(event, running, dirty);
            } else if (!dirty || minimized_) {
                throw std::runtime_error(std::string("SDL event wait failed: ") + SDL_GetError());
            }
            while (SDL_PollEvent(&event)) {
                handle_event(event, running, dirty);
            }
        }
    }

private:
    void create_instance() {
        unsigned extension_count{};
        if (!SDL_Vulkan_GetInstanceExtensions(window_, &extension_count, nullptr)) {
            throw std::runtime_error(std::string("SDL Vulkan extension query failed: ") + SDL_GetError());
        }
        std::vector<const char*> extensions(extension_count);
        if (!SDL_Vulkan_GetInstanceExtensions(window_, &extension_count, extensions.data())) {
            throw std::runtime_error(std::string("SDL Vulkan extension query failed: ") + SDL_GetError());
        }

        auto app = vk_struct<VkApplicationInfo>(VK_STRUCTURE_TYPE_APPLICATION_INFO);
        app.pApplicationName = "Chart Experiment 2";
        app.apiVersion = VK_API_VERSION_1_0;
        auto info = vk_struct<VkInstanceCreateInfo>(VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO);
        info.pApplicationInfo = &app;
        info.enabledExtensionCount = extension_count;
        info.ppEnabledExtensionNames = extensions.data();
        check(vkCreateInstance(&info, nullptr, &instance_), "Vulkan instance creation");
        if (!SDL_Vulkan_CreateSurface(window_, instance_, &surface_)) {
            throw std::runtime_error(std::string("SDL Vulkan surface creation failed: ") + SDL_GetError());
        }
    }

    FamilyIndices find_families(VkPhysicalDevice physical) const {
        std::uint32_t count{};
        vkGetPhysicalDeviceQueueFamilyProperties(physical, &count, nullptr);
        std::vector<VkQueueFamilyProperties> families(count);
        vkGetPhysicalDeviceQueueFamilyProperties(physical, &count, families.data());
        FamilyIndices result;
        for (std::uint32_t index = 0; index < count; ++index) {
            if (!families[index].queueCount) {
                continue;
            }
            const bool graphics = (families[index].queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0;
            VkBool32 present{};
            check(vkGetPhysicalDeviceSurfaceSupportKHR(physical, index, surface_, &present),
                  "Vulkan presentation queue query");
            if (graphics && present) {
                return {index, index};
            }
            if (graphics) {
                result.graphics = index;
            }
            if (present) {
                result.present = index;
            }
        }
        return result;
    }

    std::vector<VkSurfaceFormatKHR> surface_formats(VkPhysicalDevice physical) const {
        return enumerate<VkSurfaceFormatKHR>(
            [&](auto* count, auto* data) {
                return vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface_, count, data);
            }, "Vulkan surface format query");
    }

    void choose_device() {
        const auto devices = enumerate<VkPhysicalDevice>(
            [&](auto* count, auto* data) { return vkEnumeratePhysicalDevices(instance_, count, data); },
            "Vulkan physical device query");
        int best_score{};
        for (const auto physical : devices) {
            VkPhysicalDeviceProperties properties{};
            vkGetPhysicalDeviceProperties(physical, &properties);
            if (!scene_.symbols.empty() &&
                std::max(scene_.atlas.width, scene_.atlas.height) > properties.limits.maxImageDimension2D) {
                continue;
            }
            const auto extensions = enumerate<VkExtensionProperties>(
                [&](auto* count, auto* data) {
                    return vkEnumerateDeviceExtensionProperties(physical, nullptr, count, data);
                }, "Vulkan device extension query");
            const bool swapchain = std::ranges::any_of(extensions, [](const auto& extension) {
                return std::string_view(extension.extensionName) == VK_KHR_SWAPCHAIN_EXTENSION_NAME;
            });
            if (!swapchain) {
                continue;
            }
            const auto families = find_families(physical);
            if (!families.valid() || surface_formats(physical).empty()) {
                continue;
            }
            int score = 1;
            if (properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) {
                score = 4;
            } else if (properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) {
                score = 3;
            } else if (properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU) {
                score = 2;
            }
            if (score > best_score) {
                best_score = score;
                physical_ = physical;
                families_ = families;
                properties_ = properties;
            }
        }

        if (!physical_) {
            throw std::runtime_error("No Vulkan device supports presentation and the chart atlas size");
        }
        vkGetPhysicalDeviceMemoryProperties(physical_, &memory_properties_);
        std::cerr << "Vulkan device: " << properties_.deviceName << '\n';
    }

    void create_device() {
        const float priority = 1.0F;
        const std::array indices{families_.graphics, families_.present};
        std::array<VkDeviceQueueCreateInfo, 2> queues{};
        const std::uint32_t queue_count = indices[0] == indices[1] ? 1U : 2U;
        for (std::uint32_t index = 0; index < queue_count; ++index) {
            auto& queue = queues[index];
            queue.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
            queue.queueFamilyIndex = indices[index];
            queue.queueCount = 1;
            queue.pQueuePriorities = &priority;
        }
        const char* swapchain = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
        auto info = vk_struct<VkDeviceCreateInfo>(VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO);
        info.queueCreateInfoCount = queue_count;
        info.pQueueCreateInfos = queues.data();
        info.enabledExtensionCount = 1;
        info.ppEnabledExtensionNames = &swapchain;
        check(vkCreateDevice(physical_, &info, nullptr, &device_), "Vulkan device creation");
        vkGetDeviceQueue(device_, families_.graphics, 0, &graphics_queue_);
        vkGetDeviceQueue(device_, families_.present, 0, &present_queue_);
    }

    void create_commands() {
        auto pool = vk_struct<VkCommandPoolCreateInfo>(VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO);
        pool.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        pool.queueFamilyIndex = families_.graphics;
        check(vkCreateCommandPool(device_, &pool, nullptr, &command_pool_),
              "Vulkan command pool creation");
        auto command = vk_struct<VkCommandBufferAllocateInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO);
        command.commandPool = command_pool_;
        command.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        command.commandBufferCount = 1;
        check(vkAllocateCommandBuffers(device_, &command, &command_), "Vulkan command buffer allocation");
        auto fence = vk_struct<VkFenceCreateInfo>(VK_STRUCTURE_TYPE_FENCE_CREATE_INFO);
        fence.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        check(vkCreateFence(device_, &fence, nullptr, &frame_fence_), "Vulkan frame fence creation");
        auto semaphore = vk_struct<VkSemaphoreCreateInfo>(VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO);
        check(vkCreateSemaphore(device_, &semaphore, nullptr, &image_available_),
              "Vulkan acquire semaphore creation");
    }

    void create_descriptors() {
        VkDescriptorSetLayoutBinding binding{};
        binding.binding = 0;
        binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        binding.descriptorCount = 1;
        binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        auto layout = vk_struct<VkDescriptorSetLayoutCreateInfo>(
            VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO);
        layout.bindingCount = 1;
        layout.pBindings = &binding;
        check(vkCreateDescriptorSetLayout(device_, &layout, nullptr, &descriptor_layout_),
              "Vulkan descriptor layout creation");

        const VkPushConstantRange push_range{push_stages, 0, sizeof(PushConstants)};
        auto pipeline_layout = vk_struct<VkPipelineLayoutCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO);
        pipeline_layout.setLayoutCount = 1;
        pipeline_layout.pSetLayouts = &descriptor_layout_;
        pipeline_layout.pushConstantRangeCount = 1;
        pipeline_layout.pPushConstantRanges = &push_range;
        check(vkCreatePipelineLayout(device_, &pipeline_layout, nullptr, &pipeline_layout_),
              "Vulkan pipeline layout creation");

        if (scene_.symbols.empty()) {
            return;
        }
        const VkDescriptorPoolSize pool_size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1};
        auto pool = vk_struct<VkDescriptorPoolCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO);
        pool.maxSets = 1;
        pool.poolSizeCount = 1;
        pool.pPoolSizes = &pool_size;
        check(vkCreateDescriptorPool(device_, &pool, nullptr, &descriptor_pool_),
              "Vulkan descriptor pool creation");
        auto descriptor = vk_struct<VkDescriptorSetAllocateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO);
        descriptor.descriptorPool = descriptor_pool_;
        descriptor.descriptorSetCount = 1;
        descriptor.pSetLayouts = &descriptor_layout_;
        check(vkAllocateDescriptorSets(device_, &descriptor, &atlas_descriptor_),
              "Vulkan atlas descriptor allocation");
    }

    VkDeviceMemory allocate_memory(const VkMemoryRequirements& requirements,
                                   VkMemoryPropertyFlags flags) const {
        for (std::uint32_t index = 0; index < memory_properties_.memoryTypeCount; ++index) {
            if ((requirements.memoryTypeBits & (1U << index)) == 0 ||
                (memory_properties_.memoryTypes[index].propertyFlags & flags) != flags) {
                continue;
            }
            auto info = vk_struct<VkMemoryAllocateInfo>(VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO);
            info.allocationSize = requirements.size;
            info.memoryTypeIndex = index;
            VkDeviceMemory memory{};
            check(vkAllocateMemory(device_, &info, nullptr, &memory), "Vulkan memory allocation");
            return memory;
        }
        throw std::runtime_error("No compatible Vulkan memory type");
    }

    void create_buffer(Buffer& buffer, VkDeviceSize bytes, VkBufferUsageFlags usage,
                       VkMemoryPropertyFlags memory_flags) const {
        auto info = vk_struct<VkBufferCreateInfo>(VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO);
        info.size = bytes;
        info.usage = usage;
        info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        check(vkCreateBuffer(device_, &info, nullptr, &buffer.handle), "Vulkan buffer creation");
        VkMemoryRequirements requirements{};
        vkGetBufferMemoryRequirements(device_, buffer.handle, &requirements);
        buffer.memory = allocate_memory(requirements, memory_flags);
        check(vkBindBufferMemory(device_, buffer.handle, buffer.memory, 0), "Vulkan buffer memory binding");
    }

    VkImageView make_image_view(VkImage image, VkFormat format) const {
        auto info = vk_struct<VkImageViewCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO);
        info.image = image;
        info.viewType = VK_IMAGE_VIEW_TYPE_2D;
        info.format = format;
        info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VkImageView view{};
        check(vkCreateImageView(device_, &info, nullptr, &view), "Vulkan image view creation");
        return view;
    }

    void create_atlas() {
        constexpr auto format = VK_FORMAT_R8G8B8A8_UNORM;
        auto image = vk_struct<VkImageCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO);
        image.imageType = VK_IMAGE_TYPE_2D;
        image.format = format;
        image.extent = {scene_.atlas.width, scene_.atlas.height, 1};
        image.mipLevels = 1;
        image.arrayLayers = 1;
        image.samples = VK_SAMPLE_COUNT_1_BIT;
        image.tiling = VK_IMAGE_TILING_OPTIMAL;
        image.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        image.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        image.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        check(vkCreateImage(device_, &image, nullptr, &atlas_image_), "Vulkan atlas image creation");
        VkMemoryRequirements requirements{};
        vkGetImageMemoryRequirements(device_, atlas_image_, &requirements);
        atlas_memory_ = allocate_memory(requirements, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        check(vkBindImageMemory(device_, atlas_image_, atlas_memory_, 0), "Vulkan atlas memory binding");
        atlas_view_ = make_image_view(atlas_image_, format);

        auto sampler = vk_struct<VkSamplerCreateInfo>(VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO);
        sampler.magFilter = VK_FILTER_LINEAR;
        sampler.minFilter = VK_FILTER_LINEAR;
        sampler.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        sampler.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sampler.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        check(vkCreateSampler(device_, &sampler, nullptr, &atlas_sampler_), "Vulkan atlas sampler creation");

        const VkDescriptorImageInfo image_info{
            atlas_sampler_, atlas_view_, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        auto descriptor = vk_struct<VkWriteDescriptorSet>(VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET);
        descriptor.dstSet = atlas_descriptor_;
        descriptor.dstBinding = 0;
        descriptor.descriptorCount = 1;
        descriptor.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        descriptor.pImageInfo = &image_info;
        vkUpdateDescriptorSets(device_, 1, &descriptor, 0, nullptr);
    }

    void record_atlas_copy(VkBuffer staging, VkDeviceSize offset) const {
        auto barrier = vk_struct<VkImageMemoryBarrier>(VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER);
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = atlas_image_;
        barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdPipelineBarrier(command_, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             0, 0, nullptr, 0, nullptr, 1, &barrier);

        VkBufferImageCopy copy{};
        copy.bufferOffset = offset;
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageExtent = {scene_.atlas.width, scene_.atlas.height, 1};
        vkCmdCopyBufferToImage(command_, staging, atlas_image_, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);

        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        vkCmdPipelineBarrier(command_, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                             0, 0, nullptr, 0, nullptr, 1, &barrier);
    }

    void upload_scene() {
        const VkDeviceSize triangle_bytes = scene_.triangles.size() * sizeof(ChartVertex);
        const VkDeviceSize line_bytes = scene_.lines.size() * sizeof(ChartVertex);
        const VkDeviceSize symbol_bytes = scene_.symbols.size() * sizeof(SymbolInstance);
        const VkDeviceSize atlas_bytes = scene_.symbols.empty() ? 0 : scene_.atlas.rgba.size();
        const VkDeviceSize atlas_offset = triangle_bytes + line_bytes + symbol_bytes;
        const VkDeviceSize total = atlas_offset + atlas_bytes;
        if (!total) {
            return;
        }

        struct Staging {
            VkDevice device;
            Buffer buffer;
            ~Staging() { buffer.destroy(device); }
        } staging{device_, {}};
        constexpr auto staging_memory = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        create_buffer(staging.buffer, total, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, staging_memory);
        constexpr auto vertex_usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
        if (triangle_bytes) {
            create_buffer(triangle_buffer_, triangle_bytes, vertex_usage, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        }
        if (line_bytes) {
            create_buffer(line_buffer_, line_bytes, vertex_usage, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        }
        if (symbol_bytes) {
            create_buffer(symbol_buffer_, symbol_bytes, vertex_usage, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            create_atlas();
        }

        void* mapping{};
        check(vkMapMemory(device_, staging.buffer.memory, 0, total, 0, &mapping), "Vulkan staging map");
        auto* mapped = static_cast<std::uint8_t*>(mapping);
        if (triangle_bytes) {
            std::memcpy(mapped, scene_.triangles.data(), triangle_bytes);
        }
        if (line_bytes) {
            std::memcpy(mapped + triangle_bytes, scene_.lines.data(), line_bytes);
        }
        if (symbol_bytes) {
            std::memcpy(mapped + triangle_bytes + line_bytes, scene_.symbols.data(), symbol_bytes);
            // Premultiply before linear interpolation so transparent atlas padding cannot darken symbol edges.
            auto* pixels = mapped + atlas_offset;
            for (std::size_t offset = 0; offset < atlas_bytes; offset += 4) {
                const auto alpha = scene_.atlas.rgba[offset + 3];
                for (std::size_t channel = 0; channel < 3; ++channel) {
                    pixels[offset + channel] = static_cast<std::uint8_t>(
                        (scene_.atlas.rgba[offset + channel] * alpha + 127) / 255);
                }
                pixels[offset + 3] = alpha;
            }
        }
        vkUnmapMemory(device_, staging.buffer.memory);

        auto begin = vk_struct<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        check(vkBeginCommandBuffer(command_, &begin), "Vulkan upload command buffer begin");
        const auto copy_vertices = [&](VkBuffer destination, VkDeviceSize offset, VkDeviceSize bytes) {
            if (bytes) {
                const VkBufferCopy copy{offset, 0, bytes};
                vkCmdCopyBuffer(command_, staging.buffer.handle, destination, 1, &copy);
            }
        };
        copy_vertices(triangle_buffer_.handle, 0, triangle_bytes);
        copy_vertices(line_buffer_.handle, triangle_bytes, line_bytes);
        copy_vertices(symbol_buffer_.handle, triangle_bytes + line_bytes, symbol_bytes);
        if (atlas_bytes) {
            record_atlas_copy(staging.buffer.handle, atlas_offset);
        }
        auto written = vk_struct<VkMemoryBarrier>(VK_STRUCTURE_TYPE_MEMORY_BARRIER);
        written.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        written.dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT;
        vkCmdPipelineBarrier(command_, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,
                             0, 1, &written, 0, nullptr, 0, nullptr);
        check(vkEndCommandBuffer(command_), "Vulkan upload command buffer end");
        auto submit = vk_struct<VkSubmitInfo>(VK_STRUCTURE_TYPE_SUBMIT_INFO);
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &command_;
        check(vkQueueSubmit(graphics_queue_, 1, &submit, VK_NULL_HANDLE), "Vulkan scene upload submission");
        check(vkQueueWaitIdle(graphics_queue_), "Vulkan scene upload completion");
    }

    VkSurfaceFormatKHR choose_format() const {
        const auto formats = surface_formats(physical_);
        if (formats.empty()) {
            throw std::runtime_error("Vulkan surface has no presentation formats");
        }
        if (formats.size() == 1 && formats.front().format == VK_FORMAT_UNDEFINED) {
            return {VK_FORMAT_B8G8R8A8_UNORM, formats.front().colorSpace};
        }
        for (const auto preferred : {VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_R8G8B8A8_UNORM,
                                     VK_FORMAT_B8G8R8A8_SRGB, VK_FORMAT_R8G8B8A8_SRGB}) {
            const auto match = std::ranges::find_if(formats, [&](const auto& format) {
                return format.format == preferred && format.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
            });
            if (match != formats.end()) {
                return *match;
            }
        }
        return formats.front();
    }

    bool recreate_swapchain() {
        int width{}, height{};
        SDL_Vulkan_GetDrawableSize(window_, &width, &height);
        if (width <= 0 || height <= 0) {
            minimized_ = true;
            return false;
        }
        check(vkDeviceWaitIdle(device_), "Vulkan swapchain recreation wait");

        auto capabilities = VkSurfaceCapabilitiesKHR{};
        check(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical_, surface_, &capabilities),
              "Vulkan surface capabilities query");
        const auto format = choose_format();
        auto extent = capabilities.currentExtent;
        if (extent.width == std::numeric_limits<std::uint32_t>::max()) {
            extent.width = std::clamp(static_cast<std::uint32_t>(width),
                                      capabilities.minImageExtent.width, capabilities.maxImageExtent.width);
            extent.height = std::clamp(static_cast<std::uint32_t>(height),
                                       capabilities.minImageExtent.height, capabilities.maxImageExtent.height);
        }
        if (extent.width == 0 || extent.height == 0) {
            minimized_ = true;
            return false;
        }

        auto image_count = capabilities.minImageCount + 1;
        if (capabilities.maxImageCount != 0) {
            image_count = std::min(image_count, capabilities.maxImageCount);
        }
        const std::array indices{families_.graphics, families_.present};
        auto info = vk_struct<VkSwapchainCreateInfoKHR>(VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR);
        info.surface = surface_;
        info.minImageCount = image_count;
        info.imageFormat = format.format;
        info.imageColorSpace = format.colorSpace;
        info.imageExtent = extent;
        info.imageArrayLayers = 1;
        info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
        if (indices[0] != indices[1]) {
            info.imageSharingMode = VK_SHARING_MODE_CONCURRENT;
            info.queueFamilyIndexCount = static_cast<std::uint32_t>(indices.size());
            info.pQueueFamilyIndices = indices.data();
        }
        info.preTransform = capabilities.currentTransform;
        for (const auto mode : {VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR, VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR,
                                VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR, VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR}) {
            if ((capabilities.supportedCompositeAlpha & mode) != 0) {
                info.compositeAlpha = mode;
                break;
            }
        }
        info.presentMode = VK_PRESENT_MODE_FIFO_KHR;
        info.clipped = VK_TRUE;
        info.oldSwapchain = swapchain_;
        VkSwapchainKHR swapchain{};
        check(vkCreateSwapchainKHR(device_, &info, nullptr, &swapchain), "Vulkan swapchain creation");
        destroy_swapchain_images();
        swapchain_ = swapchain;
        extent_ = extent;

        if (format.format != swapchain_format_) {
            destroy_pipelines();
            swapchain_format_ = format.format;
            create_pipelines();
        }

        const auto images = enumerate<VkImage>(
            [&](auto* count, auto* data) {
                return vkGetSwapchainImagesKHR(device_, swapchain_, count, data);
            }, "Vulkan swapchain image query");
        swap_images_.resize(images.size());
        auto semaphore = vk_struct<VkSemaphoreCreateInfo>(VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO);
        for (std::size_t index = 0; index < swap_images_.size(); ++index) {
            auto& image = swap_images_[index];
            image.view = make_image_view(images[index], swapchain_format_);
            auto framebuffer = vk_struct<VkFramebufferCreateInfo>(VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO);
            framebuffer.renderPass = render_pass_;
            framebuffer.attachmentCount = 1;
            framebuffer.pAttachments = &image.view;
            framebuffer.width = extent.width;
            framebuffer.height = extent.height;
            framebuffer.layers = 1;
            check(vkCreateFramebuffer(device_, &framebuffer, nullptr, &image.framebuffer),
                  "Vulkan swapchain framebuffer creation");
            // Reacquiring an image proves the presentation engine has consumed its semaphore.
            check(vkCreateSemaphore(device_, &semaphore, nullptr, &image.present_ready),
                  "Vulkan present semaphore creation");
        }
        recreate_ = false;
        return true;
    }

    void destroy_swapchain_images() {
        for (const auto& image : swap_images_) {
            vkDestroySemaphore(device_, image.present_ready, nullptr);
            vkDestroyFramebuffer(device_, image.framebuffer, nullptr);
            vkDestroyImageView(device_, image.view, nullptr);
        }
        swap_images_.clear();
        vkDestroySwapchainKHR(device_, swapchain_, nullptr);
        swapchain_ = {};
    }

    void destroy_pipelines() {
        vkDestroyPipeline(device_, triangle_pipeline_, nullptr);
        vkDestroyPipeline(device_, line_pipeline_, nullptr);
        vkDestroyPipeline(device_, symbol_pipeline_, nullptr);
        vkDestroyRenderPass(device_, render_pass_, nullptr);
        triangle_pipeline_ = {};
        line_pipeline_ = {};
        symbol_pipeline_ = {};
        render_pass_ = {};
    }

    void destroy_swapchain() {
        destroy_swapchain_images();
        destroy_pipelines();
    }

    VkShaderModule shader(std::string_view filename) const {
        const auto path = options_.shader_directory / filename;
        std::ifstream input(path, std::ios::binary | std::ios::ate);
        const auto size = input.tellg();
        if (size <= 0 || size > 1024 * 1024 || size % 4 != 0) {
            throw std::runtime_error("Could not read SPIR-V shader " + path.string());
        }
        std::vector<std::uint32_t> words(static_cast<std::size_t>(size) / 4);
        input.seekg(0);
        if (!input.read(reinterpret_cast<char*>(words.data()), size) || words.front() != 0x07230203U) {
            throw std::runtime_error("Invalid SPIR-V shader " + path.string());
        }
        auto info = vk_struct<VkShaderModuleCreateInfo>(VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO);
        info.codeSize = static_cast<std::size_t>(size);
        info.pCode = words.data();
        VkShaderModule module{};
        check(vkCreateShaderModule(device_, &info, nullptr, &module), "Vulkan shader module creation");
        return module;
    }

    VkPipeline make_pipeline(VkPrimitiveTopology topology, bool symbols) const {
        struct Modules {
            VkDevice device;
            VkShaderModule vertex{};
            VkShaderModule fragment{};
            ~Modules() {
                vkDestroyShaderModule(device, vertex, nullptr);
                vkDestroyShaderModule(device, fragment, nullptr);
            }
        } modules{device_};
        modules.vertex = shader(symbols ? "symbol.vert.spv" : "chart.vert.spv");
        modules.fragment = shader(symbols ? "symbol.frag.spv" : "chart.frag.spv");
        std::array<VkPipelineShaderStageCreateInfo, 2> stages{};
        stages[0].sType = stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
        stages[0].module = modules.vertex;
        stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[1].module = modules.fragment;
        stages[0].pName = stages[1].pName = "main";

        const VkVertexInputBindingDescription binding{
            0, symbols ? static_cast<std::uint32_t>(sizeof(SymbolInstance))
                       : static_cast<std::uint32_t>(sizeof(ChartVertex)),
            symbols ? VK_VERTEX_INPUT_RATE_INSTANCE : VK_VERTEX_INPUT_RATE_VERTEX};
        const std::array chart_attributes{
            VkVertexInputAttributeDescription{0, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(ChartVertex, x)},
            VkVertexInputAttributeDescription{1, 0, VK_FORMAT_R8G8B8A8_UNORM, offsetof(ChartVertex, color)},
        };
        const std::array symbol_attributes{
            VkVertexInputAttributeDescription{0, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(SymbolInstance, x)},
            VkVertexInputAttributeDescription{1, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(SymbolInstance, width)},
            VkVertexInputAttributeDescription{2, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(SymbolInstance, anchor_x)},
            VkVertexInputAttributeDescription{3, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(SymbolInstance, u0)},
            VkVertexInputAttributeDescription{4, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(SymbolInstance, rotation)},
            VkVertexInputAttributeDescription{5, 0, VK_FORMAT_R32_SFLOAT, offsetof(SymbolInstance, world_units_per_pixel)},
            VkVertexInputAttributeDescription{6, 0, VK_FORMAT_R16G16B16A16_UINT, offsetof(SymbolInstance, clip_triangle)},
            VkVertexInputAttributeDescription{7, 0, VK_FORMAT_R16G16_UINT,
                                              offsetof(SymbolInstance, clip_triangle) + 4 * sizeof(std::uint16_t)},
        };
        auto vertices = vk_struct<VkPipelineVertexInputStateCreateInfo>(
            VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO);
        vertices.vertexBindingDescriptionCount = 1;
        vertices.pVertexBindingDescriptions = &binding;
        vertices.vertexAttributeDescriptionCount = static_cast<std::uint32_t>(
            symbols ? symbol_attributes.size() : chart_attributes.size());
        vertices.pVertexAttributeDescriptions = symbols ? symbol_attributes.data() : chart_attributes.data();
        auto assembly = vk_struct<VkPipelineInputAssemblyStateCreateInfo>(
            VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO);
        assembly.topology = topology;
        auto viewport = vk_struct<VkPipelineViewportStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO);
        viewport.viewportCount = 1;
        viewport.scissorCount = 1;
        auto raster = vk_struct<VkPipelineRasterizationStateCreateInfo>(
            VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO);
        raster.polygonMode = VK_POLYGON_MODE_FILL;
        raster.cullMode = VK_CULL_MODE_NONE;
        raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        raster.lineWidth = 1.0F;
        auto sampling = vk_struct<VkPipelineMultisampleStateCreateInfo>(
            VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO);
        sampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        VkPipelineColorBlendAttachmentState attachment{};
        attachment.blendEnable = VK_TRUE;
        attachment.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
        attachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        attachment.colorBlendOp = VK_BLEND_OP_ADD;
        attachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        attachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        attachment.alphaBlendOp = VK_BLEND_OP_ADD;
        attachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                    VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        auto blend = vk_struct<VkPipelineColorBlendStateCreateInfo>(
            VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO);
        blend.attachmentCount = 1;
        blend.pAttachments = &attachment;
        const std::array dynamic_states{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        auto dynamic = vk_struct<VkPipelineDynamicStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO);
        dynamic.dynamicStateCount = static_cast<std::uint32_t>(dynamic_states.size());
        dynamic.pDynamicStates = dynamic_states.data();
        auto info = vk_struct<VkGraphicsPipelineCreateInfo>(VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO);
        info.stageCount = static_cast<std::uint32_t>(stages.size());
        info.pStages = stages.data();
        info.pVertexInputState = &vertices;
        info.pInputAssemblyState = &assembly;
        info.pViewportState = &viewport;
        info.pRasterizationState = &raster;
        info.pMultisampleState = &sampling;
        info.pColorBlendState = &blend;
        info.pDynamicState = &dynamic;
        info.layout = pipeline_layout_;
        info.renderPass = render_pass_;
        VkPipeline pipeline{};
        check(vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline),
              "Vulkan graphics pipeline creation");
        return pipeline;
    }

    void create_pipelines() {
        VkAttachmentDescription attachment{};
        attachment.format = swapchain_format_;
        attachment.samples = VK_SAMPLE_COUNT_1_BIT;
        attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        attachment.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        const VkAttachmentReference color{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &color;
        VkSubpassDependency dependency{};
        dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
        dependency.dstSubpass = 0;
        dependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        dependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        auto info = vk_struct<VkRenderPassCreateInfo>(VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO);
        info.attachmentCount = 1;
        info.pAttachments = &attachment;
        info.subpassCount = 1;
        info.pSubpasses = &subpass;
        info.dependencyCount = 1;
        info.pDependencies = &dependency;
        check(vkCreateRenderPass(device_, &info, nullptr, &render_pass_), "Vulkan render pass creation");
        if (!scene_.triangles.empty()) {
            triangle_pipeline_ = make_pipeline(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false);
        }
        if (!scene_.lines.empty()) {
            line_pipeline_ = make_pipeline(VK_PRIMITIVE_TOPOLOGY_LINE_LIST, false);
        }
        if (!scene_.symbols.empty()) {
            symbol_pipeline_ = make_pipeline(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP, true);
        }
    }

    void record_frame(const SwapImage& image) const {
        check(vkResetCommandBuffer(command_, 0), "Vulkan command buffer reset");
        auto command = vk_struct<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
        command.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        check(vkBeginCommandBuffer(command_, &command), "Vulkan frame command buffer begin");
        const bool srgb = is_srgb(swapchain_format_);
        VkClearValue clear{};
        const auto channel = [color = scene_.background](unsigned int shift) {
            return static_cast<float>((color >> shift) & 0xffU) / 255.0F;
        };
        std::array background{channel(0), channel(8), channel(16), 1.0F};
        if (srgb) {
            std::transform(background.begin(), background.end(), background.begin(), srgb_to_linear);
        }
        std::ranges::copy(background, clear.color.float32);
        auto pass = vk_struct<VkRenderPassBeginInfo>(VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO);
        pass.renderPass = render_pass_;
        pass.framebuffer = image.framebuffer;
        pass.renderArea = {{0, 0}, extent_};
        pass.clearValueCount = 1;
        pass.pClearValues = &clear;
        vkCmdBeginRenderPass(command_, &pass, VK_SUBPASS_CONTENTS_INLINE);

        const float width = static_cast<float>(extent_.width);
        const float height = static_cast<float>(extent_.height);
        const VkViewport viewport{0, 0, width, height, 0, 1};
        const VkRect2D scissor{{0, 0}, extent_};
        vkCmdSetViewport(command_, 0, 1, &viewport);
        vkCmdSetScissor(command_, 0, 1, &scissor);
        int window_width{}, window_height{};
        SDL_GetWindowSize(window_, &window_width, &window_height);
        const float logical_width = static_cast<float>(std::max(1, window_width));
        const float logical_height = static_cast<float>(std::max(1, window_height));
        const auto logical_scale = static_cast<float>(scale_);
        const PushConstants view{
            {static_cast<float>(center_x_), static_cast<float>(center_y_)},
            {2.0F * logical_scale / logical_width, -2.0F * logical_scale / logical_height},
            {2.0F / width, 2.0F / height},
            1000.0F / (0.28F * logical_scale),
            width / logical_width,
            srgb ? 1U : 0U,
        };
        vkCmdPushConstants(command_, pipeline_layout_, push_stages, 0, sizeof(view), &view);

        const VkDeviceSize offset = 0;
        const auto draw = [&](VkPipeline pipeline, VkBuffer buffer,
                              std::uint32_t vertices, std::uint32_t instances) {
            vkCmdBindPipeline(command_, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
            vkCmdBindVertexBuffers(command_, 0, 1, &buffer, &offset);
            vkCmdDraw(command_, vertices, instances, 0, 0);
        };
        if (triangle_pipeline_) {
            draw(triangle_pipeline_, triangle_buffer_.handle, draw_count(scene_.triangles.size()), 1);
        }
        if (line_pipeline_) {
            draw(line_pipeline_, line_buffer_.handle, draw_count(scene_.lines.size()), 1);
        }
        if (symbol_pipeline_) {
            vkCmdBindDescriptorSets(command_, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout_, 0, 1,
                                    &atlas_descriptor_, 0, nullptr);
            draw(symbol_pipeline_, symbol_buffer_.handle, 4, draw_count(scene_.symbols.size()));
        }
        vkCmdEndRenderPass(command_);
        check(vkEndCommandBuffer(command_), "Vulkan frame command buffer end");
    }

    bool present() {
        if (recreate_ && !recreate_swapchain()) {
            return false;
        }

        constexpr auto forever = std::numeric_limits<std::uint64_t>::max();
        check(vkWaitForFences(device_, 1, &frame_fence_, VK_TRUE, forever), "Vulkan frame fence wait");
        std::uint32_t index{};
        const auto acquired = vkAcquireNextImageKHR(device_, swapchain_, forever, image_available_,
                                                    VK_NULL_HANDLE, &index);
        if (acquired == VK_ERROR_OUT_OF_DATE_KHR) {
            recreate_ = true;
            return false;
        }
        if (acquired != VK_SUBOPTIMAL_KHR) {
            check(acquired, "Vulkan swapchain image acquisition");
        }
        const auto& image = swap_images_[index];
        record_frame(image);
        check(vkResetFences(device_, 1, &frame_fence_), "Vulkan frame fence reset");
        const VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        auto submit = vk_struct<VkSubmitInfo>(VK_STRUCTURE_TYPE_SUBMIT_INFO);
        submit.waitSemaphoreCount = 1;
        submit.pWaitSemaphores = &image_available_;
        submit.pWaitDstStageMask = &wait_stage;
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &command_;
        submit.signalSemaphoreCount = 1;
        submit.pSignalSemaphores = &image.present_ready;
        check(vkQueueSubmit(graphics_queue_, 1, &submit, frame_fence_), "Vulkan chart submission");
        auto present = vk_struct<VkPresentInfoKHR>(VK_STRUCTURE_TYPE_PRESENT_INFO_KHR);
        present.waitSemaphoreCount = 1;
        present.pWaitSemaphores = &image.present_ready;
        present.swapchainCount = 1;
        present.pSwapchains = &swapchain_;
        present.pImageIndices = &index;
        const auto status = vkQueuePresentKHR(present_queue_, &present);
        if (status != VK_ERROR_OUT_OF_DATE_KHR && status != VK_SUBOPTIMAL_KHR) {
            check(status, "Vulkan chart presentation");
        }
        recreate_ = acquired == VK_SUBOPTIMAL_KHR || status != VK_SUCCESS;
        return status != VK_ERROR_OUT_OF_DATE_KHR;
    }

    void fit_chart() {
        int width{}, height{};
        SDL_GetWindowSize(window_, &width, &height);
        const auto& bounds = scene_.bounds;
        center_x_ = (static_cast<double>(bounds.min_x) + bounds.max_x) / 2.0;
        center_y_ = (static_cast<double>(bounds.min_y) + bounds.max_y) / 2.0;
        const auto world_width = std::max(1.0, static_cast<double>(bounds.max_x) - bounds.min_x);
        const auto world_height = std::max(1.0, static_cast<double>(bounds.max_y) - bounds.min_y);
        scale_ = 0.92 * std::min(static_cast<double>(width) / world_width,
                                static_cast<double>(height) / world_height);
        fitted_scale_ = scale_;
    }

    void zoom(double factor, double x, double y) {
        const auto new_scale = std::clamp(scale_ * factor, fitted_scale_ / 2048.0, fitted_scale_ * 2048.0);
        const auto shift = 1.0 / scale_ - 1.0 / new_scale;
        center_x_ += x * shift;
        center_y_ -= y * shift;
        scale_ = new_scale;
    }

    void inspect_at(int screen_x, int screen_y) {
        SDL_SetWindowTitle(window_, options_.title.c_str());
        if (!feature_index_) {
            feature_index_.emplace(scene_.features);
        }
        int width{}, height{};
        SDL_GetWindowSize(window_, &width, &height);
        const auto x = center_x_ + (screen_x - width / 2.0) / scale_;
        const auto y = center_y_ - (screen_y - height / 2.0) / scale_;
        const auto hits = feature_index_->pick(x, y, 12.0 / scale_, 1000.0 / (0.28 * scale_));
        if (hits.empty()) {
            if (SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, "Chart feature",
                                         "No chart feature at this location and scale.", window_) != 0) {
                const auto title = options_.title + " | No chart feature at this location and scale";
                SDL_SetWindowTitle(window_, title.c_str());
            }
            return;
        }
        std::size_t selected{};
        for (;;) {
            const auto& hit = hits[selected];
            std::ostringstream info;
            info << feature_title(*hit.feature) << '\n' << hit.feature->source_cell << '\n';
            if (hit.sounding_depth) {
                info << "Depth: " << *hit.sounding_depth << " m\n";
            }
            info << hit.feature->attributes;
            const auto details = std::move(info).str();
            const auto message = dialog_preview(details);
            const auto title = "Chart feature " + std::to_string(selected + 1) + " of " +
                std::to_string(hits.size());
            constexpr int close = 0, previous = 1, next = 2, copy = 3;
            std::array<SDL_MessageBoxButtonData, 4> buttons{};
            int count{};
            if (selected > 0) {
                buttons[count++] = {0, previous, "Previous"};
            }
            if (selected + 1 < hits.size()) {
                buttons[count++] = {0, next, "Next"};
            }
            buttons[count++] = {0, copy, "Copy details"};
            buttons[count++] = {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT,
                                close, "Close"};
            const SDL_MessageBoxData dialog{SDL_MESSAGEBOX_INFORMATION, window_, title.c_str(),
                                            message.c_str(), count, buttons.data(), nullptr};
            int action{};
            if (SDL_ShowMessageBox(&dialog, &action) != 0) {
                std::clog << details;
                const auto copied = SDL_SetClipboardText(details.c_str()) == 0;
                const auto status = options_.title + " | " + feature_title(*hit.feature) +
                    (copied ? " (details copied)" : " (details in terminal)");
                SDL_SetWindowTitle(window_, status.c_str());
                break;
            }
            if (action == previous) {
                --selected;
            } else if (action == next) {
                ++selected;
            } else if (action == copy) {
                SDL_SetClipboardText(details.c_str());
            } else {
                break;
            }
        }
    }

    void handle_event(const SDL_Event& event, bool& running, bool& dirty) {
        switch (event.type) {
        case SDL_QUIT:
            running = false;
            break;
        case SDL_WINDOWEVENT:
            switch (event.window.event) {
            case SDL_WINDOWEVENT_CLOSE:
                running = false;
                break;
            case SDL_WINDOWEVENT_MINIMIZED:
                minimized_ = true;
                break;
            case SDL_WINDOWEVENT_SIZE_CHANGED:
            case SDL_WINDOWEVENT_RESTORED:
            case SDL_WINDOWEVENT_MAXIMIZED:
            case SDL_WINDOWEVENT_DISPLAY_CHANGED:
                minimized_ = false;
                recreate_ = true;
                dirty = true;
                break;
            case SDL_WINDOWEVENT_EXPOSED:
                minimized_ = false;
                dirty = true;
                break;
            default:
                break;
            }
            break;
        case SDL_MOUSEBUTTONUP:
            if (event.button.button == SDL_BUTTON_RIGHT) {
                inspect_at(event.button.x, event.button.y);
                dirty = true;
            }
            break;
        case SDL_MOUSEMOTION:
            if ((event.motion.state & SDL_BUTTON_LMASK) != 0) {
                center_x_ -= static_cast<double>(event.motion.xrel) / scale_;
                center_y_ += static_cast<double>(event.motion.yrel) / scale_;
                dirty = true;
            }
            break;
        case SDL_MOUSEWHEEL: {
            int width{}, height{};
            SDL_GetWindowSize(window_, &width, &height);
            const float direction = event.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -1.0F : 1.0F;
            const double steps = static_cast<double>(direction * event.wheel.preciseY);
            zoom(std::exp(std::clamp(0.23 * steps, -2.0, 2.0)),
                 static_cast<double>(event.wheel.mouseX) - width / 2.0,
                 static_cast<double>(event.wheel.mouseY) - height / 2.0);
            dirty = true;
            break;
        }
        case SDL_KEYDOWN:
            switch (event.key.keysym.sym) {
            case SDLK_ESCAPE: running = false; break;
            case SDLK_HOME: fit_chart(); break;
            case SDLK_EQUALS:
            case SDLK_PLUS:
            case SDLK_KP_PLUS: zoom(1.26, 0, 0); break;
            case SDLK_MINUS:
            case SDLK_KP_MINUS: zoom(1.0 / 1.26, 0, 0); break;
            case SDLK_LEFT: center_x_ -= 60.0 / scale_; break;
            case SDLK_RIGHT: center_x_ += 60.0 / scale_; break;
            case SDLK_UP: center_y_ += 60.0 / scale_; break;
            case SDLK_DOWN: center_y_ -= 60.0 / scale_; break;
            default: return;
            }
            dirty = true;
            break;
        default:
            break;
        }
    }

    const RenderScene& scene_;
    const ViewerOptions& options_;
    bool sdl_initialized_{};
    SDL_Window* window_{};
    VkInstance instance_{};
    VkPhysicalDevice physical_{};
    VkPhysicalDeviceProperties properties_{};
    VkPhysicalDeviceMemoryProperties memory_properties_{};
    VkSurfaceKHR surface_{};
    FamilyIndices families_;
    VkDevice device_{};
    VkQueue graphics_queue_{};
    VkQueue present_queue_{};
    VkCommandPool command_pool_{};
    VkCommandBuffer command_{};
    VkFence frame_fence_{};
    VkSemaphore image_available_{};
    VkDescriptorSetLayout descriptor_layout_{};
    VkDescriptorPool descriptor_pool_{};
    VkDescriptorSet atlas_descriptor_{};
    VkPipelineLayout pipeline_layout_{};
    Buffer triangle_buffer_;
    Buffer line_buffer_;
    Buffer symbol_buffer_;
    VkImage atlas_image_{};
    VkDeviceMemory atlas_memory_{};
    VkImageView atlas_view_{};
    VkSampler atlas_sampler_{};
    VkSwapchainKHR swapchain_{};
    VkFormat swapchain_format_{VK_FORMAT_UNDEFINED};
    VkExtent2D extent_{};
    std::vector<SwapImage> swap_images_;
    VkRenderPass render_pass_{};
    VkPipeline triangle_pipeline_{};
    VkPipeline line_pipeline_{};
    VkPipeline symbol_pipeline_{};
    bool recreate_{true};
    bool minimized_{};
    double center_x_{};
    double center_y_{};
    double scale_{};
    double fitted_scale_{};
    std::optional<FeatureIndex> feature_index_;
};

} // namespace

void run_viewer(const RenderScene& scene, const ViewerOptions& options) {
    Viewer viewer(scene, options);
    viewer.initialize();
    viewer.run();
}

} // namespace chart
