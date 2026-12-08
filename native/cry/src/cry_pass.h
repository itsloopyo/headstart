// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include "cry_code.h"
#include "cry_discovery.h"

// The render pass a frame is drawn through, as discovery finds it from the
// engine core (cry_discovery.h): where the head pose can go into a copy of the
// view camera instead of the camera itself, and what reads the camera between
// frames. Each step is found or refused on its own, with the reason.
namespace uht::cry {

// CCamera::operator=, which ISystem::SetViewCamera tail-calls on this + the
// view camera's offset.
std::uintptr_t CameraAssign(const Module& m, const Discovery& core);

// sizeof(CCamera) where SetViewCamera copies the camera with memcpy and hands
// it the size itself (`add rcx, <camera>; mov r8d, <size>; jmp memcpy`, Crysis);
// nothing for the `jmp CCamera::operator=` form, which CameraAssign reads.
std::optional<std::uint32_t> CopiedCameraSize(const Module& m, const Discovery& core);

// sizeof(CCamera): the end of the furthest field CCamera::operator= stores
// through this before its first ret, rounded up to 8. Stores through an
// address taken in the camera, as a copy loop makes, are not followed; taking
// one at or past that end refuses, as does a jump back or through a register,
// a branch to before its start or past that ret, a block copy, a call handed
// the camera, an address in it with an index register, or an add, shift or
// other change worked out from a register holding it.
std::optional<std::uint32_t> FindCameraSize(const Module& m, std::uintptr_t assign, std::string& why);

// The pass info builder: the one call in ISystem::Render's head part handed a
// stack slot and this + the view camera's offset.
std::optional<std::uintptr_t> FindPassInfo(const Module& m, const Discovery& core, std::string& why);

// The pass info field the builder keeps the pass's camera in: what the one
// function its head part hands its own pass info and camera stores a call's
// result at.
std::optional<std::int32_t> FindPassCameraField(const Module& m, std::uintptr_t builder, std::string& why);

// The 3D engine's rendering camera: the one module global CCamera::operator=
// fills from a pass info's camera, directly or through a function handed it. A
// call to it from code the unwind table does not cover refuses when a lea of a
// writable global lies between it and the covered code before it, and is passed
// over otherwise. A call from a part chained to a function refuses when rcx
// holds a global there, or holds what the function left in it or what the walk
// cannot follow and the function takes the address of a global anywhere; it is
// passed over otherwise.
std::optional<std::uintptr_t> FindRenderingCamera(const Module& m, std::uintptr_t assign, std::int32_t field,
                                                  std::string& why);

// The occlusion prep: what the scene render RenderWorld hands its pass info
// to gives a cull buffer global and the pass's camera.
std::optional<std::uintptr_t> FindCullPrep(const Module& m, std::int32_t field, std::string& why);

// The coverage buffer prep, which the 3D engine runs outside Render on the view
// camera (and elsewhere on other cameras): the one function that names the job
// it starts, "PrepareOcclusion", every call to which hands it the same module
// global's pointer plus an offset, the cull thread. A jump to it from a function
// the unwind table knows, or a call handing it anything else, refuses. Code the
// table does not know is followed only through Prey's two leaves, and neither
// when a direct branch lands on its jump: an adjustor thunk, `add rcx, imm;
// jmp`, after padding and held in no table, and a tail jump straight after
// `mov rcx, [rip+global]`.
std::optional<std::uintptr_t> FindOcclusionPrep(const Module& m, std::string& why);

// The interaction magnetism's screen box test, found from the console
// variables that size the box: the one function that loads both boxes they
// are copied into off its this.
std::optional<std::uintptr_t> FindMagnetismTest(const Module& m, const std::string& widthName,
                                                const std::string& heightName, std::string& why);

}  // namespace uht::cry
