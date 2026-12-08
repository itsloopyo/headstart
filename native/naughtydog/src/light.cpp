// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <Windows.h>

#include <mutex>
#include <stdexcept>

#include <cameraunlock/logging/file_log.h>

#include "feature_log.h"
#include "view_state.h"

namespace uht::nd::view {
namespace {

namespace log = ::cameraunlock::logging;

// The player's flashlight, turned with the head by the player's LightMultiplier, in the frame's own copy of the table
// of flashlights, which the job gathering the frame's lights reads the beam from (3fe9f0, 1.6.10721.0105); the game's
// table, which the flashlights' update reads, is left as it was. The turn is the one the frame's render camera was
// posed with: the newest posed frame whose camera is the one the frame's parameters hold and which that camera still
// shows, turned once.
void TurnLight(std::uint8_t* frame) {
    const found::Found::Flashlights& l = g->flashlights;
    auto* copy = At<std::uint8_t*>(frame, l.frameCopy);
    if (!copy) throw std::runtime_error("the frame's parameters hold no copy of the table of flashlights");
    std::uint8_t* slot = copy + static_cast<std::size_t>(l.playerSlot) * l.slotBytes;
    if (l.drawn) {
        const int state = slot[l.flags];
        const int drawnNow = (state & l.drawn->mask) == l.drawn->value ? 1 : 0;
        if (drawnNow != g->lightState.exchange(drawnNow))
            log::Line("light: the player's flashlight (slot %u) is %s (state 0x%02X)", l.playerSlot, drawnNow ? "drawn" : "not drawn",
                      static_cast<unsigned>(state));
    }
    auto* camera = At<std::uint8_t*>(frame, g->frameCamera);
    Camera clean, drawn;
    bool found = false;
    if (camera) {
        const V3 shows = Read(camera, g->layout.dir);
        std::lock_guard<std::mutex> lock(g->viewLock);
        for (std::uint64_t k = 0; k < std::size(g->posedFrames) && !found; ++k) {
            State::PosedFrame& p = g->posedFrames[(g->posedFrameNext - 1 - k) % std::size(g->posedFrames)];
            if (p.camera != camera) continue;
            found = true;
            if (p.lit || Length(p.drawn.dir - shows) > 1e-4) return;
            p.lit = true;
            clean = p.clean;
            drawn = p.drawn;
        }
    }
    if (found != g->lightFound.exchange(found))
        log::Line(found ? "light: the frame's camera is a posed one again, and the beam turns with the head"
                        : "light: the frame's camera is not one this backend posed, so the beam is left as the game aims it");
    if (!found) return;
    float* d = reinterpret_cast<float*>(slot + l.direction);
    const V3 was{d[0], d[1], d[2]};
    const V3 turned = TurnedWithHead(clean, drawn, was, uht::view::LightMultiplier());
    d[0] = static_cast<float>(turned.x);
    d[1] = static_cast<float>(turned.y);
    d[2] = static_cast<float>(turned.z);
    const double view = DegreesFromCos(Dot(clean.dir, drawn.dir));
    if (view <= 1.0 || Length(was) < 1e-6) return;
    if (!g->loggedLight.exchange(true))
        log::Line("light: the player's flashlight in the frame's copy turns with the head at %.2fx", uht::view::LightMultiplier());
    const std::uint64_t now = GetTickCount64();
    if (now - g->lightLoggedAt.load() > kLightLogMs) {
        g->lightLoggedAt = now;
        const double beam = DegreesFromCos(Dot(was, turned) / (Length(was) * Length(turned)));
        log::Line("light: the view is turned %.1f degrees and the beam (%.2f %.2f %.2f) %.1f degrees from where the game aims them", view, was.x, was.y,
                  was.z, beam);
    }
}

}  // namespace

std::uint64_t __fastcall Collect(std::uint8_t* frame, std::uint64_t a2, std::uint64_t a3, std::uint64_t a4, std::uint64_t a5) {
    if (!g->failed && !g->lightFailed) {
        try {
            TurnLight(frame);
        } catch (const std::exception& e) {
            g->lightFailed = true;
            log::Line("FATAL: light: turning the flashlight threw, so it is left as the game aims it from here: %s", e.what());
            feature::Off("light-follow", "turning the flashlight threw");
        }
    }
    return g->collect(frame, a2, a3, a4, a5);
}

}  // namespace uht::nd::view
