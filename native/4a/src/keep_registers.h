// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

// The engine's matrix narrowing (MetroExodus.exe 0x81710, Enhanced Edition)
// writes only rax and xmm0 to xmm4, and its callers count on that: the view
// builder hands the narrowing r8 at 0x5C9180 straight after one call returns
// (`call 0x81710 ; mov rdx, r8 ; ... ; call 0x81710`). A detour compiled as an
// ordinary function may use any volatile register, and a lab detour that wrote
// r8 crashed the game (2026-11-09): the builder's second call read its source
// matrix through the overwritten r8. This makes a stub that keeps rcx, rdx, r8
// to r11 and xmm5 around a call of `detour` with the same two arguments, and
// returns what it returns. xmm6 to xmm15 are the detour's to keep by the ABI.
namespace uht::four_a::keep {

inline void* Stub(void* detour) {
    std::vector<std::uint8_t> c;
    const auto bytes = [&c](std::initializer_list<std::uint8_t> b) { c.insert(c.end(), b); };
    // push rcx, rdx, r8, r9, r10, r11 leaves rsp 8 below a 16 byte boundary;
    // 0x38 more aligns it for the call, with 0x20 of home space and xmm5's slot above.
    bytes({0x51, 0x52, 0x41, 0x50, 0x41, 0x51, 0x41, 0x52, 0x41, 0x53});
    bytes({0x48, 0x83, 0xEC, 0x38});
    const std::uint8_t prologSize = static_cast<std::uint8_t>(c.size());
    bytes({0xF3, 0x0F, 0x7F, 0x6C, 0x24, 0x20});  // movdqu [rsp + 0x20], xmm5
    // The arguments are still in rcx and rdx. call [rip + to the pointer after the code]
    bytes({0xFF, 0x15});
    const std::size_t callDisp = c.size();
    bytes({0, 0, 0, 0});
    bytes({0xF3, 0x0F, 0x6F, 0x6C, 0x24, 0x20});  // movdqu xmm5, [rsp + 0x20]
    bytes({0x48, 0x83, 0xC4, 0x38});
    bytes({0x41, 0x5B, 0x41, 0x5A, 0x41, 0x59, 0x41, 0x58, 0x5A, 0x59, 0xC3});
    const std::uint32_t codeEnd = static_cast<std::uint32_t>(c.size());
    while (c.size() % 8) c.push_back(0xCC);
    const std::uint32_t pointerAt = static_cast<std::uint32_t>(c.size());
    const std::uint32_t rel = pointerAt - static_cast<std::uint32_t>(callDisp + 4);
    std::memcpy(c.data() + callDisp, &rel, 4);
    const std::uintptr_t target = reinterpret_cast<std::uintptr_t>(detour);
    for (int i = 0; i < 8; ++i) c.push_back(static_cast<std::uint8_t>(target >> (8 * i)));

    // Unwind data, so a fault under the detour still walks out to the game's
    // own handlers: version 1, the prolog's alloc of 0x38 (UWOP_ALLOC_SMALL,
    // info 6) and the six pushes (UWOP_PUSH_NONVOL), latest first.
    const std::uint32_t unwindAt = static_cast<std::uint32_t>(c.size());
    bytes({0x01, prologSize, 7, 0x00});
    bytes({prologSize, 0x62, 10, 0xB0, 8, 0xA0, 6, 0x90, 4, 0x80, 2, 0x20, 1, 0x10, 0, 0});  // seven codes, padded to an even count
    const std::uint32_t functionAt = static_cast<std::uint32_t>(c.size());
    c.resize(c.size() + sizeof(RUNTIME_FUNCTION));
    const RUNTIME_FUNCTION fn{0, codeEnd, {unwindAt}};
    std::memcpy(c.data() + functionAt, &fn, sizeof(fn));

    auto* stub = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, c.size(), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (!stub) throw std::runtime_error("VirtualAlloc for the register-keeping stub failed (" + std::to_string(GetLastError()) + ")");
    std::memcpy(stub, c.data(), c.size());
    DWORD old = 0;
    if (!VirtualProtect(stub, c.size(), PAGE_EXECUTE_READ, &old))
        throw std::runtime_error("VirtualProtect for the register-keeping stub failed (" + std::to_string(GetLastError()) + ")");
    FlushInstructionCache(GetCurrentProcess(), stub, c.size());
    if (!RtlAddFunctionTable(reinterpret_cast<PRUNTIME_FUNCTION>(stub + functionAt), 1, reinterpret_cast<DWORD64>(stub)))
        throw std::runtime_error("RtlAddFunctionTable for the register-keeping stub failed");
    return stub;
}

}  // namespace uht::four_a::keep
