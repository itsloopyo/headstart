// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "entry_thunk.h"

#include <Windows.h>

#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

#include <MinHook.h>

namespace uht::asura::thunk {
namespace {

void Put(std::vector<std::uint8_t>& out, std::initializer_list<std::uint8_t> bytes) { out.insert(out.end(), bytes); }

template <class T>
void PutValue(std::vector<std::uint8_t>& out, T v) {
    std::uint8_t b[sizeof(T)];
    std::memcpy(b, &v, sizeof(T));
    out.insert(out.end(), b, b + sizeof(T));
}

// movdqu [esp/rsp + disp], xmm<i> (store) or the load back.
void MoveXmm(std::vector<std::uint8_t>& out, int i, std::uint8_t disp, bool store) {
    Put(out, {0xF3, 0x0F, static_cast<std::uint8_t>(store ? 0x7F : 0x6F), static_cast<std::uint8_t>(0x44 | (i << 3)), 0x24, disp});
}

#ifdef _WIN64
constexpr int kXmm = 6;
constexpr std::uint8_t kXmmAt = 0x20;  // above the callee's shadow space
// 8 pushes leave rsp 8 off 16, so the frame is 8 more than the space it uses.
constexpr std::uint32_t kFrame = 0x20 + kXmm * 16 + 8;
#else
constexpr int kXmm = 8;
constexpr std::uint8_t kXmmAt = 0;
constexpr std::uint32_t kFrame = kXmm * 16;
#endif

// The memory each thunk gets, more than its code and slot take in either build.
constexpr std::size_t kThunkBytes = 256;

// The thunk's code, with the trampoline's slot at `slotAt` bytes in.
std::vector<std::uint8_t> Code(EntryFn fn, void* context, std::uintptr_t thunkAt, std::size_t& slotAt) {
    std::vector<std::uint8_t> c;
#ifdef _WIN64
    Put(c, {0x9C, 0x50, 0x51, 0x52, 0x41, 0x50, 0x41, 0x51, 0x41, 0x52, 0x41, 0x53});  // pushfq, rax, rcx, rdx, r8 to r11
    Put(c, {0x48, 0x81, 0xEC});
    PutValue(c, kFrame);
    for (int i = 0; i < kXmm; ++i) MoveXmm(c, i, static_cast<std::uint8_t>(kXmmAt + i * 16), true);
    Put(c, {0x48, 0xB9});
    PutValue(c, reinterpret_cast<std::uint64_t>(context));
    Put(c, {0x48, 0xB8});
    PutValue(c, reinterpret_cast<std::uint64_t>(fn));
    Put(c, {0xFF, 0xD0});
    for (int i = 0; i < kXmm; ++i) MoveXmm(c, i, static_cast<std::uint8_t>(kXmmAt + i * 16), false);
    Put(c, {0x48, 0x81, 0xC4});
    PutValue(c, kFrame);
    Put(c, {0x41, 0x5B, 0x41, 0x5A, 0x41, 0x59, 0x41, 0x58, 0x5A, 0x59, 0x58, 0x9D});
    Put(c, {0xFF, 0x25, 0, 0, 0, 0});  // jmp [rip]: the slot follows
    (void)thunkAt;
    slotAt = c.size();
    PutValue(c, std::uint64_t{0});
#else
    Put(c, {0x60, 0x9C, 0x81, 0xEC});  // pushad, pushfd, sub esp
    PutValue(c, kFrame);
    for (int i = 0; i < kXmm; ++i) MoveXmm(c, i, static_cast<std::uint8_t>(kXmmAt + i * 16), true);
    Put(c, {0x68});
    PutValue(c, reinterpret_cast<std::uint32_t>(context));
    Put(c, {0xB8});
    PutValue(c, reinterpret_cast<std::uint32_t>(fn));
    Put(c, {0xFF, 0xD0, 0x83, 0xC4, 0x04});  // call eax, add esp 4
    for (int i = 0; i < kXmm; ++i) MoveXmm(c, i, static_cast<std::uint8_t>(kXmmAt + i * 16), false);
    Put(c, {0x81, 0xC4});
    PutValue(c, kFrame);
    Put(c, {0x9D, 0x61, 0xFF, 0x25});  // popfd, popad, jmp [slot]
    const std::size_t slotOperand = c.size();
    PutValue(c, std::uint32_t{0});
    slotAt = c.size();
    const auto slot = static_cast<std::uint32_t>(thunkAt + slotAt);
    std::memcpy(c.data() + slotOperand, &slot, sizeof(slot));
    PutValue(c, std::uint32_t{0});
#endif
    return c;
}

}  // namespace

void HookEntry(void* target, EntryFn fn, void* context, const char* what) {
    void* page = VirtualAlloc(nullptr, kThunkBytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!page) throw std::runtime_error(std::string("no memory for the thunk on ") + what);
    std::size_t slotAt = 0;
    const std::vector<std::uint8_t> code = Code(fn, context, reinterpret_cast<std::uintptr_t>(page), slotAt);
    std::memcpy(page, code.data(), code.size());
    // MinHook takes only an executable detour, and hands back the trampoline the
    // thunk's slot then has to hold.
    auto protect = [&](DWORD to) {
        DWORD old = 0;
        if (!VirtualProtect(page, kThunkBytes, to, &old)) throw std::runtime_error(std::string("the thunk on ") + what + " could not be protected");
    };
    protect(PAGE_EXECUTE_READ);
    void* trampoline = nullptr;
    if (const MH_STATUS s = MH_CreateHook(target, page, &trampoline); s != MH_OK)
        throw std::runtime_error(std::string("MinHook refused the hook on ") + what + ": " + MH_StatusToString(s));
    protect(PAGE_READWRITE);
    std::memcpy(static_cast<std::uint8_t*>(page) + slotAt, &trampoline, sizeof(trampoline));
    protect(PAGE_EXECUTE_READ);
    FlushInstructionCache(GetCurrentProcess(), page, kThunkBytes);
    if (const MH_STATUS s = MH_EnableHook(target); s != MH_OK)
        throw std::runtime_error(std::string("MinHook did not enable the hook on ") + what + ": " + MH_StatusToString(s));
}

}  // namespace uht::asura::thunk
