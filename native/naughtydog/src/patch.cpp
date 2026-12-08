// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "patch.h"

#include <cameraunlock/hooks/code_patch.h>

#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>

namespace uht::nd::patch {
namespace {

namespace code_patch = ::cameraunlock::hooks::code_patch;

// The reticle's stub: the jump to the detour, then from +16 the trampoline.
constexpr std::size_t kStubBytes = 64, kTrampolineAt = 16;
// The trampoline: the 7-byte comparison, then the jump back.
static_assert(kTrampolineAt + 7 + code_patch::kJumpBytes <= kStubBytes);

void Protect(void* at, std::size_t n, DWORD to, DWORD& old, const char* what) {
    if (!VirtualProtect(at, n, to, &old)) throw std::runtime_error(std::string("could not change the protection of ") + what);
}

}  // namespace

EntryPatch PrepareEntryPatch(std::uintptr_t entry, void* detour) {
    auto* p = reinterpret_cast<std::uint8_t*>(entry);
    if ((entry & 7) != 0 || p[0] != 0x80 || p[1] != 0x3D)
        throw std::runtime_error("where the HUD places the reticle does not start, on an 8-byte boundary, by comparing a RIP-relative byte");
    std::int32_t disp;
    std::memcpy(&disp, p + 2, 4);
    const std::uintptr_t compared = entry + 7 + static_cast<std::intptr_t>(disp);
    std::uint8_t* stub = code_patch::AllocNear(entry, "where the HUD places the reticle");
    code_patch::JumpAbsolute(stub, detour);
    std::uint8_t* trampoline = stub + kTrampolineAt;
    const std::int64_t moved = static_cast<std::int64_t>(compared) - reinterpret_cast<std::intptr_t>(trampoline + 7);
    if (moved < INT32_MIN || moved > INT32_MAX) throw std::runtime_error("the reticle's trampoline is out of reach of the byte it compares");
    trampoline[0] = 0x80;
    trampoline[1] = 0x3D;
    const auto rel = static_cast<std::int32_t>(moved);
    std::memcpy(trampoline + 2, &rel, 4);
    trampoline[6] = p[6];
    code_patch::JumpAbsolute(trampoline + 7, p + 7);
    DWORD old = 0;
    Protect(stub, kStubBytes, PAGE_EXECUTE_READ, old, "the reticle's detour");
    FlushInstructionCache(GetCurrentProcess(), stub, kStubBytes);
    const std::int64_t toStub = reinterpret_cast<std::intptr_t>(stub) - static_cast<std::intptr_t>(entry + 5);
    if (toStub < INT32_MIN || toStub > INT32_MAX) throw std::runtime_error("the reticle's detour is out of a jump's reach");
    EntryPatch e;
    e.entry = p;
    e.trampoline = trampoline;
    std::memcpy(&e.original, p, 8);
    std::uint8_t bytes[8];
    std::memcpy(bytes, &e.original, 8);
    bytes[0] = 0xE9;
    const auto jump = static_cast<std::int32_t>(toStub);
    std::memcpy(bytes + 1, &jump, 4);
    bytes[5] = 0x90;
    bytes[6] = 0x90;
    std::memcpy(&e.patched, bytes, 8);
    return e;
}

void SwapEntry(const EntryPatch& e, Swap way) {
    const bool back = way == Swap::Back;
    auto* word = reinterpret_cast<LONG64*>(e.entry);
    DWORD old = 0;
    Protect(word, 8, PAGE_EXECUTE_READWRITE, old, "where the HUD places the reticle");
    const LONG64 from = back ? e.patched : e.original, to = back ? e.original : e.patched;
    const bool swapped = InterlockedCompareExchange64(word, to, from) == from;
    DWORD restored = 0;
    const bool protectedAgain = VirtualProtect(word, 8, old, &restored) != 0;
    if (!swapped) throw std::runtime_error("where the HUD places the reticle changed while it was patched");
    if (!protectedAgain) throw std::runtime_error("where the HUD places the reticle could not be made read-only again");
    FlushInstructionCache(GetCurrentProcess(), word, 8);
    e.applied = !back;
}

}  // namespace uht::nd::patch
