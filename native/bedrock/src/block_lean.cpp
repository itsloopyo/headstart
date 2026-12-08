// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "block_lean.h"

#include <windows.h>

#include <cmath>
#include <cstring>

#include "cameraunlock/logging/file_log.h"
#include "cameraunlock/memory/safe_memory.h"
#include "entity_walk.h"
#include "lean_geometry.h"
#include "memory_probe.h"
#include "session_policy.h"

namespace uht::bedrock::lean {
namespace {

namespace log = cameraunlock::logging;

using GetBlockFn = const void*(__fastcall*)(void* blockSource, const int* pos);
using ShapeFn = float*(__fastcall*)(const void* legacy, float* out, const void* block, const void* region,
                                    const int* pos, const void* entity);

constexpr int kBlockSourceSlots = 16;
constexpr int kLegacySlots = 64;
// The shape slot is learnt from the ground under a standing player, two to
// five cells below the eye, since the top cell may be a path, farmland or snow,
// which have shapes of their own.
constexpr int kFirstDepthBelowEye = 2;
constexpr int kLastDepthBelowEye = 5;
// A lean is a head's reach; more cells than this is not one.
constexpr int kMaxCells = 512;
// The pose applier asks in centimetres; Bedrock's world is in metres.
constexpr float kCentimetresPerMetre = 100.0f;
// The bytes of one vtable slot, for the log's offsets.
constexpr int kSlotBytes = 8;
// A pick's ray shorter than this has no direction to lean along.
constexpr float kMinRayMetres = 0.001f;

bool g_available = false;
discovery::EntityLayout g_walk;
// Block -> its BlockLegacy, as getBlock's callers read it. Checked by what it
// leads to: the first legacy whose vtable holds the base collision shape fixes
// the slot, and every legacy read after must have its vtable in .rdata.
std::size_t g_legacyAt = 0;
std::size_t g_blockSourceBytes = 0;
std::uintptr_t g_rdataBegin = 0, g_rdataEnd = 0;
std::uintptr_t g_textBegin = 0, g_textEnd = 0;
const void* g_getBlock = nullptr;
const void* g_baseShape = nullptr;
float g_radius = 0.0f;

const void* g_checkedSourceVtable = nullptr;
int g_getBlockSlot = -1;
int g_shapeSlot = -1;
bool g_refusalLogged = false;
bool g_faultLogged = false;
bool g_slotLogged = false;

void Refuse(const char* why) {
    g_available = false;
    if (g_refusalLogged) return;
    g_refusalLogged = true;
    log::Line("lean: %s; the lean is not kept out of blocks", why);
}

bool InRdata(const void* p) {
    const auto a = reinterpret_cast<std::uintptr_t>(p);
    return a >= g_rdataBegin && a < g_rdataEnd;
}

bool InText(const void* p) {
    const auto a = reinterpret_cast<std::uintptr_t>(p);
    return a >= g_textBegin && a < g_textEnd;
}

std::uintptr_t Address(const void* p) { return reinterpret_cast<std::uintptr_t>(p); }

// The one slot of the first `count` of `slots` that holds `target`, or -1.
int SlotOf(const void* const* slots, int count, const void* target) {
    int slot = -1;
    for (int i = 0; i < count; ++i) {
        if (slots[i] != target) continue;
        if (slot >= 0) return -1;
        slot = i;
    }
    return slot;
}

// What a read of the game's objects came to: Fault when reading faulted,
// None when what was read is not what was asked for.
enum class Read { Ok, None, Fault };

// The block's legacy and the legacy's vtable.
Read LegacyOf(const void* block, const void*& legacy, const void* const*& vtable) {
    legacy = nullptr;
    if (block == nullptr) return Read::None;
    if (!cameraunlock::memory::SafeRead(Address(block) + g_legacyAt, legacy)) return Read::Fault;
    if (legacy == nullptr) return Read::None;
    if (!cameraunlock::memory::SafeRead(Address(legacy), vtable)) return Read::Fault;
    return InRdata(vtable) ? Read::Ok : Read::None;
}

Read BlockSourceOf(void* self, void*& blockSource) {
    blockSource = nullptr;
    void* const actor = session::LocalPlayer(self);
    if (actor == nullptr) return Read::None;
    void* const component = ecs::Component(g_walk, actor, discovery::kBlockSourceComponentHash, g_blockSourceBytes);
    if (component == nullptr || !memory::IsReadable(component, g_blockSourceBytes)) return Read::None;
    return cameraunlock::memory::SafeRead(Address(component), blockSource) ? Read::Ok : Read::Fault;
}

// getBlock as the BlockSource's vtable holds it: Prepare found the slot that
// holds this address, so it is called directly on a source with that vtable.
GetBlockFn GetBlock() { return reinterpret_cast<GetBlockFn>(const_cast<void*>(g_getBlock)); }

// Finds the shape slot from the legacy of the block at `pos`, if it is one
// that keeps the base shape.
Read LearnShapeSlot(void* blockSource, const int* pos) {
    const void* legacy = nullptr;
    const void* const* vtable = nullptr;
    const Read read = LegacyOf(GetBlock()(blockSource, pos), legacy, vtable);
    if (read != Read::Ok) return read;
    const void* slots[kLegacySlots];
    if (!cameraunlock::memory::SafeCopy(slots, Address(vtable), sizeof slots)) return Read::Fault;
    g_shapeSlot = SlotOf(slots, kLegacySlots, g_baseShape);
    return Read::Ok;
}

enum class Prepared { Ready, NoSource, Unknown, Fault };

// The game's getBlock is called only on a BlockSource whose vtable is in
// .rdata and holds getBlock in the slot found for it; the reads around the
// calls are guarded, the calls are not.
Prepared PrepareSource(void* self, const int* eyeCell, const int* picked, void*& blockSource) {
    const Read source = BlockSourceOf(self, blockSource);
    if (source == Read::Fault) return Prepared::Fault;
    if (source == Read::None || blockSource == nullptr || !memory::IsReadable(blockSource, sizeof(void*)))
        return Prepared::NoSource;
    const void* const* vtable = nullptr;
    if (!cameraunlock::memory::SafeRead(Address(blockSource), vtable)) return Prepared::Fault;
    if (vtable != g_checkedSourceVtable) {
        if (!InRdata(vtable)) return Prepared::Unknown;
        const void* slots[kBlockSourceSlots];
        if (!cameraunlock::memory::SafeCopy(slots, Address(vtable), sizeof slots)) return Prepared::Fault;
        g_getBlockSlot = SlotOf(slots, kBlockSourceSlots, g_getBlock);
        if (g_getBlockSlot < 0) return Prepared::Unknown;
        g_checkedSourceVtable = vtable;
    }
    for (int depth = kFirstDepthBelowEye; g_shapeSlot < 0 && depth <= kLastDepthBelowEye; ++depth) {
        const int below[3] = {eyeCell[0], eyeCell[1] - depth, eyeCell[2]};
        if (LearnShapeSlot(blockSource, below) == Read::Fault) return Prepared::Fault;
    }
    if (g_shapeSlot < 0 && picked != nullptr && LearnShapeSlot(blockSource, picked) == Read::Fault) return Prepared::Fault;
    return Prepared::Ready;
}

// The nearest entry of the swept eye into a block's grown collision box,
// metres, or negative for none. False when the BlockSource no longer has the
// vtable Prepare checked, a block's legacy faults on reading, or its shape
// slot does not hold code in the game's .text; the game's getBlock and shape
// are called only past those checks.
bool Sweep(void* blockSource, const float start[3], const float dir[3], float length, const int lo[3],
           const int hi[3], float& nearest) {
    const void* const* sourceVtable = nullptr;
    if (!cameraunlock::memory::SafeRead(Address(blockSource), sourceVtable) || sourceVtable != g_checkedSourceVtable)
        return false;
    const GetBlockFn getBlock = GetBlock();
    nearest = -1.0f;
    for (int x = lo[0]; x <= hi[0]; ++x) {
        for (int y = lo[1]; y <= hi[1]; ++y) {
            for (int z = lo[2]; z <= hi[2]; ++z) {
                const int pos[3] = {x, y, z};
                const void* const block = getBlock(blockSource, pos);
                const void* legacy = nullptr;
                const void* const* vtable = nullptr;
                const Read read = LegacyOf(block, legacy, vtable);
                if (read == Read::Fault) return false;
                if (read == Read::None) continue;
                const void* shapeAt = nullptr;
                if (!cameraunlock::memory::SafeRead(Address(vtable + g_shapeSlot), shapeAt) || !InText(shapeAt)) return false;
                const auto shape = reinterpret_cast<ShapeFn>(const_cast<void*>(shapeAt));
                Box box{};
                shape(legacy, box.min, block, blockSource, pos, nullptr);
                if (!Solid(box)) continue;
                const float t = Entry(start, dir, length, box, g_radius);
                if (t >= 0.0f && (nearest < 0.0f || t < nearest)) nearest = t;
            }
        }
    }
    return true;
}

}  // namespace

void Init(const discovery::ModuleImage& image, const discovery::EntityAccess& entities,
          const discovery::BlockAccess& access, double radiusCm) {
    g_rdataBegin = reinterpret_cast<std::uintptr_t>(image.Base) + image.RdataRva;
    g_rdataEnd = g_rdataBegin + image.RdataSize;
    g_textBegin = reinterpret_cast<std::uintptr_t>(image.Base) + image.TextRva;
    g_textEnd = g_textBegin + image.TextSize;
    g_radius = static_cast<float>(radiusCm / kCentimetresPerMetre);
    if (access.GetBlock == 0 || access.BaseCollisionShape == 0) {
        Refuse("getBlock or the base collision shape was not found in this build");
        return;
    }
    if (access.BlockLegacy == 0) {
        Refuse("where a Block keeps its BlockLegacy was not read from getBlock's callers and the hit result's "
               "block lookup (the log above says why)");
        return;
    }
    if (!entities.Walk || entities.BlockSourceBytes == 0) {
        Refuse("the head yaw getter's registry walk was not read or disagrees with the camera's, or "
               "BlockSourceComponent's size was not read (the log above says which)");
        return;
    }
    g_walk = *entities.Walk;
    g_blockSourceBytes = entities.BlockSourceBytes;
    g_legacyAt = access.BlockLegacy;
    g_getBlock = image.Base + access.GetBlock;
    g_baseShape = image.Base + access.BaseCollisionShape;
    g_available = true;
    log::Line("lean: kept %.0f cm off blocks by each block's own collision shape", radiusCm);
}

bool Available() { return g_available; }

void Prepare(void* self, const unsigned char* hitResult, const discovery::HitLayout& layout, Frame& frame) {
    frame.ready = false;
    if (!g_available) return;
    float ray[3];
    std::memcpy(frame.eye, hitResult + layout.Start, sizeof(frame.eye));
    std::memcpy(ray, hitResult + layout.Ray, sizeof(ray));
    const float length = std::sqrt(ray[0] * ray[0] + ray[1] * ray[1] + ray[2] * ray[2]);
    if (!(length > kMinRayMetres)) return;
    for (int i = 0; i < 3; ++i) frame.forward[i] = ray[i] / length;
    const int eyeCell[3] = {static_cast<int>(std::floor(frame.eye[0])), static_cast<int>(std::floor(frame.eye[1])),
                            static_cast<int>(std::floor(frame.eye[2]))};
    int kind;
    std::memcpy(&kind, hitResult + layout.Kind, sizeof(kind));
    int picked[3];
    std::memcpy(picked, hitResult + layout.Block, sizeof(picked));
    void* blockSource = nullptr;
    switch (PrepareSource(self, eyeCell, kind != layout.Nothing ? picked : nullptr, blockSource)) {
        case Prepared::NoSource:
            return;
        case Prepared::Unknown:
            Refuse("the player's BlockSource has no getBlock this build was found to have");
            return;
        case Prepared::Fault:
            Refuse("reading the player's BlockSource faulted");
            return;
        case Prepared::Ready:
            break;
    }
    if (g_shapeSlot < 0) return;
    if (!g_slotLogged) {
        g_slotLogged = true;
        log::Line("lean: block collision shapes at BlockLegacy vtable +0x%X, getBlock at BlockSource vtable +0x%X",
                  g_shapeSlot * kSlotBytes, g_getBlockSlot * kSlotBytes);
    }
    frame.blockSource = blockSource;
    frame.ready = true;
}

cameraunlock::camera::LeanObstruction Query(void* context, const cameraunlock::math::Vec3& start,
                                            const cameraunlock::math::Vec3& direction, float maxDistance) {
    cameraunlock::camera::LeanObstruction out;
    const Frame& frame = *static_cast<const Frame*>(context);
    if (!frame.ready) return out;
    float right[3], up[3];
    if (!ViewBasis(frame.forward, right, up)) return out;
    const float sharedStart[3] = {start.x / kCentimetresPerMetre, start.y / kCentimetresPerMetre,
                                  start.z / kCentimetresPerMetre};
    const float sharedDir[3] = {direction.x, direction.y, direction.z};
    float offset[3], dir[3], from[3];
    ToWorld(sharedStart, frame.forward, right, up, offset);
    ToWorld(sharedDir, frame.forward, right, up, dir);
    for (int i = 0; i < 3; ++i) from[i] = frame.eye[i] + offset[i];
    const float length = maxDistance / kCentimetresPerMetre;
    int lo[3], hi[3];
    Cells(from, dir, length, g_radius, lo, hi);
    if ((hi[0] - lo[0] + 1) * (hi[1] - lo[1] + 1) * (hi[2] - lo[2] + 1) > kMaxCells) return out;
    float nearest;
    if (!Sweep(frame.blockSource, from, dir, length, lo, hi, nearest)) {
        if (!g_faultLogged) {
            g_faultLogged = true;
            log::Line("lean: a block lookup did not read or its shape is not in the game's code; this frame's lean is not kept out of blocks");
        }
        return out;
    }
    out.queried = true;
    out.blocked = nearest >= 0.0f;
    out.distance = out.blocked ? nearest * kCentimetresPerMetre : 0.0f;
    return out;
}

}  // namespace uht::bedrock::lean
