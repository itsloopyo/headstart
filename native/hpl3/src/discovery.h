// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "code_shapes.h"
#include <cameraunlock/memory/memory_view.h>
#include "registry.h"

// Everything the HPL3 backend reads or hooks, found in the running game without
// a byte signature or a per-build address: functions through the engine's own
// script registrations, and struct offsets out of the bodies of the accessors it
// registered for them.
namespace uht::hpl3 {

// The camera's members, out of cCamera's own accessors.
struct CameraLayout {
    std::uint32_t position = 0;        // cVector3f, metres
    std::uint32_t pitch = 0, yaw = 0, roll = 0;  // radians
    std::uint32_t fov = 0;             // vertical, radians
    std::uint32_t aspect = 0;
    std::uint32_t rotateMode = 0;      // int, an eCameraRotateMode
    std::int32_t rotateModeMatrix = 0;  // the listing's eCameraRotateMode_Matrix
    std::uint32_t rotationMatrix = 0;  // cMatrixf, the orientation transposed
    // The lazy-rebuild bytes the angle and position setters raise, and the ones
    // the rotation matrix setter raises. Writing a member without raising them
    // leaves the engine drawing through the matrices it built last tick.
    std::vector<std::uint32_t> poseDirty;
    std::vector<std::uint32_t> matrixDirty;
    // The bytes cCamera::SetFOV raises, so the projection is built again from a written FOV;
    // empty where the setter is not found, and GameFov is then not drawn.
    std::vector<std::uint32_t> fovDirty;
};

struct Discovery {
    CameraLayout camera;
    std::uint32_t viewportCamera = 0;   // cViewport::GetCamera
    std::uint32_t playerCamera = 0;     // cLuxPlayer::GetCamera

    // Zero-argument functions the backend calls.
    std::uintptr_t getPlayer = 0;       // cLux GetPlayer() -> cLuxPlayer*
    std::uintptr_t playerIsActive = 0;  // cLuxPlayer::IsActive() -> bool
    std::uintptr_t getGamePaused = 0;   // cLux GetGamePaused() -> bool
    std::uintptr_t getViewport = 0;     // cLux GetViewport() -> cViewport*
    std::uintptr_t getCurrentMap = 0;   // cLux GetCurrentMap() -> cLuxMap*, null between maps

    // cLux GetClosestBody(start, dir, length, &distance, &normal): the first
    // solid body along a line, for the lean and the aim depth.
    std::uintptr_t closestBody = 0;

    // cScene::RenderViewport(scene, viewport, frameTime, flags): the one direct
    // caller of cCamera::GetExtendedFrustum, which it calls first.
    std::uintptr_t renderViewport = 0;

    // What the game's crosshair is drawn with, for a profile with a [reticle]:
    // cImGui::DrawGfx(gfx, pos, size, colour, four corner colours), every
    // sprite's draw; cImGuiGfx::GetFile() -> const tString&, the sprite's file;
    // and cLux GetHudVirtualSize() -> const cVector2f&, the GUI's extent. All
    // zero, with hudMissing saying why, when the game does not register them.
    std::uintptr_t drawGfx = 0;
    std::uintptr_t gfxFile = 0;
    std::uintptr_t hudVirtualSize = 0;
    std::string hudMissing;
    // The older GUI a [reticle] with centred_gui draws through:
    // cGuiSet::DrawGfx(cGuiGfxElement@, const cVector3f&in), its first
    // overload; cGuiGfxElement::GetImageSize() -> const cVector2f&;
    // cLux GetGameHudSet() -> cGuiSet@; and cLux GetHudVirtualCenterSize() ->
    // const cVector2f&, the extent the HUD set's middle is half of. All zero,
    // with guiMissing saying why, when the game does not register them.
    std::uintptr_t guiDrawGfx = 0;
    std::uintptr_t guiImageSize = 0;
    std::uintptr_t gameHudSet = 0;
    std::uintptr_t hudCenterSize = 0;
    std::string guiMissing;

    // The lights a [[follow]] turns with the head: cLuxMap::GetWorld's member,
    // the std::list<iLight*> cWorld::GetLightIterator walks, iLight's local and
    // world matrices (row-major cMatrixf, translation in the last column),
    // GetName() -> const tString&, and SetMatrix / SetWorldMatrix(const
    // cMatrixf&). All zero, with lightsMissing saying why, when the game does
    // not register them in those shapes.
    std::uint32_t mapWorld = 0;
    std::uint32_t worldLights = 0;
    std::uint32_t lightLocalMatrix = 0;
    std::uint32_t lightWorldMatrix = 0;
    std::uintptr_t lightName = 0;
    std::uintptr_t lightSetMatrix = 0;
    std::uintptr_t lightSetWorldMatrix = 0;
    std::string lightsMissing;

    // The body a [head] turns, found by name in the current map and turned
    // through its bones. cLuxMap::GetEntityByName is registered as a wrapper
    // that takes its map last; entityByName is the member function it hands
    // on to, (map, name, type, class name), with entityTypeAny the listing's
    // eLuxEntityType_LastEnum (any type). iLuxEntity::GetMeshEntity ->
    // cMeshEntity*, cMeshEntity::GetBoneStateFromName(name) -> cBoneState*,
    // cMeshEntity::ResetGraphicsUpdated(); cBoneState's local and world
    // matrices (row-major cMatrixf, world = parent's world * local), its parent
    // node, and SetMatrix(local, set children updated). All zero, with
    // bodyMissing saying why, when the game does not register them so.
    std::uintptr_t entityByName = 0;
    std::int32_t entityTypeAny = 0;
    std::uintptr_t meshEntity = 0;
    std::uintptr_t boneFromName = 0;
    std::uintptr_t resetGraphics = 0;
    std::uint32_t boneLocalMatrix = 0;
    std::uint32_t boneWorldMatrix = 0;
    std::uint32_t boneParent = 0;
    std::uintptr_t boneSetMatrix = 0;
    std::string bodyMissing;
};

struct Result {
    std::optional<Discovery> found;
    std::string why;
    std::vector<std::string> notes;  // what was found, for the log
};

// Finds everything the backend needs in the game's code through `registry`.
// Nothing found when a required part is missing, with why; an optional set the
// game lacks is left zero, with its ...Missing saying why.
Result Discover(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const cameraunlock::memory::CodeMap& code, const Registry& registry);

}  // namespace uht::hpl3
