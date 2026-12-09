// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "aim_stub.h"

#include <Windows.h>

#include <cstring>
#include <initializer_list>
#include <stdexcept>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>

namespace uht::red::aim_stub {
namespace {

class Code {
public:
    void Bytes(std::initializer_list<std::uint8_t> b) { out_.insert(out_.end(), b); }
    void U32(std::uint32_t v) { Raw(&v, 4); }
    void U64(std::uint64_t v) { Raw(&v, 8); }
    // movups [rsp + at], xmmN (store) or movups xmmN, [rsp + at] (load)
    void Xmm(bool store, int n, std::uint32_t at) {
        if (n >= 8) Bytes({0x44});
        Bytes({0x0F, static_cast<std::uint8_t>(store ? 0x11 : 0x10), static_cast<std::uint8_t>(0x84 | ((n & 7) << 3)), 0x24});
        U32(at);
    }
    std::vector<std::uint8_t> Take() { return std::move(out_); }

private:
    void Raw(const void* p, std::size_t n) {
        const auto* b = static_cast<const std::uint8_t*>(p);
        out_.insert(out_.end(), b, b + n);
    }
    std::vector<std::uint8_t> out_;
};

// What the stub keeps, from its 16-aligned stack: the call's shadow space
// below 0x20, then xmm0-5, the direction, and the stack as it was.
constexpr std::uint32_t kSpillXmm = 0x20, kSpillDir = 0x80, kSpillRsp = 0x90, kFrame = 0xA0;

}  // namespace

std::vector<std::uint8_t> Make(int dir, Peel peel) {
    if (dir < 0 || dir > 15) throw std::logic_error("a direction in xmm" + std::to_string(dir));
    Code c;
    c.Bytes({0x9C, 0x50, 0x51, 0x52, 0x41, 0x50, 0x41, 0x51, 0x41, 0x52, 0x41, 0x53});  // pushfq; push rax rcx rdx r8-r11
    c.Bytes({0x48, 0x89, 0xE0});                                                        // mov rax, rsp
    c.Bytes({0x48, 0x83, 0xE4, 0xF0});                                                  // and rsp, -16
    c.Bytes({0x48, 0x81, 0xEC}), c.U32(kFrame);                                         // sub rsp, frame
    c.Bytes({0x48, 0x89, 0x84, 0x24}), c.U32(kSpillRsp);                                // mov [rsp + ..], rax
    for (int n = 0; n < 6; ++n) c.Xmm(true, n, kSpillXmm + 16 * n);
    c.Xmm(true, dir, kSpillDir);
    c.Bytes({0x48, 0x8D, 0x8C, 0x24}), c.U32(kSpillDir);                                // lea rcx, [rsp + ..]
    c.Bytes({0x48, 0xB8}), c.U64(reinterpret_cast<std::uint64_t>(peel));                // mov rax, peel
    c.Bytes({0xFF, 0xD0});                                                              // call rax
    for (int n = 0; n < 6; ++n) c.Xmm(false, n, kSpillXmm + 16 * n);
    c.Xmm(false, dir, kSpillDir);                                                       // after xmm0-5, which it may be
    c.Bytes({0x48, 0x8B, 0xA4, 0x24}), c.U32(kSpillRsp);                                // mov rsp, [rsp + ..]
    c.Bytes({0x41, 0x5B, 0x41, 0x5A, 0x41, 0x59, 0x41, 0x58, 0x5A, 0x59, 0x58, 0x9D});  // pop r11-r8 rdx rcx rax; popfq
    c.Bytes({0xFF, 0x25, 0, 0, 0, 0}), c.U64(0);                                        // jmp [rip]: the trampoline
    return c.Take();
}

void Install(void* site, int dir, Peel peel, const char* what) {
    const std::vector<std::uint8_t> code = Make(dir, peel);
    auto* stub = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, code.size(), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    if (!stub) throw std::runtime_error(std::string("no memory for the stub of ") + what);
    const auto protect = [&](DWORD to) {
        DWORD old;
        if (!VirtualProtect(stub, code.size(), to, &old))
            throw std::runtime_error(std::string("the stub of ") + what + " could not be made " + (to == PAGE_READWRITE ? "writable" : "executable"));
    };
    try {
        std::memcpy(stub, code.data(), code.size());
        // MinHook takes only a detour that is executable already.
        protect(PAGE_EXECUTE_READ);
        cameraunlock::hooks::InitializeHooksOrThrow();
        void* trampoline = nullptr;
        cameraunlock::hooks::CreateHookOrThrow(site, stub, &trampoline, what);
        try {
            protect(PAGE_READWRITE);
            std::memcpy(stub + code.size() - 8, &trampoline, 8);
            protect(PAGE_EXECUTE_READ);
            FlushInstructionCache(GetCurrentProcess(), stub, code.size());
            cameraunlock::hooks::EnableHookOrThrow(site, what);
        } catch (...) {
            cameraunlock::hooks::HookManager::Instance().RemoveHook(site);
            throw;
        }
    } catch (...) {
        VirtualFree(stub, 0, MEM_RELEASE);
        throw;
    }
}

}  // namespace uht::red::aim_stub
