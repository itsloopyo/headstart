// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

#include <cstdint>

// The little of the Vulkan API that vk_bridge.cpp and its test call, for x64 Windows. The game has the loader and the
// device; nothing here links to either. Names are Vulkan's own without the prefix.
namespace uht::vk {

using Flags = std::uint32_t;
using Handle = void*;           // dispatchable
using Object = std::uint64_t;   // any other
using Result = std::int32_t;
using Proc = void(APIENTRY*)();

inline constexpr Result kSuccess = 0, kTimeout = 2;
inline constexpr std::uint32_t kRgba8 = 37;                            // FORMAT_R8G8B8A8_UNORM
inline constexpr std::int32_t kUndefined = 0, kGeneral = 1;            // ImageLayout
inline constexpr Flags kCopyFrom = 1, kCopyTo = 2, kSampled = 4, kColourTarget = 0x10;  // ImageUsage
inline constexpr Flags kReads = 0x8000, kWrites = 0x10000, kCopyWrites = 0x1000, kCopyReads = 0x800;  // Access
inline constexpr Flags kAllCommands = 0x10000, kTransfer = 0x1000;     // PipelineStage
inline constexpr std::uint32_t kSameFamily = ~0u, kExternalFamily = ~1u;
inline constexpr Flags kD3D11Texture = 8, kD3DFence = 8, kFenceImportable = 2;

struct Header {
    std::int32_t type;
    const void* next = nullptr;
};
struct Extent {
    std::uint32_t width, height, depth;
};
struct Offset {
    std::int32_t x, y, z;
};
struct Layers {
    Flags aspect = 1;
    std::uint32_t mip = 0, layer = 0, layers = 1;
};
struct Range {
    Flags aspect = 1;
    std::uint32_t mip = 0, mips = 1, layer = 0, layers = 1;
};

struct ImageCreateInfo {
    Header h{14};
    Flags flags = 0;
    std::int32_t imageType = 1;  // 2D
    std::uint32_t format = kRgba8;
    Extent extent{};
    std::uint32_t mips = 1, layers = 1;
    std::int32_t samples = 1, tiling = 0;
    Flags usage = 0;
    std::int32_t sharing = 0;
    std::uint32_t families = 0;
    const std::uint32_t* family = nullptr;
    std::int32_t layout = kUndefined;
};
struct ExternalMemoryImageCreateInfo {
    Header h{1000072001};
    Flags handles = kD3D11Texture;
};
struct MemoryRequirements {
    std::uint64_t size, alignment;
    std::uint32_t types;
};
struct MemoryAllocateInfo {
    Header h{5};
    std::uint64_t size = 0;
    std::uint32_t type = 0;
};
struct MemoryDedicatedAllocateInfo {
    Header h{1000127001};
    Object image = 0, buffer = 0;
};
struct ImportMemoryWin32HandleInfo {
    Header h{1000073000};
    Flags handleType = kD3D11Texture;
    HANDLE handle = nullptr;
    const wchar_t* name = nullptr;
};
struct MemoryWin32HandleProperties {
    Header h{1000073002};
    std::uint32_t types = 0;
};
struct SemaphoreCreateInfo {
    Header h{9};
    Flags flags = 0;
};
struct SemaphoreTypeCreateInfo {
    Header h{1000207002};
    std::int32_t semaphoreType = 1;  // timeline
    std::uint64_t initial = 0;
};
struct ImportSemaphoreWin32HandleInfo {
    Header h{1000078000};
    Object semaphore = 0;
    Flags flags = 0, handleType = kD3DFence;
    HANDLE handle = nullptr;
    const wchar_t* name = nullptr;
};
struct SemaphoreWaitInfo {
    Header h{1000207004};
    Flags flags = 0;
    std::uint32_t count = 1;
    const Object* semaphores = nullptr;
    const std::uint64_t* values = nullptr;
};
struct SemaphoreSignalInfo {
    Header h{1000207005};
    Object semaphore = 0;
    std::uint64_t value = 0;
};
struct PhysicalDeviceExternalSemaphoreInfo {
    Header h{1000076000};
    Flags handleType = kD3DFence;
};
struct ExternalSemaphoreProperties {
    Header h{1000076001};
    Flags exportable = 0, compatible = 0, features = 0;
};
struct PhysicalDeviceIdProperties {
    Header h{1000071004};
    std::uint8_t device[16]{}, driver[16]{}, luid[8]{};
    std::uint32_t nodes = 0, luidValid = 0;
};
struct PhysicalDeviceProperties2 {
    Header h{1000059001};
    alignas(8) std::uint8_t properties[824]{};
};
struct CommandPoolCreateInfo {
    Header h{39};
    Flags flags = 2;  // each buffer can be begun again
    std::uint32_t family = 0;
};
struct CommandBufferAllocateInfo {
    Header h{40};
    Object pool = 0;
    std::int32_t level = 0;
    std::uint32_t count = 1;
};
struct CommandBufferBeginInfo {
    Header h{42};
    Flags flags = 1;  // submitted once
    const void* inheritance = nullptr;
};
struct ImageMemoryBarrier {
    Header h{45};
    Flags from = 0, to = 0;
    std::int32_t oldLayout = kGeneral, newLayout = kGeneral;
    std::uint32_t fromFamily = kSameFamily, toFamily = kSameFamily;
    Object image = 0;
    Range range{};
};
struct ImageCopy {
    Layers from{};
    Offset fromAt{};
    Layers to{};
    Offset toAt{};
    Extent extent{};
};
struct ImageBlit {
    Layers from{};
    Offset fromAt[2]{};
    Layers to{};
    Offset toAt[2]{};
};

static_assert(sizeof(void*) != 8 ||
              (sizeof(ImageCreateInfo) == 88 && sizeof(ExternalMemoryImageCreateInfo) == 24 && sizeof(MemoryRequirements) == 24 && sizeof(MemoryAllocateInfo) == 32 &&
               sizeof(MemoryDedicatedAllocateInfo) == 32 && sizeof(ImportMemoryWin32HandleInfo) == 40 && sizeof(MemoryWin32HandleProperties) == 24 &&
               sizeof(SemaphoreTypeCreateInfo) == 32 && sizeof(ImportSemaphoreWin32HandleInfo) == 48 && sizeof(SemaphoreWaitInfo) == 40 && sizeof(SemaphoreSignalInfo) == 32 &&
               sizeof(PhysicalDeviceExternalSemaphoreInfo) == 24 && sizeof(ExternalSemaphoreProperties) == 32 && sizeof(PhysicalDeviceIdProperties) == 64 &&
               sizeof(PhysicalDeviceProperties2) == 840 && sizeof(CommandPoolCreateInfo) == 24 && sizeof(CommandBufferAllocateInfo) == 32 &&
               sizeof(CommandBufferBeginInfo) == 32 && sizeof(ImageMemoryBarrier) == 72 && sizeof(ImageCopy) == 68 && sizeof(ImageBlit) == 80));

}  // namespace uht::vk
