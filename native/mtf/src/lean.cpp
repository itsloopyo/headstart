// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "lean.h"

#include <Windows.h>
#include <intrin.h>

#include <atomic>
#include <bitset>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

#include "hook.h"
#include "lean_find.h"
#include "mem.h"
#include "mtf_math.h"
#include "props.h"

#pragma intrinsic(_ReturnAddress)

namespace uht::mtf::lean {
namespace {

namespace log = ::cameraunlock::logging;
namespace cam = ::cameraunlock::camera;

// thiscall(system, wanted, from, sphere, filter), popping its four arguments.
using CheckFn = int(__fastcall*)(void* self, void* edx, float* wanted, const float* from, const float* sphere, void* filter);
// MtDTI's newInstance (thiscall on the class's DTI) and MtObject's deleting
// destructor (thiscall, flags; 1 frees), at the slots lean_find reads.
using NewInstanceFn = void*(__fastcall*)(void* dti, void* edx);
using DeleteFn = void*(__fastcall*)(void* self, void* edx, unsigned flags);
constexpr unsigned kDeleteFrees = 1;

// How much of the camera's stack, from the filter on, the filter and the
// sCollision::Node it points to are looked for in.
constexpr std::size_t kFilterSpan = 0x200;
// A move this much short of the lean asked for is a wall.
constexpr float kShortCm = 0.01f;
// How many leans in a row may go by with no new check of the camera's before
// its filter is too old to use (what it points to may be gone).
constexpr int kStaleCasts = 3;

struct State {
    std::uintptr_t system = 0;
    std::set<std::uint32_t> systemVtables, nodeVtables;
    std::uintptr_t nodeDti = 0;
    int newInstanceSlot = 0, deleteSlot = 0;
    // The running image, for the code the node's slots must lead into.
    const image::Image* image = nullptr;
    std::set<std::uintptr_t> returns;
    float radiusCm = 0;

    std::mutex lock;
    // The camera's last filter, with the place of its node pointer and of the
    // words pointing into the filter itself; `learnt` counts the checks it
    // came from.
    std::vector<std::uint8_t> filter;
    std::size_t nodeAt = 0;
    std::vector<std::size_t> inside;
    std::uint64_t learnt = 0;
    // Only Cast reads these.
    std::uint64_t castFrom = 0;
    int castsSince = 0;
    // The filter's copy each cast patches, kept so a cast does not allocate.
    std::vector<std::uint8_t> castFilter;
    std::vector<std::size_t> castInside;

    // Set when a call into the game's code cannot be made as found: what it
    // made may be left half done, so the lean is not checked against walls again.
    std::atomic<bool> off{false};

    std::mutex sayLock;
    // Transparent, so a state already said is found without making a string.
    std::set<std::string, std::less<>> said;
    // The filter's words found holding a stack address, each said once: which ones do so
    // changes from frame to frame, so a set of their combinations would grow and log on and on.
    std::bitset<kFilterSpan / 4> staleSaid;
};
State* g = nullptr;
CheckFn g_check = nullptr;

// Each state once: the query runs every frame.
void Say(const char* what) {
    {
        std::lock_guard<std::mutex> l(g->sayLock);
        if (g->said.find(what) != g->said.end()) return;
        g->said.emplace(what);
    }
    log::Line("lean: %s", what);
}

void Fault(const char* what) {
    if (g->off.exchange(true)) return;
    log::Line("lean: %s, so leans are no longer kept out of walls", what);
}

bool IsNode(std::uintptr_t p) {
    std::uint32_t vt = 0;
    return mem::ReadU32(p, vt) && g->nodeVtables.count(vt);
}

// The camera's filter as it hands it to its check: its bytes up to the
// sCollision::Node it points to on the camera's stack (the node follows it
// there).
void Learn(std::uintptr_t filter, const float* sphere) {
    const auto* tib = reinterpret_cast<const NT_TIB*>(NtCurrentTeb());
    const auto lo = reinterpret_cast<std::uintptr_t>(tib->StackLimit), hi = reinterpret_cast<std::uintptr_t>(tib->StackBase);
    if (filter < lo || filter >= hi) {
        Say("the camera's filter is not on its stack, so a lean is not kept out of walls");
        return;
    }
    const std::size_t span = std::min<std::size_t>(kFilterSpan, hi - filter) & ~std::size_t{3};
    std::vector<std::uint8_t> bytes(span);
    if (!cameraunlock::memory::GuardedMemcpy(bytes.data(), reinterpret_cast<const void*>(filter), span)) return;
    std::size_t nodeAt = 0, length = 0;
    for (std::size_t i = 0; i + 4 <= span && !length; i += 4) {
        std::uint32_t v = 0;
        std::memcpy(&v, bytes.data() + i, 4);
        if (v > filter && v - filter < span && (v - filter) % 4 == 0 && IsNode(v)) nodeAt = i, length = v - filter;
    }
    if (!length || nodeAt >= length) {
        Say("the camera's filter names no sCollision::Node after it, so a lean is not kept out of walls");
        return;
    }
    // A word pointing into the filter itself is pointed into the copy when
    // the copy is used. Other words pointing at the stack are what the
    // camera's frame held there before (they come and go between frames):
    // zeroed in the copy.
    std::vector<std::size_t> inside;
    std::string stale;
    std::unique_lock<std::mutex> said(g->sayLock);
    for (std::size_t i = 0; i + 4 <= length; i += 4) {
        std::uint32_t v = 0;
        std::memcpy(&v, bytes.data() + i, 4);
        if (i == nodeAt || v < lo || v >= hi) continue;
        if (v >= filter && v - filter < length) {
            inside.push_back(i);
            continue;
        }
        std::memset(bytes.data() + i, 0, 4);
        if (g->staleSaid.test(i / 4)) continue;
        g->staleSaid.set(i / 4);
        char at[16];
        std::snprintf(at, sizeof at, " +0x%zX", i);
        stale += at;
    }
    said.unlock();
    if (!stale.empty()) log::Line("lean: the camera's filter held a stack address at%s, left out of the copy", stale.c_str());
    // Kept as offsets from the filter, rebased onto the copy when used.
    for (std::size_t i : inside) {
        std::uint32_t v = 0;
        std::memcpy(&v, bytes.data() + i, 4);
        v -= static_cast<std::uint32_t>(filter);
        std::memcpy(bytes.data() + i, &v, 4);
    }
    bytes.resize(length);
    std::lock_guard<std::mutex> l(g->lock);
    const bool first = g->filter.empty();
    g->filter = std::move(bytes);
    g->nodeAt = nodeAt;
    g->inside = std::move(inside);
    ++g->learnt;
    if (first) {
        float r = 0;
        std::memcpy(&r, sphere + 3, 4);
        log::Line("lean: the camera's own wall check gave its filter (%zu bytes, its node at +0x%zX); the camera's sphere is %.1f cm, the lean's %.1f",
                  length, nodeAt, r, g->radiusCm);
    }
}

int __fastcall Check(void* self, void* edx, float* wanted, const float* from, const float* sphere, void* filter) {
    if (!g->off.load() && g->returns.count(reinterpret_cast<std::uintptr_t>(_ReturnAddress())))
        Learn(reinterpret_cast<std::uintptr_t>(filter), sphere);
    return g_check(self, edx, wanted, from, sphere, filter);
}

// sCollision::Node's newInstance, read off its DTI's vtable. Called only when the slot holds the game's code; null
// with `notCode` set when it does not.
void* NewNode(bool& notCode) {
    std::uint32_t vt = 0, fn = 0;
    if (!mem::ReadU32(g->nodeDti, vt) || !mem::ReadU32(vt + 4 * g->newInstanceSlot, fn)) return nullptr;
    if (!g->image->InCode(fn)) {
        notCode = true;
        return nullptr;
    }
    return reinterpret_cast<NewInstanceFn>(fn)(reinterpret_cast<void*>(g->nodeDti), nullptr);
}

// Frees `node` through its deleting destructor; false, with nothing called, when its vtable does not read or the slot
// does not hold the game's code.
bool DeleteNode(void* node) {
    std::uint32_t vt = 0, fn = 0;
    if (!mem::ReadU32(reinterpret_cast<std::uintptr_t>(node), vt) || !mem::ReadU32(vt + 4 * g->deleteSlot, fn) || !g->image->InCode(fn))
        return false;
    reinterpret_cast<DeleteFn>(fn)(node, nullptr, kDeleteFrees);
    return true;
}

cam::LeanObstruction Cast(void*, const cameraunlock::math::Vec3& start, const cameraunlock::math::Vec3& direction, float maxDistance) {
    cam::LeanObstruction out;
    if (g->off.load()) return out;
    std::vector<std::uint8_t>& filter = g->castFilter;
    std::vector<std::size_t>& inside = g->castInside;
    std::size_t nodeAt = 0;
    std::uint64_t learnt = 0;
    {
        std::lock_guard<std::mutex> l(g->lock);
        filter.assign(g->filter.begin(), g->filter.end());
        inside.assign(g->inside.begin(), g->inside.end());
        nodeAt = g->nodeAt;
        learnt = g->learnt;
    }
    if (filter.empty()) {
        Say("the camera has not checked its eye against the walls yet, so this lean is not kept out of them");
        return out;
    }
    // The filter is the camera's from a check this frame or just before; one
    // older may point to what a load has freed.
    if (learnt != g->castFrom) g->castFrom = learnt, g->castsSince = 0;
    if (++g->castsSince > kStaleCasts) {
        Say("the camera has stopped checking its eye against the walls, so this lean is not kept out of them");
        return out;
    }
    for (std::size_t i : inside) {
        std::uint32_t v = 0;
        std::memcpy(&v, filter.data() + i, 4);
        v += static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(filter.data()));
        std::memcpy(filter.data() + i, &v, 4);
    }
    std::uint32_t system = 0, vt = 0;
    if (!mem::ReadU32(g->system, system) || !system || !mem::ReadU32(system, vt) || !g->systemVtables.count(vt)) {
        Say("the collision system is not there, so this lean is not kept out of walls");
        return out;
    }
    bool notCode = false;
    void* node = NewNode(notCode);
    if (notCode) {
        Fault("sCollision::Node's newInstance slot does not hold the game's code");
        return out;
    }
    if (!node) {
        Say("sCollision::Node's newInstance made nothing, so this lean is not kept out of walls");
        return out;
    }
    if (!IsNode(reinterpret_cast<std::uintptr_t>(node))) {
        // An MtObject all the same: its deleting destructor frees it.
        if (!DeleteNode(node)) Fault("sCollision::Node's newInstance made something else, and its destructor does not read as the game's code");
        else Fault("sCollision::Node's newInstance made something else");
        return out;
    }
    const auto n = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(node));
    std::memcpy(filter.data() + nodeAt, &n, 4);
    const V3 from = FromSharedPoint({start.x, start.y, start.z});
    const V3 dir = FromSharedDir({direction.x, direction.y, direction.z});
    alignas(16) float sphere[4] = {0, 0, 0, g->radiusCm};
    // A sphere let go already touching a wall is pushed out of it rather than
    // swept, so the eye is first pushed out where it stands (a check that goes
    // nowhere), and the lean swept from there.
    alignas(16) float a[4] = {static_cast<float>(from.x), static_cast<float>(from.y), static_cast<float>(from.z), 0};
    alignas(16) float a0[4] = {a[0], a[1], a[2], 0};
    // The collision system's vtable was checked above to be sCollision's; the check is the camera's own, hooked.
    int result = g_check(reinterpret_cast<void*>(system), nullptr, a, a0, sphere, filter.data());
    alignas(16) float b[4] = {static_cast<float>(a[0] + dir.x * maxDistance), static_cast<float>(a[1] + dir.y * maxDistance),
                              static_cast<float>(a[2] + dir.z * maxDistance), 0};
    result = g_check(reinterpret_cast<void*>(system), nullptr, b, a, sphere, filter.data());
    if (!DeleteNode(node)) {
        Fault("sCollision::Node's destructor does not read as the game's code");
        return out;
    }
    out.queried = true;
    // How far along the lean from the clean eye the sphere got.
    const double moved = (b[0] - from.x) * dir.x + (b[1] - from.y) * dir.y + (b[2] - from.z) * dir.z;
    if (result && std::isfinite(moved) && moved < maxDistance - kShortCm) {
        out.blocked = true;
        out.distance = static_cast<float>(std::max(0.0, moved));
    }
    Say("the lean is checked against the walls with the camera's own check");
    return out;
}

}  // namespace

void Install(const image::Image& img, const dti::Registry& reg, const uht::profile::CollisionShared& collision) {
    const dti::Class* camera = reg.Named("uCamera");
    const dti::Class* system = reg.Named("sCollision");
    const dti::Class* node = reg.Named("sCollision::Node");
    if (!camera || !system || !node) throw std::runtime_error("the lean's wall check needs uCamera, sCollision and sCollision::Node");
    const auto eye = props::Find(img, reg, *camera, "mCameraPos");
    if (!eye) throw std::runtime_error("the lean's wall check needs uCamera.mCameraPos");
    const WallCheck found = FindWallCheck(img, eye->offset);
    g = new State();
    g->system = found.system;
    g->returns = found.returns;
    g->systemVtables = reg.VtablesUnder(*system);
    g->nodeVtables = reg.VtablesUnder(*node);
    g->nodeDti = node->dti;
    g->image = &img;
    g->radiusCm = static_cast<float>(collision.radiusCm);
    if (g->systemVtables.empty() || g->nodeVtables.empty()) throw std::runtime_error("sCollision or sCollision::Node has no vtable");
    // The node newInstance makes carries the class's one vtable, which DeleteNode reads.
    if (node->vtables.size() != 1)
        throw std::runtime_error("sCollision::Node has " + std::to_string(node->vtables.size()) + " vtables of its own, not the one its deleting destructor is read off");
    std::uint32_t dtiVtable = 0;
    if (!img.U32(node->dti, dtiVtable) || !img.InData(dtiVtable))
        throw std::runtime_error("sCollision::Node's DTI at " + img.Name(node->dti) + " does not start with a vtable");
    g->newInstanceSlot = FindNewInstanceSlot(img, dtiVtable, node->size);
    g->deleteSlot = FindDeletingDestructorSlot(img, node->vtables.front());
    Hook(img, found.check, reinterpret_cast<void*>(&Check), reinterpret_cast<void**>(&g_check), "the camera's wall check");
    log::Line("lean: kept out of walls by the camera's own wall check %s on the collision system at %s, a %.1f cm sphere (sCollision::Node's "
              "newInstance at its DTI's slot %d, its deleting destructor at slot %d)",
              img.Name(found.check).c_str(), img.Name(found.system).c_str(), g->radiusCm, g->newInstanceSlot, g->deleteSlot);
}

uht::view::LeanQuery Query() {
    if (!g) return {};
    return {&Cast, nullptr};
}

}  // namespace uht::mtf::lean
