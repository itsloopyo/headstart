// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <functional>
#include <optional>

#include "config.h"
#include "discovery.h"
#include "engine_trace.h"
#include "entities.h"
#include "eyes.h"
#include "interfaces.h"
#include "profile.h"
#include "trackers.h"
#include "view_setup.h"

// The head pose goes into the CViewSetup CViewRender::RenderView is handed,
// for the length of that call: the world, the view model and the effects are
// drawn from the turned view, and the caller gets its own view back after. The
// player's own view angles, which the game aims with, are never written.
namespace uht::source {

// In split screen (the Left 4 Dead and Portal 2 branches) the client draws
// each local player's view in turn with that player's slot made the active
// one, so each slot gets its own tracker (uht::view::Trackers: player n on
// UdpPort + n - 1), its own pose and its own gates, read off its own player
// entity. A slot past the trackers' four is drawn clean.

// The last frame the pose was put into for the local player the client is
// drawing now (the active split-screen slot; player one's where the engine has
// no split screen); empty before that player's first. Game thread only.
const std::optional<FrameViews>& LastFrame();

// The split-screen slot the client is drawing now; 0 where the engine has no
// split screen. Game thread only.
int ActiveSplitScreenSlot();

// The last frame of the local player whose entity index is `entity`; empty
// when no local player is that entity. Game thread only.
const std::optional<FrameViews>& LastFrameOfEntity(int entity);

// The game rules' functions the profile's rules. paths read; null where the
// profile names none.
struct GameRules {
    using Query = bool(__cdecl*)();
    Query playerControlledZombies = nullptr;  // CTerrorGameRules::HasPlayerControlledZombies
};

// The surface the profile's cursor gate reads; set before Install when the
// profile turns that gate on.
void SetCursorGate(const Surface& surface);

// After Install: the held weapon's pass, drawn with a FOV of its own, is drawn
// from angles that put the aim where the world's projection puts it. Throws
// when the renderer's Push3DView cannot be detoured. `declared`: the profile names the weapon
// view, so a pass that is never found is a failure to tell the player of.
void InstallWeaponView(const RendererPush& push, const Image& engine, bool declared);

// After Install: the view model CalcViewModelView poses is moved, before the
// view is drawn, to where the weapon pass's own view would draw it with the
// last frame's head pose, so the pass needs no view of its own. A view with
// none carried still has its pass turned where InstallWeaponView is in. Throws when the detour does not go in.
void InstallViewModelCarry(const ViewModelCarry& carry, const Image& client);
// Handed each view model CalcViewModelView poses from then on, and whether the player is in the headset. Once, and it stays.
void ForEachViewModel(std::function<void(const void* viewModel, bool inside)> does);

// Detours RenderView. `vgui` is null when the profile's game UI gate is off,
// `entities` when the client's entities could not be read, `split` when the
// engine has no split screen. Throws when the detour
// does not go in.
void Install(const RenderBoundary& boundary, const Image& client, const EngineVGui* vgui, const EngineClient& engine,
             const SplitScreen* split, Entities* entities, GameRules rules, EngineTrace& trace, view::Trackers& trackers,
             const Config& config, Profile profile);

// The renderer's Push3DView as it is before it is detoured. Throws where the renderer is not as looked for.
struct PushShape {
    int arguments = 0, view = 0;  // how many it takes, and which of them the view is
};
PushShape ShapeOfPush(const RendererPush& push, const Image& engine);

// The engine lists what the world draws by the doorways it sees, and takes the
// middle of the picture for the middle of the view, which a lens's is not: for a lens it is given the whole view to do that
// by. No setting of the game's is written, as those that would do it are its cheats. Throws where the renderer is not as
// looked for, and then nobody can stand inside the game.
ListCalls FindListCalls(const RendererPush& push, const PushShape& shape, const Image& engine);

// After Install: the frame is drawn once for each eye while 3D or VR is on and the game is not on somebody else's server. The
// hooks that takes go in the first time it is. Nobody can stand inside the game for the reason
// in `notInside`, where there is one.
Eyes& InstallEyes(const EyesFound& found, const std::string& notInside);

}  // namespace uht::source
