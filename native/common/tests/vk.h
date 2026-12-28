// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

#include "gpu.h"
#include "stereo/vk_bridge.h"

// A game on this PC's own Vulkan, with a queue and images and nothing else.
namespace uht::test {

struct NoVulkan : std::runtime_error {
    using std::runtime_error::runtime_error;
};

class VulkanGame {
public:
    struct Picture {
        vk::Object image = 0, memory = 0;
        int width = 0, height = 0;
        operator stereo::VkPicture() const { return {image, width, height, vk::kRgba8}; }
    };

    explicit VulkanGame(std::vector<const char*> extensions = {"VK_KHR_external_memory_win32", "VK_KHR_external_semaphore_win32"}) {
        const HMODULE loader = LoadLibraryW(L"vulkan-1.dll");
        if (!loader) throw NoVulkan("no Vulkan on this PC");
        find = reinterpret_cast<decltype(find)>(GetProcAddress(loader, "vkGetInstanceProcAddr"));
        const ApplicationInfo app;
        InstanceCreateInfo ask;
        ask.app = &app;
        if (Of<vk::Result(APIENTRY*)(const void*, const void*, vk::Handle*)>("vkCreateInstance")(&ask, nullptr, &instance)) throw NoVulkan("no Vulkan instance");
        std::uint32_t count = 1;
        Of<vk::Result(APIENTRY*)(vk::Handle, std::uint32_t*, vk::Handle*)>("vkEnumeratePhysicalDevices")(instance, &count, &card);
        if (!count) throw NoVulkan("no graphics card with Vulkan");
        const float priority = 1;
        DeviceQueueCreateInfo queues;
        queues.priorities = &priority;
        const Timeline timeline;
        DeviceCreateInfo want;
        want.h.next = &timeline;
        want.queues = &queues;
        want.extensionCount = static_cast<std::uint32_t>(extensions.size());
        want.extensions = extensions.data();
        if (Of<vk::Result(APIENTRY*)(vk::Handle, const void*, const void*, vk::Handle*)>("vkCreateDevice")(card, &want, nullptr, &device)) throw NoVulkan("no Vulkan device");
        Of<void(APIENTRY*)(vk::Handle, std::uint32_t, std::uint32_t, vk::Handle*)>("vkGetDeviceQueue")(device, 0, 0, &queue);
        const vk::CommandPoolCreateInfo pools;
        Good(Of<vk::Result(APIENTRY*)(vk::Handle, const void*, const void*, vk::Object*)>("vkCreateCommandPool")(device, &pools, nullptr, &pool));
        BufferCreateInfo upload;
        Good(Of<vk::Result(APIENTRY*)(vk::Handle, const void*, const void*, vk::Object*)>("vkCreateBuffer")(device, &upload, nullptr, &buffer));
        vk::MemoryRequirements needs{};
        Of<void(APIENTRY*)(vk::Handle, vk::Object, vk::MemoryRequirements*)>("vkGetBufferMemoryRequirements")(device, buffer, &needs);
        vk::Object memory = 0;
        Allocate(needs, 2 | 4, memory);  // the processor writes and reads it, and needs no flush
        Good(Of<vk::Result(APIENTRY*)(vk::Handle, vk::Object, vk::Object, std::uint64_t)>("vkBindBufferMemory")(device, buffer, memory, 0));
        Good(Of<vk::Result(APIENTRY*)(vk::Handle, vk::Object, std::uint64_t, std::uint64_t, vk::Flags, void**)>("vkMapMemory")(device, memory, 0, kBytes, 0, &mapped));
    }

    stereo::VkGame Game() const { return {instance, card, device, 0, find}; }

    Picture Make(int width, int height) {
        Picture p{0, 0, width, height};
        vk::ImageCreateInfo ask;
        ask.extent = {static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height), 1};
        ask.usage = vk::kCopyFrom | vk::kCopyTo;
        Good(Of<vk::Result(APIENTRY*)(vk::Handle, const void*, const void*, vk::Object*)>("vkCreateImage")(device, &ask, nullptr, &p.image));
        vk::MemoryRequirements needs{};
        Of<void(APIENTRY*)(vk::Handle, vk::Object, vk::MemoryRequirements*)>("vkGetImageMemoryRequirements")(device, p.image, &needs);
        Allocate(needs, 0, p.memory);
        Good(Of<vk::Result(APIENTRY*)(vk::Handle, vk::Object, vk::Object, std::uint64_t)>("vkBindImageMemory")(device, p.image, p.memory, 0));
        return p;
    }

    // An Image has its top row first, and a picture of the game's its bottom row.
    void Draw(const Picture& to, const Image& what) {
        for (int y = 0; y < what.h; ++y) std::memcpy(static_cast<std::uint8_t*>(mapped) + std::size_t(what.h - 1 - y) * what.w * 4, &what.px[std::size_t(y) * what.w], std::size_t(what.w) * 4);
        Now([&](vk::Handle c) {
            Order(c, to.image, vk::kUndefined);
            const BufferImageCopy part = Part(to);
            Of<void(APIENTRY*)(vk::Handle, vk::Object, vk::Object, std::int32_t, std::uint32_t, const void*)>("vkCmdCopyBufferToImage")(c, buffer, to.image, vk::kGeneral, 1, &part);
            Order(c, to.image, vk::kGeneral);
        });
    }
    Image Read(const Picture& from) {
        Now([&](vk::Handle c) {
            Order(c, from.image, vk::kGeneral);
            const BufferImageCopy part = Part(from);
            Of<void(APIENTRY*)(vk::Handle, vk::Object, std::int32_t, vk::Object, std::uint32_t, const void*)>("vkCmdCopyImageToBuffer")(c, from.image, vk::kGeneral, buffer, 1, &part);
        });
        Image i(from.width, from.height);
        for (int y = 0; y < i.h; ++y) std::memcpy(&i.px[std::size_t(y) * i.w], static_cast<const std::uint8_t*>(mapped) + std::size_t(i.h - 1 - y) * i.w * 4, std::size_t(i.w) * 4);
        return i;
    }

    void Submit(const stereo::BridgeVk::Work& work) {
        const vk::Flags stage = vk::kAllCommands;
        TimelineSubmit values;
        values.waits = values.signals = 1;
        values.waitValues = &work.waitsFor;
        values.signalValues = &work.signalsWith;
        SubmitInfo s;
        s.h.next = &values;
        s.waits = work.waits ? 1 : 0;
        s.waitSemaphores = &work.waits;
        s.stages = &stage;
        s.commands = &work.commands;
        s.signals = 1;
        s.signalSemaphores = &work.signals;
        Good(Of<vk::Result(APIENTRY*)(vk::Handle, std::uint32_t, const void*, vk::Object)>("vkQueueSubmit")(queue, 1, &s, 0));
    }
    void Finish() { Good(Of<vk::Result(APIENTRY*)(vk::Handle)>("vkQueueWaitIdle")(queue)); }

private:
    static constexpr std::uint64_t kBytes = 64 * 1024 * 1024;

    struct ApplicationInfo {
        vk::Header h{0};
        const char* name = nullptr;
        std::uint32_t version = 0;
        const char* engine = nullptr;
        std::uint32_t engineVersion = 0, api = 1u << 22 | 2u << 12;
    };
    struct InstanceCreateInfo {
        vk::Header h{1};
        vk::Flags flags = 0;
        const ApplicationInfo* app = nullptr;
        std::uint32_t layerCount = 0;
        const char* const* layers = nullptr;
        std::uint32_t extensionCount = 0;
        const char* const* extensions = nullptr;
    };
    struct DeviceQueueCreateInfo {
        vk::Header h{2};
        vk::Flags flags = 0;
        std::uint32_t family = 0, count = 1;
        const float* priorities = nullptr;
    };
    struct Timeline {
        vk::Header h{1000207000};
        std::uint32_t on = 1;
    };
    struct DeviceCreateInfo {
        vk::Header h{3};
        vk::Flags flags = 0;
        std::uint32_t queueCount = 1;
        const DeviceQueueCreateInfo* queues = nullptr;
        std::uint32_t layerCount = 0;
        const char* const* layers = nullptr;
        std::uint32_t extensionCount = 0;
        const char* const* extensions = nullptr;
        const void* features = nullptr;
    };
    struct BufferCreateInfo {
        vk::Header h{12};
        vk::Flags flags = 0;
        std::uint64_t size = kBytes;
        vk::Flags usage = 1 | 2;
        std::int32_t sharing = 0;
        std::uint32_t families = 0;
        const std::uint32_t* family = nullptr;
    };
    struct BufferImageCopy {
        std::uint64_t at = 0;
        std::uint32_t row = 0, rows = 0;
        vk::Layers layers{};
        vk::Offset offset{};
        vk::Extent extent{};
    };
    struct SubmitInfo {
        vk::Header h{4};
        std::uint32_t waits = 0;
        const vk::Object* waitSemaphores = nullptr;
        const vk::Flags* stages = nullptr;
        std::uint32_t count = 1;
        const vk::Handle* commands = nullptr;
        std::uint32_t signals = 0;
        const vk::Object* signalSemaphores = nullptr;
    };
    struct TimelineSubmit {
        vk::Header h{1000207003};
        std::uint32_t waits = 0;
        const std::uint64_t* waitValues = nullptr;
        std::uint32_t signals = 0;
        const std::uint64_t* signalValues = nullptr;
    };

    static void Good(vk::Result r) {
        if (r) throw std::runtime_error("Vulkan said " + std::to_string(r));
    }
    template <class F>
    F Of(const char* name) const {
        const auto f = reinterpret_cast<F>(find(instance, name));
        if (!f) throw std::runtime_error(std::string("no ") + name);
        return f;
    }
    static BufferImageCopy Part(const Picture& p) {
        BufferImageCopy part;
        part.extent = {static_cast<std::uint32_t>(p.width), static_cast<std::uint32_t>(p.height), 1};
        return part;
    }
    void Allocate(const vk::MemoryRequirements& needs, vk::Flags properties, vk::Object& memory) const {
        struct {
            std::uint32_t count;
            struct {
                vk::Flags flags;
                std::uint32_t heap;
            } types[32];
            std::uint8_t heaps[260];
        } has{};
        Of<void(APIENTRY*)(vk::Handle, void*)>("vkGetPhysicalDeviceMemoryProperties")(card, &has);
        for (std::uint32_t i = 0; i < has.count; ++i)
            if (needs.types >> i & 1 && (has.types[i].flags & properties) == properties) {
                vk::MemoryAllocateInfo ask;
                ask.size = needs.size;
                ask.type = i;
                return Good(Of<vk::Result(APIENTRY*)(vk::Handle, const void*, const void*, vk::Object*)>("vkAllocateMemory")(device, &ask, nullptr, &memory));
            }
        throw std::runtime_error("no memory of that kind");
    }
    void Order(vk::Handle c, vk::Object image, std::int32_t was) const {
        vk::ImageMemoryBarrier b;
        b.from = b.to = vk::kReads | vk::kWrites;
        b.oldLayout = was;
        b.image = image;
        Of<void(APIENTRY*)(vk::Handle, vk::Flags, vk::Flags, vk::Flags, std::uint32_t, const void*, std::uint32_t, const void*, std::uint32_t, const void*)>(
            "vkCmdPipelineBarrier")(c, vk::kAllCommands, vk::kAllCommands, 0, 0, nullptr, 0, nullptr, 1, &b);
    }
    template <class Record>
    void Now(const Record& record) {
        if (!commands) {
            vk::CommandBufferAllocateInfo ask;
            ask.pool = pool;
            Good(Of<vk::Result(APIENTRY*)(vk::Handle, const void*, vk::Handle*)>("vkAllocateCommandBuffers")(device, &ask, &commands));
        }
        const vk::CommandBufferBeginInfo once;
        Good(Of<vk::Result(APIENTRY*)(vk::Handle, const void*)>("vkBeginCommandBuffer")(commands, &once));
        record(commands);
        Good(Of<vk::Result(APIENTRY*)(vk::Handle)>("vkEndCommandBuffer")(commands));
        SubmitInfo s;
        s.commands = &commands;
        Good(Of<vk::Result(APIENTRY*)(vk::Handle, std::uint32_t, const void*, vk::Object)>("vkQueueSubmit")(queue, 1, &s, 0));
        Finish();
    }

    vk::Proc(APIENTRY* find)(vk::Handle, const char*) = nullptr;
    vk::Handle instance = nullptr, card = nullptr, device = nullptr, queue = nullptr, commands = nullptr;
    vk::Object pool = 0, buffer = 0;
    void* mapped = nullptr;
};

}  // namespace uht::test
