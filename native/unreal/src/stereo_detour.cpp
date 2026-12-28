// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "stereo_detour.h"

#include <Windows.h>

#include <array>
#include <cstring>
#include <format>
#include <map>
#include <stdexcept>

#include <cameraunlock/hooks/code_patch.h>
#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/x86_decode.h>

#include "runtime_hooks.h"

namespace uht::eyes {

namespace hooks = ::cameraunlock::hooks;

namespace {

namespace patch = hooks::code_patch;

// The first bytes of a function with a FarDetour, as the engine has them and as a jump to ours.
struct FarBytes {
    std::array<std::uint8_t, patch::kJumpBytes> engines, ours;
};

// Under RuntimeHooks.
std::map<std::uintptr_t, FarBytes>& FarDetours() {
    static std::map<std::uintptr_t, FarBytes> all;
    return all;
}

// Whether the function jumps back to its bytes 1 to 13, as far as the module says where it ends.
bool JumpsToItsStart(std::uintptr_t function, std::size_t from) {
    DWORD64 base = 0;
    const RUNTIME_FUNCTION* const range = RtlLookupFunctionEntry(function, &base, nullptr);
    if (!range || base + range->BeginAddress != function) return false;
    const std::size_t size = range->EndAddress - range->BeginAddress;
    cameraunlock::memory::Insn i;
    for (std::size_t at = from; at < size; at += i.len) {
        if (!cameraunlock::memory::DecodeX64(reinterpret_cast<const std::uint8_t*>(function) + at, size - at, static_cast<std::uint32_t>(at), i)) return false;
        if (i.relative && i.target > 0 && i.target < patch::kJumpBytes) return true;
    }
    return false;
}

// DetourInPlace where the process has no memory near the function, which MinHook needs: whether Hogwarts Legacy has any there
// changes from one start to the next. A jump that reaches everywhere takes the function's first 14 bytes. It is written in one
// store, but a thread that is inside those bytes at that moment is not moved out of them as MinHook would do.
std::uintptr_t FarDetour(std::uintptr_t function, void* detour, const char* name) {
    constexpr std::size_t kPage = 0x1000, kLongest = 15, kOneStore = 16;
    const auto* const code = reinterpret_cast<const std::uint8_t*>(function);
    std::size_t moved = 0;
    const auto refuse = [&] {
        throw std::runtime_error(std::format("no detour on {}: no memory near it, and its first {} bytes cannot be moved", name, patch::kJumpBytes));
    };
    if (function % kOneStore) refuse();
    while (moved < patch::kJumpBytes) {
        cameraunlock::memory::Insn i;
        const bool read = cameraunlock::memory::DecodeX64(code + moved, kLongest, static_cast<std::uint32_t>(moved), i);
        const bool leaves = i.opcode == 0xC2 || i.opcode == 0xC3 || i.opcode == 0xCC || (i.opcode == 0xFF && (i.reg & 7) >= 2 && (i.reg & 7) <= 5);
        if (!read || i.addr_size || i.relative || i.IsRipRelative() || leaves) refuse();
        moved += i.len;
    }
    if (JumpsToItsStart(function, moved)) refuse();
    auto* const past = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, kPage, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    if (!past) throw std::runtime_error(std::format("no detour on {}: no memory", name));
    std::memcpy(past, code, moved);
    patch::JumpAbsolute(past + moved, code + moved);
    DWORD old = 0;
    if (!VirtualProtect(past, kPage, PAGE_EXECUTE_READ, &old)) throw std::runtime_error(std::format("no detour on {}: the way past it cannot be run", name));
    FlushInstructionCache(GetCurrentProcess(), past, kPage);
    FarBytes bytes;
    std::memcpy(bytes.engines.data(), code, bytes.engines.size());
    patch::JumpAbsolute(bytes.ours.data(), detour);
    FarDetours()[function] = bytes;
    return reinterpret_cast<std::uintptr_t>(past);
}

}  // namespace

std::uintptr_t DetourInPlace(std::uintptr_t function, void* detour, std::uintptr_t round, const char* name) {
    if (round) return round;
    const std::lock_guard<std::mutex> hold(RuntimeHooks());
    hooks::InitializeHooksOrThrow();
    void* past = nullptr;
    const hooks::HookStatus s = hooks::HookManager::Instance().CreateHook(reinterpret_cast<void*>(function), detour, &past);
    if (s == hooks::HookStatus::ErrorMemoryAlloc) {
        const std::uintptr_t moved = FarDetour(function, detour, name);
        cameraunlock::logging::Line("detour: %s is detoured by a long jump (no memory near it for MinHook)", name);
        return moved;
    }
    if (s != hooks::HookStatus::Ok) throw std::runtime_error(std::format("no detour on {}: {}", name, hooks::HookStatusToString(s)));
    return reinterpret_cast<std::uintptr_t>(past);
}

std::string SwitchInPlace(std::uintptr_t function, bool on, const char* name) {
    const std::lock_guard<std::mutex> hold(RuntimeHooks());
    if (const auto jump = FarDetours().find(function); jump != FarDetours().end()) {
        const auto& [engines, ours] = jump->second;
        try {
            patch::SwapCode(reinterpret_cast<void*>(function), (on ? engines : ours).data(), (on ? ours : engines).data(), ours.size(), name);
        } catch (const std::exception& e) {
            return std::format("the detour on {} was not switched {}: {}", name, on ? "on" : "off", e.what());
        }
        return {};
    }
    auto& manager = hooks::HookManager::Instance();
    const hooks::HookStatus s = on ? manager.EnableHook(reinterpret_cast<void*>(function)) : manager.DisableHook(reinterpret_cast<void*>(function));
    if (s == hooks::HookStatus::Ok) return {};
    return std::format("the detour on {} was not switched {}: {}", name, on ? "on" : "off", hooks::HookStatusToString(s));
}

}  // namespace uht::eyes
