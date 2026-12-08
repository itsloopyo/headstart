// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <mutex>

#include <cameraunlock/logging/file_log.h>

#include "view_state.h"

namespace uht::nd::view {
namespace {

namespace log = ::cameraunlock::logging;

using LookRequestFn = void(__fastcall*)(void* controller, int priority, int chain, const float* target, float seconds, float rate,
                                        std::uint8_t mode);

// The player's head is turned by the game's own look-at IK, asked as the controller's own idle glance asks it (found at
// load, bfbcc1 to bfbd6f in 1.6.10721.0105): its priority, chain, blend rate and mode, the target point in r9 and the
// seconds the ask lasts at [rsp+0x20]. The request only stores these in the controller's slot for its priority (bfbb59
// to bfbbac), and the IK's update counts each slot's seconds down by the frame's time and follows the highest priority
// slot still above 0 (bfbf30 to bfbf91), so an ask made again each frame keeps the head turned, and one not made again
// lapses within kLookSeconds. The game's scripted looks at a higher priority come first. The target is 10 m down the
// drawn view.
constexpr double kHeadTurnOnDeg = 5.0, kHeadTurnOffDeg = 3.0;
constexpr double kLookMetres = 10.0;
constexpr float kLookSeconds = 0.25f;

void AskLook(std::uint8_t* player, const float* target) {
    auto* controller = At<std::uint8_t*>(player, g->lookAt.controller);
    const auto request = At<LookRequestFn>(At<const std::uint8_t*>(controller, 0), g->lookAt.request);
    const found::Found::LookAt::Ask& glance = *g->lookAt.glance;
    request(controller, static_cast<int>(glance.priority), static_cast<int>(glance.chain), target, kLookSeconds, glance.rate, glance.mode);
}

}  // namespace

void SayHead(bool turning, double degrees, const char* why) {
    if (turning == g->headTurning) return;
    g->headTurning = turning;
    if (turning) log::Line("head: turned %.1f degrees off the view, the character looks where the head does", degrees);
    else log::Line("head: %s, so the character's head goes back to the game", why);
}

void TurnHead(std::uint8_t* player) {
    if (!player) return SayHead(false, 0, "there is no player");
    FrameView v;
    {
        std::lock_guard<std::mutex> lock(g->viewLock);
        v = g->view;
    }
    if (!v.posed) return SayHead(false, 0, "the view was not posed last frame");
    const double turned = DegreesFromCos(Dot(v.clean.dir, v.drawn.dir));
    if (!(turned > (g->headTurning ? kHeadTurnOffDeg : kHeadTurnOnDeg))) return SayHead(false, turned, "the view is back near the aim");
    SayHead(true, turned, nullptr);
    const V3 at = v.drawn.pos + v.drawn.dir * kLookMetres;
    alignas(16) const float target[4] = {static_cast<float>(at.x), static_cast<float>(at.y), static_cast<float>(at.z), 1.0f};
    AskLook(player, target);
}

}  // namespace uht::nd::view
