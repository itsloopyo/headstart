// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <Windows.h>

#include <chrono>
#include <stdexcept>
#include <thread>

#include <cameraunlock/logging/file_log.h>

#include <cameraunlock/memory/process_memory.h>
#include "view_state.h"

namespace uht::pdb::view {
namespace {

namespace log = ::cameraunlock::logging;

const cameraunlock::memory::ProcessMemory g_mem;

constexpr auto kPointerWait = std::chrono::minutes(3);
constexpr auto kPointerPoll = std::chrono::milliseconds(50);

bool InModuleCode(std::uintptr_t at) {
    HMODULE module = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(at), &module))
        return false;
    MEMORY_BASIC_INFORMATION mbi{};
    return VirtualQuery(reinterpret_cast<void*>(at), &mbi, sizeof(mbi)) &&
           (mbi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY));
}

}  // namespace

detour::Target ResolveHook(const Symbols& s, const std::string& name, bool wait) {
    const Symbol sym = s.Find(name);
    if (sym.function) return detour::HookableAt(s, sym, name);
    if (sym.type.kind != Kind::Pointer || s.Target(sym.type).kind != Kind::Function)
        throw std::runtime_error(name + " is neither a function nor a pointer to one");
    detour::Target out = detour::Hookable(s, s.Target(sym.type), name);
    if (!wait) return out;
    const auto started = std::chrono::steady_clock::now();
    for (;;) {
        const std::uintptr_t target = g_mem.Ptr(sym.address);
        if (target && InModuleCode(target)) {
            log::Line("view: %s points at 0x%llx", name.c_str(), static_cast<unsigned long long>(target));
            out.address = target;
            return out;
        }
        if (std::chrono::steady_clock::now() - started > kPointerWait)
            throw std::runtime_error(name + " was not pointed at code within three minutes");
        std::this_thread::sleep_for(kPointerPoll);
    }
}

}  // namespace uht::pdb::view
