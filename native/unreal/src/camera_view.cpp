// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "camera_view.h"

#include <array>
#include <cstring>
#include <stdexcept>
#include <string>

namespace uht::camera_view {

namespace cu = ::cameraunlock::unreal;

std::size_t FieldAddressSlot(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module,
                             std::uintptr_t vtable, std::ptrdiff_t field) {
    std::array<std::uint8_t, 8> want{0x48, 0x8D, 0x81, 0, 0, 0, 0, 0xC3};
    const auto displacement = static_cast<std::int32_t>(field);
    std::memcpy(&want[3], &displacement, sizeof displacement);
    const std::vector<std::uintptr_t> entries = ue::VtableEntries(mem, module, vtable);
    std::vector<std::size_t> slots;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        std::array<std::uint8_t, 8> code{};
        if (mem.Read(entries[i], code.data(), code.size()) && code == want) slots.push_back(i * sizeof(std::uintptr_t));
    }
    if (slots.size() != 1)
        throw std::runtime_error(std::to_string(slots.size()) + " of the camera manager's " + std::to_string(entries.size()) +
                                 " virtuals return the address of its kept view, not one");
    return slots.front();
}

Getter FindGetter(const cu::Reflection& refl, const cameraunlock::memory::ModuleMap& module) {
    const auto found = refl.Objs().FindPaths({"/Script/Engine.PlayerCameraManager", "/Script/Engine.CameraCacheEntry",
                                              "/Script/Engine.Default__PlayerCameraManager", "/Script/Engine.PlayerController"});
    if (!found[0] || !found[1] || !found[2] || !found[3])
        throw std::runtime_error("PlayerCameraManager, CameraCacheEntry, the camera manager's class default or PlayerController is not loaded");
    const auto cache = refl.Find(found[0], "CameraCachePrivate");
    const auto view = refl.Find(found[1], "POV");
    const auto manager = refl.Find(found[3], "PlayerCameraManager");
    if (!cache || !view || !manager)
        throw std::runtime_error("PlayerCameraManager.CameraCachePrivate, CameraCacheEntry.POV or PlayerController.PlayerCameraManager is not reflected");
    Getter getter;
    getter.controllerManager = manager->offset;
    getter.view = cache->offset + view->offset;
    getter.viewSize = static_cast<std::size_t>(view->size);
    const cameraunlock::memory::Memory& mem = *refl.Objs().mem;
    const std::uintptr_t vtable = mem.Ptr(found[2]);
    getter.slot = FieldAddressSlot(mem, module, vtable, getter.view);
    getter.function = mem.Ptr(vtable + getter.slot);
    return getter;
}

bool TakesManagerOffController(const cameraunlock::memory::Memory& mem, std::uintptr_t function, std::uintptr_t returnAddress,
                               std::ptrdiff_t controllerManager) {
    // A split-off part of a function may lie below its start.
    if (returnAddress <= function) return false;
    std::vector<std::uint8_t> code(returnAddress - function);
    if (!mem.Read(function, code.data(), code.size())) return false;
    const auto want = static_cast<std::int32_t>(controllerManager);
    // mov r64, [r64 + disp32]: REX.W, 8B, a ModRM of mod 10, and a SIB byte with it where rm is 100.
    for (std::size_t i = 0; i + 7 <= code.size(); ++i) {
        if ((code[i] & 0xF8) != 0x48 || code[i + 1] != 0x8B || (code[i + 2] & 0xC0) != 0x80) continue;
        const std::size_t at = i + ((code[i + 2] & 7) == 4 ? 4 : 3);
        std::int32_t displacement = 0;
        if (at + sizeof displacement > code.size()) continue;
        std::memcpy(&displacement, &code[at], sizeof displacement);
        if (displacement == want) return true;
    }
    return false;
}

void FromEye(const void* kept, std::size_t size, const ue::ViewInfoLayout& layout, bool doubles, const cu::FVector& eye,
             const cu::FRotator& facing, float fov, std::vector<std::uint8_t>& out) {
    out.resize(size);
    std::memcpy(out.data(), kept, size);
    const auto put = [&](std::ptrdiff_t at, double a, double b, double c) {
        if (doubles) {
            const double v[3]{a, b, c};
            std::memcpy(out.data() + at, v, sizeof v);
        } else {
            const float v[3]{static_cast<float>(a), static_cast<float>(b), static_cast<float>(c)};
            std::memcpy(out.data() + at, v, sizeof v);
        }
    };
    put(layout.location, eye.X, eye.Y, eye.Z);
    put(layout.rotation, facing.Pitch, facing.Yaw, facing.Roll);
    if (fov > 0) std::memcpy(out.data() + layout.fov, &fov, sizeof fov);
}

}  // namespace uht::camera_view
