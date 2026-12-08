// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "creation_discovery.h"

#include <cmath>
#include <cstdio>
#include <cstring>

#include <cameraunlock/memory/word_scan.h>

namespace uht::creation {
namespace {

// Bytes of `ranges` a chunk at a time, chunks overlapping by `overlap` so a
// match across a boundary is still seen whole.
template <class Fn>
void ForEachChunk(const cameraunlock::memory::Memory& mem, const std::vector<cameraunlock::memory::Range>& ranges, std::size_t overlap, Fn&& fn) {
    constexpr std::size_t kChunk = 0x10000;
    std::vector<std::uint8_t> buf(kChunk + overlap);
    for (const cameraunlock::memory::Range& r : ranges) {
        for (std::uintptr_t at = r.begin; at < r.end; at += kChunk) {
            const std::size_t n = static_cast<std::size_t>((r.end - at) < kChunk + overlap ? (r.end - at) : kChunk + overlap);
            if (!mem.Read(at, buf.data(), n)) continue;
            fn(at, buf.data(), n);
        }
    }
}

std::vector<cameraunlock::memory::Range> DataRanges(const cameraunlock::memory::ModuleMap& map) {
    std::vector<cameraunlock::memory::Range> all = map.readonly;
    all.insert(all.end(), map.writable.begin(), map.writable.end());
    return all;
}

using M3 = double[3][3];

// The stored rotation as a 3x3, rows as stored.
bool ReadRotation(const cameraunlock::memory::Memory& mem, std::uintptr_t at, Storage storage, M3 out) {
    float f[12] = {};
    const std::size_t stride = RowStride(storage);
    for (int r = 0; r < 3; ++r)
        if (!mem.Read(at + r * stride, &f[r * 4], 12)) return false;
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) {
            out[r][c] = f[r * 4 + c];
            if (!std::isfinite(out[r][c])) return false;
        }
    return true;
}

bool Orthonormal(const M3 m) {
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) {
            const double d = m[i][0] * m[j][0] + m[i][1] * m[j][1] + m[i][2] * m[j][2];
            if (std::abs(d - (i == j ? 1.0 : 0.0)) > 2e-3) return false;
        }
    return true;
}

void Mul(const M3 a, const M3 b, M3 out) {
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) out[i][j] = a[i][0] * b[0][j] + a[i][1] * b[1][j] + a[i][2] * b[2][j];
}

double MaxDiff(const M3 a, const M3 b) {
    double d = 0;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) d = std::max(d, std::abs(a[i][j] - b[i][j]));
    return d;
}

constexpr double kComposeTolerance = 2e-3;
// The two orders must differ by this much for the live camera to tell them
// apart; a parent at identity agrees with both.
constexpr double kDistinguish = 2e-2;

bool AtIdentity(const M3 m) {
    const M3 identity = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    return MaxDiff(m, identity) < kComposeTolerance;
}

}  // namespace

OrderSeen SeeOrder(const double parent[3][3], const double local[3][3], const double world[3][3]) {
    M3 pl, lp;
    Mul(parent, local, pl);
    Mul(local, parent, lp);
    if (MaxDiff(pl, lp) < kDistinguish) return OrderSeen::CannotTell;
    const bool cols = MaxDiff(world, pl) <= kComposeTolerance, rows = MaxDiff(world, lp) <= kComposeTolerance;
    if (cols == rows) return OrderSeen::CannotTell;
    return cols ? OrderSeen::Columns : OrderSeen::Rows;
}

std::optional<Rtti> FindRtti(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const std::string& className) {
    const std::string decorated = ".?AV" + className + "@@";
    const std::size_t len = decorated.size() + 1;  // with its terminator
    std::uintptr_t name = 0;
    int names = 0;
    ForEachChunk(mem, DataRanges(map), len, [&](std::uintptr_t at, const std::uint8_t* p, std::size_t n) {
        for (std::size_t i = 0; i + len <= n; ++i)
            if (p[i] == '.' && std::memcmp(p + i, decorated.c_str(), len) == 0 && at + i != name) {
                name = at + i;
                ++names;
            }
    });
    if (names != 1) return std::nullopt;
    const std::uintptr_t td = name - 0x10;
    const std::uint32_t tdRva = static_cast<std::uint32_t>(td - map.base);

    // The complete object locator at offset 0: {signature 1, offset 0, cd
    // offset, type descriptor RVA, class descriptor RVA, its own RVA}.
    std::uintptr_t col = 0;
    ForEachChunk(mem, map.readonly, 24, [&](std::uintptr_t at, const std::uint8_t* p, std::size_t n) {
        for (std::size_t i = 0; i + 24 <= n; i += 4) {
            std::uint32_t d[6];
            std::memcpy(d, p + i, sizeof(d));
            if (d[0] == 1 && d[1] == 0 && d[3] == tdRva && d[5] == static_cast<std::uint32_t>(at + i - map.base))
                col = at + i;
        }
    });
    if (!col) return std::nullopt;
    std::uintptr_t vtable = 0;
    cameraunlock::memory::ForEachQword(mem, map.readonly, [&](std::uintptr_t at, std::uint64_t q) {
        if (q == col) vtable = at + 8;
    });
    if (!vtable) return std::nullopt;
    return Rtti{td, vtable};
}

std::map<std::uintptr_t, std::uintptr_t> LiveObjects(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, std::uintptr_t vtable) {
    std::map<std::uintptr_t, std::uintptr_t> objects;
    cameraunlock::memory::ForEachQword(mem, map.writable, [&](std::uintptr_t at, std::uint64_t q) {
        if (q == vtable) objects.emplace(at, 0);
    });
    if (!objects.empty()) return objects;
    cameraunlock::memory::ForEachQword(mem, map.writable, [&](std::uintptr_t at, std::uint64_t q) {
        if (!cameraunlock::memory::PlausiblePtr(q) || map.InModule(q)) return;
        if (mem.Ptr(q) == vtable) objects.emplace(q, at);
    });
    return objects;
}

std::string ClassOf(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, std::uintptr_t obj) {
    const std::uintptr_t vtable = mem.Ptr(obj);
    if (!map.InModule(vtable)) return {};
    const std::uintptr_t col = mem.Ptr(vtable - 8);
    if (!map.InModule(col) || mem.Or0<std::uint32_t>(col) != 1) return {};
    const std::uintptr_t td = map.base + mem.Or0<std::uint32_t>(col + 12);
    const std::string name = mem.Ascii(td + 0x10, 256);
    if (name.size() < 7 || name.compare(0, 4, ".?AV") != 0 || name.compare(name.size() - 2, 2, "@@") != 0) return {};
    return name.substr(4, name.size() - 6);
}

bool ReadFrame(const cameraunlock::memory::Memory& mem, std::uintptr_t transform, Storage storage, Orientation orientation, Frame& out) {
    M3 m;
    if (!ReadRotation(mem, transform, storage, m)) return false;
    // A camera's own axes are X forward, Y up, Z right in every generation.
    for (int k = 0; k < 3; ++k) {
        const bool cols = orientation == Orientation::AxesInColumns;
        out.fwd[k] = cols ? m[k][0] : m[0][k];
        out.up[k] = cols ? m[k][1] : m[1][k];
        out.right[k] = cols ? m[k][2] : m[2][k];
    }
    float t[3];
    if (!mem.Read(transform + TranslateAt(storage), t, sizeof(t))) return false;
    for (int k = 0; k < 3; ++k) out.pos[k] = t[k];
    return std::isfinite(out.pos[0]) && std::isfinite(out.pos[1]) && std::isfinite(out.pos[2]);
}

void EncodeRotation(const Frame& f, Storage storage, Orientation orientation, float out[12]) {
    std::memset(out, 0, sizeof(float) * 12);
    const std::size_t step = storage == Storage::Packed ? 3 : 4;
    const double* axes[3] = {f.fwd, f.up, f.right};
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) {
            const double v = orientation == Orientation::AxesInColumns ? axes[c][r] : axes[r][c];
            out[r * step + c] = static_cast<float>(v);
        }
}

const char* StageName(Stage s) {
    switch (s) {
        case Stage::Rtti: return "rtti";
        case Stage::CameraObject: return "camera object";
        case Stage::SceneGraph: return "scene graph";
        case Stage::Layout: return "layout";
        case Stage::Done: return "done";
    }
    return "?";
}

Result Discover(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const NodeShape& nodes, const CameraShape& shape, std::optional<Orientation> axes) {
    Result r;
    r.stage = Stage::Rtti;
    const auto playerCamera = FindRtti(mem, map, "PlayerCamera");
    const auto niCamera = FindRtti(mem, map, "NiCamera");
    if (!playerCamera || !niCamera) {
        r.why = !playerCamera ? "no PlayerCamera RTTI with a primary vtable" : "no NiCamera RTTI with a primary vtable";
        return r;
    }

    // The camera is a static in the image (Starfield) or a heap object one of
    // the module's globals points at (Skyrim, Fallout 4).
    r.stage = Stage::CameraObject;
    const std::map<std::uintptr_t, std::uintptr_t> objects = LiveObjects(mem, map, playerCamera->vtable);
    if (objects.size() != 1) {
        r.why = objects.empty() ? "no live PlayerCamera" : std::to_string(objects.size()) + " PlayerCamera objects";
        r.retry = objects.empty();
        return r;
    }
    const std::uintptr_t camera = objects.begin()->first;

    r.stage = Stage::SceneGraph;
    Layout layout;
    layout.cameraRoot = shape.cameraRoot;
    layout.updateSlot = shape.updateSlot;
    layout.children = nodes.children;
    layout.childCount = nodes.childCount;
    layout.childStride = nodes.childStride;
    layout.storage = nodes.storage;
    layout.scale = nodes.scale;
    layout.transformSize = nodes.transformSize;
    layout.parent = nodes.parent;
    layout.local = nodes.local;
    layout.world = nodes.world;
    layout.nodeName = nodes.name;
    layout.nameText = nodes.nameText;
    const std::uintptr_t root = mem.Ptr(camera + layout.cameraRoot);
    const std::uintptr_t children = cameraunlock::memory::PlausiblePtr(root) ? mem.Ptr(root + layout.children) : 0;
    const std::uintptr_t node = cameraunlock::memory::PlausiblePtr(children) ? mem.Ptr(children) : 0;
    if (!cameraunlock::memory::PlausiblePtr(node) || mem.Ptr(node) != niCamera->vtable) {
        r.why = "no NiCamera under the camera root";
        // Before the first load the camera has no scene graph yet.
        r.retry = true;
        return r;
    }
    r.stage = Stage::Layout;
    M3 local, world, parent;
    if (!ReadRotation(mem, node + layout.local, layout.storage, local) || !ReadRotation(mem, node + layout.world, layout.storage, world) ||
        !ReadRotation(mem, root + layout.world, layout.storage, parent) || !Orthonormal(local) || !Orthonormal(world) ||
        !Orthonormal(parent)) {
        r.why = "the camera's transforms are not rotations";
        return r;
    }
    M3 pl, lp;
    Mul(parent, local, pl);
    Mul(local, parent, lp);
    const double dCols = MaxDiff(world, pl), dRows = MaxDiff(world, lp);
    {
        char b[512];
        const auto row = [](const M3 m) {
            char t[160];
            std::snprintf(t, sizeof(t), "[%.3f %.3f %.3f | %.3f %.3f %.3f | %.3f %.3f %.3f]", m[0][0], m[0][1], m[0][2], m[1][0],
                          m[1][1], m[1][2], m[2][0], m[2][1], m[2][2]);
            return std::string(t);
        };
        float at[3] = {};
        mem.Read(root + layout.world + TranslateAt(layout.storage), at, sizeof(at));
        std::snprintf(b, sizeof(b), "root world %s at (%.1f %.1f %.1f), camera local %s, camera world %s", row(parent).c_str(), at[0],
                      at[1], at[2], row(local).c_str(), row(world).c_str());
        r.matrices = b;
    }
    // The profile's order stands in only for a root at identity, as a ship
    // cell holds it; a root turned about the camera's own axis also leaves
    // the order unseen, and is waited out as without a profile.
    const bool atRest = MaxDiff(pl, lp) < kDistinguish;
    const bool hinted = atRest && axes && AtIdentity(parent);
    if (atRest && !hinted) {
        r.why = "camera root too near its rest pose to tell the order";
        r.retry = true;
        return r;
    }
    if (dCols > kComposeTolerance && dRows > kComposeTolerance) {
        r.why = "world is not parent and local composed";
        // At rest the read may have caught the world mid-update; the next
        // attempt reads it again.
        r.retry = atRest;
        return r;
    }
    Discovery d{layout};
    // At rest both orders compose the world, so the profile's tells it;
    // otherwise the camera does, and must agree with the profile's.
    d.orientation = hinted ? *axes : dCols <= kComposeTolerance ? Orientation::AxesInColumns : Orientation::AxesInRows;
    if (hinted && (d.orientation == Orientation::AxesInColumns ? dCols : dRows) > kComposeTolerance) {
        r.why = "world is not parent and local composed in the profile's order";
        r.retry = true;
        return r;
    }
    d.fromProfile = hinted;
    if (axes && d.orientation != *axes) {
        r.why = std::string("the camera composes with its axes as ") + (d.orientation == Orientation::AxesInColumns ? "columns" : "rows") +
                ", not as the profile's axes say";
        return r;
    }
    // The camera's axes must make a right-handed frame (right = forward x up)
    // or the axis order assumed above is wrong for this build.
    Frame f;
    if (!ReadFrame(mem, node + layout.world, layout.storage, d.orientation, f)) {
        r.why = "the camera's world could not be read as a frame";
        return r;
    }
    const double cx = f.fwd[1] * f.up[2] - f.fwd[2] * f.up[1];
    const double cy = f.fwd[2] * f.up[0] - f.fwd[0] * f.up[2];
    const double cz = f.fwd[0] * f.up[1] - f.fwd[1] * f.up[0];
    if (cx * f.right[0] + cy * f.right[1] + cz * f.right[2] < 0.99) {
        r.why = "camera axes are not forward, up, right";
        return r;
    }
    d.playerCameraVtable = playerCamera->vtable;
    d.niCameraVtable = niCamera->vtable;
    d.playerCamera = camera;
    d.playerCameraSlot = objects.begin()->second;
    d.update = mem.Ptr(playerCamera->vtable + layout.updateSlot * 8);
    if (!map.InCode(d.update)) {
        r.why = "the Update slot is not code";
        return r;
    }
    r.stage = Stage::Done;
    r.found = d;
    return r;
}

}  // namespace uht::creation
