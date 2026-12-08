// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include "rtti.h"

// What the backend needs from the Decima engine, found in the game's own
// reflection and code: classes and members by their RTTI names, functions by
// the names the game registers them under for its scripts, and the camera's
// render copy by its class's constructor and the shape of its code. Nothing is
// a fixed address; all of it is RVAs and offsets read from the image, so the
// game and the offline scan (tools/decima_scan.cpp) find the same.
namespace uht::decima::found {

// Class records (rtti.h) the backend tells objects apart by.
struct Classes {
    // The camera the game draws from, and the kinds of it a cutscene, death
    // and a flyover draw from instead (each derives from CameraEntity).
    std::uint32_t cameraEntity = 0, sequenceCamera = 0, deathCamera = 0, flyoverCamera = 0;
    // The components a third-person player camera is driven by: Death
    // Stranding's own and the engine's. Which of the two the player's camera
    // carries was not seen, so either counts.
    std::uint32_t thirdPersonCamera = 0, engineThirdPersonCamera = 0;
    // The character class the aim test (`isAiming`) takes.
    std::uint32_t humanoid = 0;
    // The player's camera mode, which a DSThirdPersonPlayerCameraComponent points
    // to, and that component's size, the span its pointer is looked for in.
    std::uint32_t cameraMode = 0, thirdPersonCameraSize = 0;
};

// CameraEntityRep, the render side's copy of a CameraEntity (EntityRep derives
// from DrawableObjectInstance). The game's logic keeps the entity; the copy is
// what the drawing side holds, so a pose put on the copy and never on the
// entity is meant to be drawn and not aimed by (read in the exe file,
// not seen in a run). Its slot 2 syncs it from the entity: it copies the
// entity's WorldTransform and its block of view properties (FOV, zoom, near
// and far planes) into the copy.
struct Rep {
    std::uint32_t vtable = 0, sync = 0;
    // The per-frame update every render copy shares, void (the copy, the frame).
    // When the copy's frame number (`frame`) is behind the frame's it takes the
    // frame's and, while bit 3 of the copy's flags is clear, writes the copy's
    // WorldTransform from the entity's current and previous ones. The sync did
    // not run in 15 s of a still camera in rig run dswatch-w (2026-11-24), while
    // the update wrote the copy's transform 5012 times, so a pose written by the
    // sync was overwritten at once; the copy is posed after the update instead.
    std::uint32_t update = 0, frame = 0;
    // In the copy: the entity it copies, its WorldTransform (decima_math.h
    // Transform), its FOV in degrees and its zoom, the FOV's divisor in
    // CameraEntity's own frustum builder. The frustum builder converts the FOV
    // through the aspect ratio as a horizontal one would be; that it is
    // horizontal was not checked against the game's settings.
    std::uint32_t entity = 0, transform = 0, fov = 0, zoom = 0;
};

// The functions the game registers for its scripts, by their exported names.
// The backend calls two; the other three are read for the fields they read,
// which the backend then reads itself.
struct Script {
    // Player_sExportedGetLocalPlayer: Player* (int index). Called.
    std::uint32_t getLocalPlayer = 0;
    // Humanoid_ExportedIsAiming: bool (Humanoid*), false for a null one. Called.
    std::uint32_t isAiming = 0;
    // Player_ExportedGetLastActivatedCamera takes a lock on the player, so its
    // read is done without it: the player's camera stack, an int count and an
    // array of `stackStride`-byte entries whose last one's field at
    // `stackField` points `stackCamera` bytes into the CameraEntity on top.
    std::uint32_t lastActivatedCamera = 0, stackCount = 0, stackEntries = 0, stackStride = 0, stackField = 0, stackCamera = 0;
    // Player_ExportedGetEntity: the Entity* of the character played, in the player.
    std::uint32_t getEntity = 0, playerEntity = 0;
    // Entity_ExportedIsDead: the byte of the entity's flags and its bit that is dead.
    std::uint32_t isDead = 0, deadFlags = 0, deadBit = 0;
};

// The game's own first-person (subjective) camera, which the player's camera
// stays in while the flag DSCameraInterface_sExportedSetEnableForceSubjectiveCameraMode
// (bool on, float seconds) writes is set. Read from that function for the
// backend to write the flag itself: the RVA of the global that points to the
// camera interface, the byte in it and the bit (`mask`) that is the flag, and
// the float of the seconds the camera takes to move into the subjective view.
struct Subjective {
    std::uint32_t interface = 0, flags = 0, seconds = 0;
    std::uint8_t mask = 0;
};

// Photo mode, as the player's DSCameraMode keeps it. `open` is the byte that is
// set while photo mode is open. `bar` is the camera mode's function that puts a
// reason photo mode may not open in its list, void (DSCameraMode*, u32 id, float
// seconds): it sets the seconds of the id already in the list or adds it. Each
// frame a reason with seconds left counts down and is dropped when they run out,
// and one with negative seconds stands; every reason in the list keeps photo
// mode from opening. The game's subjective camera puts in its reason,
// `subjectiveId`, with seconds -1 when it comes on and 1 when it goes off (read
// in ds.exe), so photo mode does not open while it is on and for a second after.
struct Photo {
    std::uint32_t open = 0, bar = 0, subjectiveId = 0;
};

struct Found {
    Classes classes;
    // Entity::Orientation, the entity's WorldTransform, and Entity::Components,
    // an EntityComponentContainer whose first member is the Array of components.
    // The WorldTransform's layout is read from its record and its members'
    // and refused unless it is decima_math.h's Transform.
    std::uint32_t entityTransform = 0, entityComponents = 0;
    // Where the Array of components keeps its count and its items, from the
    // Array type's own accessors.
    rtti::ArrayLayout componentArray;
    Rep rep;
    Script script;
    Subjective subjective;
    Photo photo;
    std::size_t recordsRead = 0;
};

// Throws saying what was not found: without all of it nothing can be posed.
Found Discover(const cameraunlock::memory::pe::Image& image);

}  // namespace uht::decima::found
