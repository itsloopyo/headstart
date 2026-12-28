// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// Leaving part of a function out while a switch is set.

#include "gs/skip.h"

#include <Windows.h>

#include <cameraunlock/hooks/hook_manager.h>

#include "test_support.h"

#include <cstdint>
#include <cstring>

using namespace uht::saber;
using saber_test::Check;
namespace hooks = cameraunlock::hooks;

int main() {
    hooks::HookManager::Instance().Initialize();
    saber_test::Run("a part left out", [] {
        // int f(int x): eax = x; then if [one] == 0 eax += 10; the part begins at the cmp.   mov eax, ecx; cmp ecx, 7; jne end; add eax, 10; end: add eax, 100; ret
        const std::uint8_t code[] = {0x89, 0xc8, 0x90, 0x83, 0xf9, 0x07, 0x75, 0x03, 0x83, 0xc0, 0x0a, 0x83, 0xc0, 0x64, 0xc3};
        auto* const f = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
        std::memset(f, 0xcc, 0x1000), std::memcpy(f, code, sizeof code);
        const auto call = reinterpret_cast<int(__fastcall*)(int)>(f);
        static std::uint8_t skip = 0;
        gs::MakeSkip(f + 3, f + 11, &skip, "a part");
        Check(call(7) == 117 && call(1) == 101, "a hook that is not in changes nothing");
        Check(hooks::HookManager::Instance().EnableHook(f + 3) == hooks::HookStatus::Ok, "it goes in");
        Check(call(7) == 117 && call(1) == 101, "with the switch off the part is run, and its own comparison holds");
        skip = 1;
        Check(call(7) == 107 && call(1) == 101, "with it on the part is left out, and eax is as it was");
        skip = 0;
        Check(call(7) == 117, "and it is run again after");
        Check(hooks::HookManager::Instance().DisableHook(f + 3) == hooks::HookStatus::Ok && std::memcmp(f, code, sizeof code) == 0, "taken out, the code is the game's");
    });
    return saber_test::Summary("gs_skip");
}
