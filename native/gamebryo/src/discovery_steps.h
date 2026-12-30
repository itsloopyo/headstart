// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "discovery_core.h"

// Discovery's steps, run in this order by Discover (gamebryo_discovery.cpp):
// each fills its part of the bindings and reads what the steps before it
// filled. The helpers after them are exposed for the tests.

namespace uht::gamebryo::discovery {

// ---- the steps -----------------------------------------------------------------

void DiscoverCommands(Image& image, Bindings& bindings, const Request& request);

void DiscoverMenus(Image& image, Bindings& bindings, const Request& request);

void DiscoverCamera(Image& image, Bindings& bindings);

void DiscoverRenderPasses(Image& image, Bindings& bindings);

void DiscoverConsole(Image& image, Bindings& bindings);

void DiscoverReticle(Image& image, Bindings& bindings);

void DiscoverRig(Image& image, Bindings& bindings);

void DiscoverShownBody(Image& image, Bindings& bindings);

void DiscoverThirdPersonRoot(Image& image, Bindings& bindings);

void DiscoverGameplay(Image& image, Bindings& bindings);

void DiscoverAimPick(Image& image, Bindings& bindings);

void DiscoverFrame(Image& image, Bindings& bindings);

void DiscoverSeenRooms(Image& image, Bindings& bindings);

void DiscoverCollisionFilter(Image& image, Bindings& bindings);

void DiscoverRayQuery(Image& image, Bindings& bindings);

void ValidateCallContracts(Image& image, Bindings& bindings);

// ---- their helpers --------------------------------------------------------------

// A process query: loads the actor's process (mov ecx,[this+P]) and makes
// one virtual call or tail jump through its slot S, as New Vegas
// (mov eax,[edx+S]; call eax, receiver spilled) or Fallout 3
// (mov eax,[eax+S]; jmp eax, or call/jmp [eax+S]). {P, S}, or {0, 0}.
std::pair<uint32_t, uint32_t> ProcessQuery(Image& image, uint32_t target);

// The collision layers' name table, indexed by layer: the table of string
// pointers starting at "UNIDENTIFIED" that code indexes by four.
uint32_t LayerTable(Image& image);

// The layer whose name is `name`.
uint32_t NamedLayer(Image& image, uint32_t table, const char* name);

// NiFrustum's orthographic byte, from its viewer string's reads; refuses
// unless the floats are left, right, top, bottom, near and far from +0.
int32_t FrustumOrtho(Image& image);

// The first of NiFrustumPlanes' side planes: the plane `builder` stores into
// its object first on both paths of its test of the orthographic byte.
uint32_t SidePlanes(Image& image, uint32_t builder, int32_t ortho);

// The bytes the callers of NiCamera's constructor allocate for it.
uint32_t CameraSize(Image& image, uint32_t cameraVtable);

// NiNode's children array and 16-bit count, from the method of NiNode's
// that indexes the array and reads each child's `parent` member.
std::pair<uint32_t, uint32_t> NodeChildren(Image& image, uint32_t nodeVtable, uint32_t parent);

uint32_t MenuId(Image& image, const char* name, uint32_t lower, uint32_t upper);

std::vector<std::pair<uint32_t,uint32_t>> MenuPredicates(const Code& code);

// Tile::SetFloat(trait, value, propagate), thiscall, ret 12: reads the trait
// (mov or push), the value as a float (fld or movss) and the bool as a byte
// (movzx or cmp byte). New Vegas spills its receiver; Fallout 3 keeps it in ecx.
bool FloatTileSetter(Image& image, uint32_t target);

// Each load of the SceneGraph global in `function` whose register is next
// touched, on a straight line no branch lands in, by `mov reg,[reg+camera]`:
// the address of its absolute operand. Any other use of a loaded scene graph,
// or a load that is not a plain register move, fails. The function must run
// unbroken from its entry to its last load, but for alignment nops, and have
// no jump table, whose targets decoding does not follow, so every load is the
// function's own and every branch into it is seen.
std::vector<uint32_t> SceneCameraLoads(Image& image, uint32_t function, uint32_t sceneGraph, uint32_t camera);

struct MemberCall { uint32_t target, offset; };

struct MemberStore { uint32_t offset, width, value; };

struct Constructor {
    std::vector<MemberCall> calls;
    std::vector<MemberStore> stores;
};

Constructor ReadConstructor(Image& image, uint32_t target);

uint32_t StoredDefault(const Constructor& constructor, uint32_t width, uint32_t value);

}  // namespace uht::gamebryo::discovery
