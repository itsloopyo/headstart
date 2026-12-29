// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "dev_voice.h"

#include <Windows.h>

#include <chrono>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <thread>

#include <cameraunlock/logging/file_log.h>

namespace uht::respawn::dev {
namespace {

// engine.dll of build v2.0.11.0. The set-up's one gate reads voice_enabled and jumps to the refusal at +0xC4.
constexpr std::uintptr_t kVoiceInit = 0x9BB0, kRefusal = 0x9C74, kRecorder = 0x84F958;
constexpr std::uint8_t kGate[] = {0x48, 0x83, 0xEC, 0x28, 0x48, 0x8B, 0x05, 0x5D, 0x76, 0x89, 0x00,
                                  0x83, 0x78, 0x5C, 0x00, 0x0F, 0x84, 0xAF, 0x00, 0x00, 0x00};
constexpr std::uint8_t kRefuse[] = {0x32, 0xC0, 0x48, 0x83, 0xC4, 0x28, 0xC3};

constexpr std::uint8_t kReturnFalse[] = {0x32, 0xC0, 0xC3};

}  // namespace

void MakeRefuse(void* function) {
    DWORD was = 0;
    if (!VirtualProtect(function, sizeof(kReturnFalse), PAGE_EXECUTE_READWRITE, &was)) throw std::runtime_error("voice: the set-up's code could not be made writable");
    std::memcpy(function, kReturnFalse, sizeof(kReturnFalse));
    FlushInstructionCache(GetCurrentProcess(), function, sizeof(kReturnFalse));
    if (!VirtualProtect(function, sizeof(kReturnFalse), was, &was)) throw std::runtime_error("voice: the set-up's code could not be protected again");
}

void KeepVoiceOff() {
    HMODULE module = nullptr;
    const auto until = std::chrono::steady_clock::now() + std::chrono::minutes(1);
    while ((module = GetModuleHandleW(L"engine.dll")) == nullptr) {
        if (std::chrono::steady_clock::now() > until) throw std::runtime_error("voice: engine.dll was not loaded within a minute");
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    const auto engine = reinterpret_cast<std::uintptr_t>(module);
    const auto recorder = [&] { return *reinterpret_cast<void* const volatile*>(engine + kRecorder); };
    if (std::memcmp(reinterpret_cast<const void*>(engine + kVoiceInit), kGate, sizeof(kGate)) != 0 ||
        std::memcmp(reinterpret_cast<const void*>(engine + kRefusal), kRefuse, sizeof(kRefuse)) != 0)
        throw std::runtime_error("voice: engine.dll's voice set-up is not the code this was read from");
    if (recorder()) throw std::runtime_error("voice: the game had set voice up already");
    MakeRefuse(reinterpret_cast<void*>(engine + kVoiceInit));
    if (recorder()) throw std::runtime_error("voice: the game set voice up before it was shut");
    cameraunlock::logging::Line("voice is off in process %lu", GetCurrentProcessId());
}

}  // namespace uht::respawn::dev
