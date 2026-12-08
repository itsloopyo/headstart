// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "torch.h"

#include <atomic>
#include <cstring>

#include <cameraunlock/logging/file_log.h>

#include "live_light.h"
#include "view_hook.h"

namespace uht::nms::torch {
namespace {

namespace log = ::cameraunlock::logging;

Torch g_torch;
std::atomic<bool> g_loggedTurning{false};

void OnTorch(CONTEXT& context) {
    const std::optional<view::Pair> pair = view::LastPair();
    if (!pair) return;
    float direction[4], up[4];
    std::memcpy(direction, &context.FltSave.XmmRegisters[g_torch.registers[0]], sizeof(direction));
    std::memcpy(up, &context.FltSave.XmmRegisters[g_torch.up], sizeof(up));
    Turn(direction, up, pair->clean, pair->drawn, uht::view::LightMultiplier());
    for (const int reg : g_torch.registers) std::memcpy(&context.FltSave.XmmRegisters[reg], direction, sizeof(direction));
    if (!g_loggedTurning.exchange(true))
        log::Line("torch: the beam is turned with the head (x%.2f), first to direction %.3f %.3f %.3f", uht::view::LightMultiplier(), direction[0],
                  direction[1], direction[2]);
}

}  // namespace

breakpoint::Trap Install(const Torch& torch, std::uintptr_t moduleBase) {
    g_torch = torch;
    log::Line("torch: the torch update (RVA 0x%X) is to be trapped at RVA 0x%X, its direction at player +0x%X in xmm%d and xmm%d, the body's up in xmm%d",
              torch.update, torch.at, torch.direction, torch.registers[0], torch.registers[1], torch.up);
    return {moduleBase + torch.at, OnTorch};
}

}  // namespace uht::nms::torch
