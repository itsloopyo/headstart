// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// hpl_scan <exe>: maps a copy of an HPL exe as the loader would and prints
// everything the backend's discovery finds in it, or why a part was not found.
// Offline proof that discovery still reads a build.

#include <cstdio>
#include <exception>

#include "code.h"
#include "discover.h"
#include "map_image.h"

using namespace uht::hpl;
namespace code = ::uht::lionhead::code;

namespace {

unsigned U(std::uintptr_t v) { return static_cast<unsigned>(v); }
unsigned O(std::int32_t v) { return static_cast<unsigned>(v); }

void PrintCore(const found::Core& c) {
    if (c.generation == found::Generation::Hpl2) {
        std::printf("HPL2: render %08X base [%08X]+%X player camera +%X player active +%X input state: vtable %08X state +%X\n", U(c.render),
                    U(c.base), O(c.player), O(c.playerCamera), O(c.active.offset), U(c.input.vtable), O(c.input.state));
        return;
    }
    std::printf("HPL1: update render list %08X render %08X scene camera +%X world +%X base [%08X]+%X player camera +%X player active +%X\n",
                U(c.updateRenderList), U(c.render), O(c.sceneCamera), O(c.sceneWorld), U(c.base), O(c.player), O(c.playerCamera), O(c.active.offset));
    const found::ButtonHandler& b = c.buttons;
    std::printf("button handler: update %08X state +%X play %d, panels:", U(b.update), O(b.state), b.game);
    for (const found::Panel& p : b.panels) {
        std::printf(" [");
        for (const std::int32_t d : p.path) std::printf("+%X", O(d));
        if (p.getter) std::printf(" %08X()]", U(p.getter));
        else std::printf(" byte +%X]", O(p.byte));
    }
    std::printf("\n");
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: hpl_scan <Amnesia.exe | Amnesia_NoSteam.exe>\n");
        return 2;
    }
    try {
        const code::Code code(code::FromHeaders(::uht::lionhead::tools::MapImage(argv[1])));
        const found::Found f = found::Discover(code);
        const found::Core& c = f.core;
        const found::CameraLayout& k = c.camera;
        PrintCore(c);
        std::printf("camera: position +%X pitch +%X yaw +%X roll +%X fov +%X aspect +%X near +%X rotate mode +%X dirty", O(k.position), O(k.pitch),
                    O(k.yaw), O(k.roll), O(k.fov), O(k.aspect), O(k.nearClip), O(k.rotateMode));
        for (const std::int32_t d : k.dirty) std::printf(" +%X", O(d));
        std::printf("\n%zu script functions\n", f.scripts.size());
        if (const auto& p = f.physics.value) {
            std::printf("physics: chain");
            for (const std::int32_t d : p->chain) std::printf(" +%X", O(d));
            std::printf(" world vtable %08X cast ray slot +%X cast ray %08X character +%X collides +%X\n", U(p->worldVtable), O(p->castRaySlot),
                        U(p->castRay), O(p->bodyIsCharacter), O(p->bodyCollides));
        } else {
            std::printf("physics: none: %s\n", f.physics.why.c_str());
        }
        if (const auto& x = f.crosshair.value)
            std::printf("crosshair: DrawHud %08X DrawGfx %08X from %08X HUD set +%X virtual size +%X\n", U(x->drawHud), U(x->drawGfx), U(x->drawnFrom),
                        O(x->hudSet), O(x->virtualSize));
        else std::printf("crosshair: none: %s\n", f.crosshair.why.c_str());
        if (const auto& x = f.cursor.value) {
            std::printf("cursor: OnDraw %08X draw %08X sized %08X cursor +%X rests at (%.0f, %.0f), from", U(x->onDraw), U(x->draw), U(x->drawSized),
                        O(x->cursor), x->centre[0], x->centre[1]);
            for (const std::uintptr_t a : x->drawnFrom) std::printf(" %08X", U(a));
            std::printf("\n");
        } else {
            std::printf("cursor: none: %s\n", f.cursor.why.c_str());
        }
        if (const auto& h = f.hands.value) {
            std::printf("hands: chain");
            for (const std::int32_t d : h->chain) std::printf(" +%X", O(d));
            std::printf(" held");
            for (const std::int32_t d : h->held) std::printf(" +%X", O(d));
            std::printf(" name +%X (text +%X size +%X capacity +%X) entity +%X of the %s, SetMatrix %08X local matrix +%X", O(h->name),
                        O(h->text.text), O(h->text.size), O(h->text.capacity), O(h->entity), h->entityOfHands ? "hands" : "held model",
                        U(h->setMatrix), O(h->localMatrix));
            if (h->vtable) std::printf(" vtable %08X", U(h->vtable));
            std::printf("\n");
        } else {
            std::printf("hands: none: %s\n", f.hands.why.c_str());
        }
    } catch (const std::exception& e) {
        std::printf("FAILED: %s\n", e.what());
        return 1;
    }
    return 0;
}
