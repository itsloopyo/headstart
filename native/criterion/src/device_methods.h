// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>
#include <d3d9.h>

#include <string>

#include <cameraunlock/logging/file_log.h>

// IDirect3DDevice9's methods the view hooks: where they are, read from probe
// devices' tables, and hooking one on both kinds of device.
namespace uht::criterion::device {

// IDirect3DDevice9's methods by their place in its table.
inline constexpr int kReset = 16;
inline constexpr int kPresent = 17;
inline constexpr int kDrawPrimitive = 81;
inline constexpr int kDrawIndexedPrimitive = 82;
inline constexpr int kDrawPrimitiveUP = 83;
inline constexpr int kDrawIndexedPrimitiveUP = 84;
inline constexpr int kCreateVertexShader = 91;
inline constexpr int kSetVertexShader = 92;
inline constexpr int kSetVertexShaderConstantF = 94;
inline constexpr int kCreatePixelShader = 106;
inline constexpr int kSetPixelShader = 107;
inline constexpr int kSetPixelShaderConstantF = 109;

// d3d9 may give a device made with D3DCREATE_MULTITHREADED (Burnout's is)
// its own methods, which lock the device; both kinds are hooked.
enum Threading { kSingle, kMulti, kThreadings };

// The hooked methods' places in IDirect3DDevice9's table.
inline constexpr int kHooked[] = {kReset,
                                  kPresent,
                                  kSetVertexShaderConstantF,
                                  kSetPixelShaderConstantF,
                                  kDrawPrimitive,
                                  kDrawIndexedPrimitive,
                                  kDrawPrimitiveUP,
                                  kDrawIndexedPrimitiveUP,
                                  kCreateVertexShader,
                                  kSetVertexShader,
                                  kCreatePixelShader,
                                  kSetPixelShader};
inline constexpr int kHookedCount = static_cast<int>(sizeof(kHooked) / sizeof(kHooked[0]));

// The hooked methods of each kind of device, by their place in kHooked.
struct Methods {
    void* at[kHookedCount][kThreadings] = {};

    // Throws std::logic_error for a method that is not in kHooked.
    void* const (&Of(int method) const)[kThreadings];
};

// The device methods' addresses, from the tables of devices made for the
// purpose and released: the methods are d3d9.dll's, shared by every device
// made with the same threading. Measured in Burnout Paradise: its HAL device
// (hardware vertex processing, pure, multithreaded) uses the multithreaded
// probe's SetVertexShaderConstantF; the first Present checks the game's
// device against the hooked ones and logs it. Throws std::runtime_error when
// no probe device can be made.
Methods Probe();

// Hooks `target` with `detour`, the original into `original`, and logs it.
// Throws std::runtime_error when the hook does not go in.
void Hook(void* target, void* detour, void** original, const char* what);

// A method of both kinds of device: hooked once when they share it.
template <class Fn>
void HookBoth(void* const (&target)[kThreadings], Fn single, Fn multi, Fn (&original)[kThreadings], const char* what) {
    Hook(target[kSingle], reinterpret_cast<void*>(single), reinterpret_cast<void**>(&original[kSingle]), what);
    if (target[kMulti] == target[kSingle]) {
        original[kMulti] = original[kSingle];
        ::cameraunlock::logging::Line("view: a multithreaded device shares %s", what);
        return;
    }
    Hook(target[kMulti], reinterpret_cast<void*>(multi), reinterpret_cast<void**>(&original[kMulti]),
         (std::string(what) + " (multithreaded device)").c_str());
}

}  // namespace uht::criterion::device
