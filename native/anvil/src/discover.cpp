// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discover.h"

#include <cstdio>
#include <stdexcept>
#include <vector>

namespace uht::anvil::found {
namespace {

using cameraunlock::memory::pe::Image;
using cameraunlock::memory::pe::Pattern;
using cameraunlock::memory::pe::Rel32;

std::vector<std::uint32_t> FindAll(const Image& image, const char* pattern) {
    return cameraunlock::memory::pe::FindAll(image, image.Text().rva, image.Text().size, Pattern(pattern));
}

std::uint32_t One(const Image& image, const char* pattern, const char* what) {
    const std::vector<std::uint32_t> at = FindAll(image, pattern);
    if (at.size() != 1) throw std::runtime_error(std::string(what) + " was found " + std::to_string(at.size()) + " times, not once");
    return at[0];
}

std::string Hex(std::uint64_t v) {
    char s[24];
    std::snprintf(s, sizeof s, "0x%llX", static_cast<unsigned long long>(v));
    return s;
}

// The manager's search for the camera of an entity (rdx): a null entity
// returns, the array of camera pointers and its 16-bit count are read off the
// manager (rcx), each camera's entity field is compared, and the match is
// handed on by a jump to the publish. The count's offset is at 9, the array's
// at 13, the entity field's at 38 and the jump's operand at 53.
constexpr const char* kFindCamera =
    "48 85 D2 74 ?? 44 0F B7 41 ?? 48 8B 41 ?? 41 C1 E0 03 4C 03 C0 49 3B C0 74 ?? ?? ?? ?? ?? ?? ?? 48 8B 08 48 39 51 ?? 74 ?? 48 83 C0 08 "
    "49 3B C0 75 ?? F3 C3 E9";

// Inside the publish: the camera's (rdi) position and rotation loaded as two
// rows of four floats, a global's object loaded, pointers to three stack
// copies set up, the rows and the field of view stored to those copies, one
// call that takes the global's object, and then the camera's virtual call on
// the same three pointers. The position's offset is at 3, the rotation's at 7,
// the field of view's at 49 and the vtable offset at 90; the copies' stack
// slots are at 32 and 38 (position), 27 and 44 (rotation) and 19 and 55 (field
// of view), and again at 84, 79 and 71 for the virtual call.
constexpr const char* kPublishCall =
    "0F 28 47 ?? 0F 28 4F ?? 48 8B 0D ?? ?? ?? ?? 4C 8D 8C 24 ?? ?? ?? ?? 4C 8D 44 24 ?? 48 8D 54 24 ?? 66 0F 7F 44 24 ?? 66 0F 7F 4C 24 ?? "
    "F3 0F 10 47 ?? F3 0F 11 84 24 ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 07 4C 8D 8C 24 ?? ?? ?? ?? 4C 8D 44 24 ?? 48 8D 54 24 ?? 48 8B CF FF 90";
// How far into the publish its virtual call may start.
constexpr std::uint32_t kPublishReach = 0x100;

// The one place the search is reached from: the manager loaded from its global
// (operand at 3), the entity worked out by two calls, and a jump to the search
// (operand at 39) with the manager in rcx and the entity in rdx.
constexpr const char* kManagerUse =
    "48 8B 3D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B D0 48 8B CB E8 ?? ?? ?? ?? 48 8B CF 48 8B D0 48 81 C4 ?? ?? ?? ?? 5F 5B E9";

// The game's test of the menu manager's state, as it is compiled into its
// callers: the manager from its global (operand at 3), an object from the
// manager (offset at 10), then three 16-bit counts of that object compared
// with 0 (offsets at 14, 21 and 31), a byte (offset at 37) and two more counts
// (offsets at 44 and 54), each leaving when it is not 0.
constexpr const char* kMenuTest =
    "48 8B 05 ?? ?? ?? ?? 48 8B 48 ?? 66 83 79 ?? 00 75 ?? 66 83 B9 ?? ?? ?? ?? 00 75 ?? 66 83 79 ?? 00 77 ?? 80 79 ?? 00 75 ?? "
    "66 83 B9 ?? ?? ?? ?? 00 75 ?? 66 83 B9 ?? ?? ?? ?? 00";
// The test is compiled into 11 places in the build this was written against;
// fewer than this many is not taken for the game's own idiom.
constexpr std::size_t kMenuSitesAtLeast = 3;

// The frustum builder between its sixth plane and the loop over the planes:
// the plane stored 16-byte aligned at an offset from rcx (at 3), a constant
// loaded, and the loop's first read at rcx - 0xC.
constexpr const char* kSixthPlane = "0F 29 59 ?? F3 0F 10 1D ?? ?? ?? ?? 0F 1F 40 00 0F 28 05 ?? ?? ?? ?? 0F 54 41 F4";
// Before it, rcx stepped (by the byte at 3) and the loop's count of six planes.
constexpr const char* kPlaneLoop = "48 83 C1 ?? B8 06 00 00 00";
constexpr std::uint32_t kPlaneLoopReach = 0x60;
// The sixth of six planes 16 bytes apart.
constexpr std::uint32_t kSixthPlaneOffset = 0x50;

// The ray cast, whole: the end point made from origin + direction * length on
// the stack, the two byte arguments passed on, and the call of the cast that
// takes two points.
constexpr const char* kCast =
    "48 83 EC 48 0F B6 84 24 80 00 00 00 F3 0F 10 44 24 70 88 44 24 28 0F B6 44 24 78 0F C6 C0 00 41 0F 59 01 4C 8D 4C 24 30 88 44 24 20 "
    "41 0F 58 00 0F 29 44 24 30 E8 ?? ?? ?? ?? 48 83 C4 48 C3";
// The query's constructor: its first field cleared, then the array of hits at
// an offset from it (at 28) set up with room for 16 hits of a size (the four
// bytes at 73) in the query itself.
constexpr const char* kConstruct =
    "48 89 5C 24 08 48 89 74 24 10 57 48 83 EC 50 48 8B F9 33 F6 33 D2 48 89 31 48 83 C1 ?? E8 ?? ?? ?? ?? C6 44 24 40 01 C6 44 24 38 01 "
    "C6 44 24 30 01 48 8D 57 20 44 8D 4E 10 48 8D 4F ?? 45 33 C0 40 88 74 24 28 C7 44 24 20 ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8D 8F";
// The hits' destructor: the array's flags tested, its count read as a 16-bit
// word (offset at 31), and the end worked out as count * 96 past the first.
constexpr const char* kDestroy =
    "48 89 5C 24 18 56 48 83 EC 20 8B 41 08 48 8B F1 C1 E8 0E F6 D0 A8 01 74 ?? 48 8B 19 0F B7 41 ?? 48 89 7C 24 38 8D 3C 40 C1 E7 05 "
    "48 03 FB 48 3B DF 74 ?? 48 8B 53 28 F0 FF 4A 08";
constexpr std::uint32_t kDestroyStride = 96;
// The firearm's cast of a shot: its collision flags from a constant (operand
// at 3) with one more bit set (its number at 11), stored into the query on the
// stack (stack offset at 29), the shooter's entity read from the firearm's
// component (offset at 36) and the world from the entity (offset at 45), the
// query's own stack offset (at 50), the byte arguments 1 and 0, the length,
// and the call of the cast (operand at 66).
constexpr const char* kShot =
    "48 8B 05 ?? ?? ?? ?? 48 0F BA E8 ?? C6 84 24 ?? ?? ?? ?? 00 C6 44 24 30 00 48 89 84 24 ?? ?? ?? ?? 48 8B 46 ?? 4C 8D 4C 24 ?? 48 8B 50 ?? "
    "48 8D 4C 24 ?? 4C 8B C3 C6 44 24 28 01 F3 0F 11 74 24 20 E8";

Camera FindCamera(const Image& image) {
    Camera c;
    const std::uint32_t find = One(image, kFindCamera, "the camera manager's search for an entity's camera");
    c.count = image.U8(find + 9);
    c.cameras = image.U8(find + 13);
    c.entity = image.U8(find + 38);
    c.publish = Rel32(image, find + 53);
    if (!image.Text().Contains(c.publish, kPublishReach)) throw std::runtime_error("the camera's publish (" + Hex(c.publish) + ") is not in the game's code");

    const std::uint32_t call = One(image, kPublishCall, "the publish's call of the camera's own virtual function");
    if (call < c.publish || call - c.publish > kPublishReach)
        throw std::runtime_error("the call of the camera's virtual function (" + Hex(call) + ") is not in the publish the search hands the camera to (" +
                                 Hex(c.publish) + ")");
    const auto u8 = [&](std::uint32_t at) { return image.U8(call + at); };
    const auto u32 = [&](std::uint32_t at) { return image.U32(call + at); };
    // The copy each row is stored to is the one each pointer names, both times.
    if (u8(32) != u8(38) || u8(32) != u8(84) || u8(27) != u8(44) || u8(27) != u8(79) || u32(19) != u32(55) || u32(19) != u32(71))
        throw std::runtime_error("the publish does not hand its copies of the position, rotation and field of view, in that order, to the camera's virtual function");
    c.position = u8(3);
    c.rotation = u8(7);
    c.fov = u8(49);
    c.fx = u32(90);
    if (c.fx % 8 != 0 || c.fx == 0) throw std::runtime_error("the camera's virtual function is at " + Hex(c.fx) + " in its vtable, which is no slot");

    const std::uint32_t use = One(image, kManagerUse, "the caller of the camera manager's search");
    const std::uint32_t target = Rel32(image, use + 39);
    if (target != find) throw std::runtime_error("the caller found for the camera manager's search jumps to " + Hex(target) + ", not to the search (" + Hex(find) + ")");
    c.manager = Rel32(image, use + 3);
    if (!image.Data().Contains(c.manager, 8)) throw std::runtime_error("the camera manager's global (" + Hex(c.manager) + ") is not in the game's data");
    return c;
}

Menu FindMenu(const Image& image) {
    const std::vector<std::uint32_t> sites = FindAll(image, kMenuTest);
    if (sites.size() < kMenuSitesAtLeast)
        throw std::runtime_error("the game's test of the menu manager's state was found " + std::to_string(sites.size()) + " times, fewer than " +
                                 std::to_string(kMenuSitesAtLeast));
    const auto read = [&](std::uint32_t at) {
        Menu m;
        m.manager = Rel32(image, at + 3);
        m.stack = image.U8(at + 10);
        m.counts[0] = image.U8(at + 14);
        m.counts[1] = image.U32(at + 21);
        m.counts[2] = image.U8(at + 31);
        m.flag = image.U8(at + 37);
        m.counts[3] = image.U32(at + 44);
        m.counts[4] = image.U32(at + 54);
        return m;
    };
    Menu m = read(sites[0]);
    for (const std::uint32_t at : sites) {
        const Menu other = read(at);
        bool same = other.manager == m.manager && other.stack == m.stack && other.flag == m.flag;
        for (int i = 0; i < 5; ++i) same = same && other.counts[i] == m.counts[i];
        if (!same)
            throw std::runtime_error("the game's tests of the menu manager's state do not all read the same fields (" + Hex(sites[0]) + " and " + Hex(at) + ")");
    }
    if (!image.Data().Contains(m.manager, 8)) throw std::runtime_error("the menu manager's global (" + Hex(m.manager) + ") is not in the game's data");
    m.sites = static_cast<std::uint32_t>(sites.size());
    return m;
}

Frustum FindFrustum(const Image& image) {
    const std::uint32_t store = One(image, kSixthPlane, "the frustum builder's sixth plane");
    const std::uint32_t from = store - kPlaneLoopReach;
    const std::vector<std::uint32_t> loop = cameraunlock::memory::pe::FindAll(image, from, kPlaneLoopReach, Pattern(kPlaneLoop));
    if (loop.size() != 1) throw std::runtime_error("the frustum builder's step onto its planes was found " + std::to_string(loop.size()) + " times before the sixth plane, not once");
    const std::uint32_t step = image.U8(loop[0] + 3), sixth = image.U8(store + 3);
    if (step + sixth != kSixthPlaneOffset)
        throw std::runtime_error("the frustum builder stores its sixth plane at rcx + " + Hex(sixth) + " after stepping rcx by " + Hex(step) + ", which is not six planes 16 bytes apart");
    Frustum f;
    f.afterPlanes = store + 4;
    f.planesBelowRcx = step;
    return f;
}

Ray FindRay(const Image& image, const Camera& camera) {
    Ray r;
    r.cast = One(image, kCast, "the ray cast");
    r.construct = One(image, kConstruct, "the ray query's constructor");
    r.results = image.U8(r.construct + 28);
    if (image.U8(r.construct + 60) != r.results) throw std::runtime_error("the ray query's constructor sets up its hits at two different offsets");
    r.resultStride = image.U32(r.construct + 73);
    r.destroy = One(image, kDestroy, "the ray hits' destructor");
    r.resultCount = image.U8(r.destroy + 31);
    if (r.resultStride != kDestroyStride)
        throw std::runtime_error("the ray query's constructor makes hits of " + Hex(r.resultStride) + " bytes, and the destructor found steps by " + Hex(kDestroyStride));

    const std::uint32_t shot = One(image, kShot, "the firearm's ray cast");
    if (Rel32(image, shot + 66) != r.cast) throw std::runtime_error("the firearm's cast found does not call the ray cast");
    const std::uint32_t constant = Rel32(image, shot + 3);
    bool readOnly = false;
    for (const cameraunlock::memory::pe::Section& s : image.Sections())
        if (s.Contains(constant, 8)) readOnly = !s.Writable();
    if (!readOnly) throw std::runtime_error("the firearm's collision flags (" + Hex(constant) + ") are not a constant of the game's");
    const std::uint32_t bit = image.U8(shot + 11);
    if (bit > 63) throw std::runtime_error("the firearm sets bit " + std::to_string(bit) + " of its collision flags");
    r.shotFlags = image.U64(constant) | (std::uint64_t{1} << bit);
    const std::uint32_t flagsAt = image.U32(shot + 29), queryAt = image.U8(shot + 50);
    if (flagsAt <= queryAt) throw std::runtime_error("the firearm stores its collision flags below its ray query");
    r.flags = flagsAt - queryAt;
    r.entity = image.U8(shot + 36);
    r.world = image.U8(shot + 45);
    // The world a lean is cast in is read from the camera's entity, so the camera has to keep its entity where the
    // firearm's component keeps its own.
    if (r.entity != camera.entity)
        throw std::runtime_error("the firearm's component keeps its entity at " + Hex(r.entity) + " and a camera keeps its own at " + Hex(camera.entity));
    return r;
}

template <class T, class F>
Part<T> Try(F&& find) {
    Part<T> p;
    try {
        p.value = find();
    } catch (const std::exception& e) {
        p.why = e.what();
    }
    return p;
}

}  // namespace

Found Discover(const Image& image) {
    if (!image.Is64()) throw std::runtime_error("the image is not 64-bit");
    Found f;
    f.camera = FindCamera(image);
    f.menu = FindMenu(image);
    f.frustum = Try<Frustum>([&] { return FindFrustum(image); });
    f.ray = Try<Ray>([&] { return FindRay(image, f.camera); });
    return f;
}

}  // namespace uht::anvil::found
