// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "arx_math.h"
#include "check.h"
#include "code.h"
#include "discover.h"
#include "map_image.h"
#include "world.h"

using namespace uht::arx;
namespace code = ::uht::lionhead::code;
namespace tools = ::uht::lionhead::tools;
using uht::Rot;
using uht::Vec3;
using uht::test::Near;

namespace {

std::uint8_t g_code[16];

std::optional<code::Insn> DecodeBytes(std::initializer_list<std::uint8_t> bytes) {
    std::fill(std::begin(g_code), std::end(g_code), std::uint8_t{0x90});
    std::copy(bytes.begin(), bytes.end(), g_code);
    code::SetCopyOffset(0);
    return code::Decode(reinterpret_cast<std::uintptr_t>(g_code));
}

void TheDecoderReadsTheStoresDiscoveryLooksFor() {
    // and word ptr [0x00612340], 0xFFBF: a 16-bit clear of a flag, its 8-bit
    // immediate widened.
    std::optional<code::Insn> in = DecodeBytes({0x66, 0x83, 0x25, 0x40, 0x23, 0x61, 0x00, 0xBF});
    CHECK(in && in->len == 8 && in->opcode == 0x83 && in->reg == 4 && in->IsAbsolute() && in->disp == 0x00612340 && in->has_imm &&
          (in->imm & 0xFFFF) == 0xFFBF);
    // mov word ptr [0x00612350], ax: a 16-bit store to a global.
    in = DecodeBytes({0x66, 0xA3, 0x50, 0x23, 0x61, 0x00});
    CHECK(in && in->len == 6 && in->opcode == 0xA3 && in->has_imm && static_cast<std::uint32_t>(in->imm) == 0x00612350u);
    // mov dword ptr [0x00612360], 0x4587A000: a store of 4340.0f to a global.
    in = DecodeBytes({0xC7, 0x05, 0x60, 0x23, 0x61, 0x00, 0x00, 0xA0, 0x87, 0x45});
    CHECK(in && in->len == 10 && in->opcode == 0xC7 && in->IsAbsolute() && in->disp == 0x00612360 &&
          static_cast<std::uint32_t>(in->imm) == 0x4587A000u);
}

// The decoder sign-extends every immediate. Discovery reads each one with its
// encoded width where the value is kept or tested as a flag, which gives what
// the decoder before it gave: 8- and 16-bit immediates zero-extended, but for
// 83, 6A and 6B.
void TheImmediatesReadAsDiscoveryKeepsThem() {
    const auto word = [](const code::Insn& in) {
        return in.opsize16 ? static_cast<std::uint32_t>(static_cast<std::uint16_t>(in.imm)) : static_cast<std::uint32_t>(in.imm);
    };
    // mov si, 0x8000: a flag, a word.
    std::optional<code::Insn> in = DecodeBytes({0x66, 0xBE, 0x00, 0x80});
    CHECK(in && in->opcode == 0xBE && in->opsize16 && in->imm == -0x8000 && word(*in) == 0x8000u);
    // mov esi, 0x80000000.
    in = DecodeBytes({0xBE, 0x00, 0x00, 0x00, 0x80});
    CHECK(in && !in->opsize16 && word(*in) == 0x80000000u);
    // mov cx, 0x8001 before rep movsd: the copy's count, a word.
    in = DecodeBytes({0x66, 0xB9, 0x01, 0x80});
    CHECK(in && in->opcode == 0xB9 && word(*in) * 4 == 0x20004u);
    CHECK(in && (in->opsize16 ? static_cast<std::uint16_t>(in->imm) : static_cast<std::int32_t>(in->imm)) * 4 == 0x20004);
    // test ax, 0x8000 and test eax, 0x80000000: the flags a polygon's type and an object's flags are tested by.
    in = DecodeBytes({0x66, 0xF7, 0xC0, 0x00, 0x80});
    CHECK(in && in->opcode == 0xF7 && in->reg == 0 && in->mod == 3 && word(*in) == 0x8000u);
    in = DecodeBytes({0xF7, 0xC0, 0x00, 0x00, 0x00, 0x80});
    CHECK(in && word(*in) == 0x80000000u);
    // imul eax, [ecx*4+0], 0x8000 with a 66 prefix: a record size, a word.
    in = DecodeBytes({0x66, 0x69, 0x04, 0x8D, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80});
    CHECK(in && in->opcode == 0x69 && in->scale == 4 && word(*in) == 0x8000u);
    // add si, 0x8000 (81 /0 iw) steps by 0x8000; add si, -1 (83 /0 ib) by -1.
    in = DecodeBytes({0x66, 0x81, 0xC6, 0x00, 0x80});
    CHECK(in && in->opcode == 0x81 && in->reg == 0 &&
          (in->opcode == 0x81 && in->opsize16 ? static_cast<std::uint16_t>(in->imm) : static_cast<std::int32_t>(in->imm)) == 0x8000);
    in = DecodeBytes({0x66, 0x83, 0xC6, 0xFF});
    CHECK(in && in->opcode == 0x83 &&
          (in->opcode == 0x81 && in->opsize16 ? static_cast<std::uint16_t>(in->imm) : static_cast<std::int32_t>(in->imm)) == -1);
    // test byte ptr [esi+8], 0x80; test al, 0x80; shl eax, 0xFF: byte immediates, never widened.
    in = DecodeBytes({0xF6, 0x46, 0x08, 0x80});
    CHECK(in && in->opcode == 0xF6 && in->imm == -0x80 && static_cast<std::uint8_t>(in->imm) == 0x80u);
    in = DecodeBytes({0xA8, 0x80});
    CHECK(in && in->opcode == 0xA8 && static_cast<std::uint8_t>(in->imm) == 0x80u);
    in = DecodeBytes({0xC1, 0xE0, 0xFF});
    CHECK(in && in->opcode == 0xC1 && in->reg == 4 && static_cast<std::uint8_t>(in->imm) == 0xFFu);
    // push 1 and push -1 (6A) are widened as before.
    in = DecodeBytes({0x6A, 0xFF});
    CHECK(in && in->opcode == 0x6A && static_cast<std::uint32_t>(in->imm) == 0xFFFFFFFFu);
}

void ForwardIsWhereTheProjectionLooks() {
    for (const Angles g : {Angles{0, 0}, Angles{30, 0}, Angles{0, 90}, Angles{340, 200}, Angles{60, 315}}) {
        double x = 0, y = 0;
        CHECK(OnScreen(Forward(g), true, {}, g, 300, 320, 240, x, y) && Near(x, 320, 1e-6) && Near(y, 240, 1e-6));
    }
    // A positive pitch looks down (y grows downwards), a growing yaw turns the view left (to -x).
    CHECK(Forward({30, 0}).y > 0.4);
    CHECK(Near(Forward({0, 90}).x, -1, 1e-12));
}

void TheCameraGoesIntoTheSharedFrame() {
    // Shared is forward, right, up: at yaw 0 the world's z, x and -y.
    const Vec3 p = ToSharedPoint({1, 2, 3});
    CHECK(Near(p.x, 3) && Near(p.y, 1) && Near(p.z, -2));
    const V3 back = FromSharedPoint(p);
    CHECK(Near(back.x, 1) && Near(back.y, 2) && Near(back.z, 3));
    // A world point on the screen's right at yaw 0 is on the shared right.
    double x = 0, y = 0;
    CHECK(OnScreen({1, 0, 5}, false, {}, {}, 300, 320, 240, x, y) && x > 320 && ToSharedPoint({1, 0, 5}).y > 0);
    // Looking down is a negative shared pitch, turning left a negative shared yaw.
    const Rot r = ToSharedRotation({30, 20});
    CHECK(Near(r.pitch, -30) && Near(r.yaw, -20) && Near(r.roll, 0));
    const Rot up = ToSharedRotation({330, 340});
    CHECK(Near(up.pitch, 30) && Near(up.yaw, 20));
}

void TheHeadTurnsTheDrawnAngles() {
    const Angles clean{10, 100};
    const Rot shared = ToSharedRotation(clean);
    // The head turned right 15 and up 5.
    Angles t = Turned(clean, shared, {shared.pitch + 5, shared.yaw + 15, 0});
    CHECK(Near(t.a, 5, 1e-9) && Near(t.b, 85, 1e-9));
    // The clean forward then shows left of and below the drawn screen's centre.
    double x = 0, y = 0;
    CHECK(OnScreen(Forward(clean), true, {}, t, 300, 320, 240, x, y) && x < 320 && y > 240);
    // Turning past zero keeps the engine's 0..360.
    t = Turned({0, 5}, ToSharedRotation({0, 5}), {20, -5 + 10, 0});
    CHECK(Near(t.a, 340, 1e-9) && Near(t.b, 355, 1e-9));
    // The pitch stays inside the game's band: 74.9 down and 59 up.
    t = Turned({70, 0}, ToSharedRotation({70, 0}), {-70 - 30, 0, 0});
    CHECK(Near(t.a, 74.9, 1e-9));
    t = Turned({310, 0}, ToSharedRotation({310, 0}), {50 + 30, 0, 0});
    CHECK(Near(t.a, 301, 1e-9));
    // A pitch a script set outside the band is not pulled back into it.
    t = Turned({80, 0}, ToSharedRotation({80, 0}), {-80, 0, 0});
    CHECK(Near(t.a, 80, 1e-9));
}

void TheRollTurnsTheScreenAndTheFrustumAlike() {
    // A positive roll, the head tilted right, turns the picture anticlockwise:
    // a point right of the centre goes up the screen (y down).
    double x = 420, y = 240;
    ScreenRoll(90).TurnAbout(x, y, 320, 240);
    CHECK(Near(x, 320, 1e-9) && Near(y, 140, 1e-9));
    // As the engine's own roll-aware projections turn view x and y.
    const double deg = 20, vx = 30, vy = -10;
    const ScreenRoll r(deg);
    double tx = vx, ty = vy;
    r.Turn(tx, ty);
    CHECK(Near(tx, vx * std::cos(deg * kDeg) + vy * std::sin(deg * kDeg), 1e-9) &&
          Near(ty, vy * std::cos(deg * kDeg) - vx * std::sin(deg * kDeg), 1e-9));
    // A view point put through the turned view matrix (D3D's y up) lands where
    // the screen turn puts the projected point.
    float m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 5, -7, 2, 1};
    r.TurnView(m);
    const double p[3] = {40, 25, 300};  // view x, y up, z before the matrix
    const double mx = p[0] * m[0] + p[1] * m[4] + p[2] * m[8] + m[12];
    const double my = p[0] * m[1] + p[1] * m[5] + p[2] * m[9] + m[13];
    const double mz = p[0] * m[2] + p[1] * m[6] + p[2] * m[10] + m[14];
    const double k = 500, cx = 320, cy = 240;
    double sx = (p[0] + 5) * k / mz + cx, sy = -(p[1] - 7) * k / mz + cy;
    r.TurnAbout(sx, sy, cx, cy);
    CHECK(Near(mx * k / mz + cx, sx, 1e-3) && Near(-my * k / mz + cy, sy, 1e-3));
}

void TheFocalMapsToTheFovTheEngineDraws() {
    CHECK(Near(FovYDeg(310), 75.95, 1e-9));
    // Larger focals zoom in.
    CHECK(FovYDeg(500) < FovYDeg(310) && FovYDeg(800) == 33.5);
    // A point at the top of a 75.95 degree high view lands on the screen's top edge.
    const double s = ProjectionScale(310, 240);
    const double half = 75.95 * 0.5 * kDeg;
    double x = 0, y = 0;
    CHECK(OnScreen({0, -std::sin(half), std::cos(half)}, true, {}, {}, s, 320, 240, x, y) && Near(y, 0, 1e-6) && Near(x, 320, 1e-6));
}

void TheAimShowsWhereTheDrawnViewPutsIt() {
    double x = 0, y = 0;
    // A lean right keeps a near point where it is in the world: it shows left of centre.
    CHECK(OnScreen({0, 0, 100}, false, {10, 0, 0}, {}, 300, 320, 240, x, y) && x < 320);
    // Behind the drawn view, or on the eye, nothing shows.
    CHECK(!OnScreen({0, 0, 1}, true, {}, {0, 180}, 300, 320, 240, x, y));
    CHECK(!OnScreen({0, 0, 0}, false, {}, {}, 300, 320, 240, x, y));
}

void ALineMeetsATriangleWhereItCrossesIt() {
    const V3 a{0, 0, 10}, b{10, 0, 10}, c{0, 10, 10};
    const auto t = world::MeetsTriangle({1, 1, 0}, {0, 0, 1}, a, b, c);
    CHECK(t && Near(*t, 10));
    // Either winding.
    CHECK(world::MeetsTriangle({1, 1, 0}, {0, 0, 1}, a, c, b).has_value());
    // Beside it, behind the start, or along it: no.
    CHECK(!world::MeetsTriangle({8, 8, 0}, {0, 0, 1}, a, b, c));
    CHECK(!world::MeetsTriangle({1, 1, 20}, {0, 0, 1}, a, b, c));
    CHECK(!world::MeetsTriangle({1, 0, 5}, {1, 0, 0}, {0, 0, 10}, {10, 0, 10}, {0, 0, 20}));
}

// How the Steam arx.exe keeps its camera, the level's grid and polygons and
// an object near the player (discover.h), read off its code by hand
// (2026-11-12 and 2026-11-25): the camera setup's stores, the depth setter's
// and the camera preparation's reads (0x0054D890), the line walk's reads
// (0x00546910) and the corner copy of the function its polygon test calls
// (0x00547560), and the sphere collision's (0x00429BD0); and for the roll,
// the main projection's centre, the portal test's corner copies and the
// object draw's view.
constexpr found::CameraLayout kSteamCamera{.eye = 0x2C, .focal = 0x50, .angles = 0xAC, .centre = 0x128, .depth = 0x158};
constexpr found::Grid kSteamGrid{.width = 0xC8004, .depth = 0xC8006, .xScale = 0xC800C, .zScale = 0xC8010, .cells = 0xC8014,
                                 .cellSize = 0x28, .cellPolyCount = 0x2, .cellPolys = 0x10};
constexpr found::Polygons kSteamPolygons{
    .type = 0, .quad = 0x40, .seeThrough = 0x4, .passable = 0x4 | 0x8 | 0x4000, .size = 0x18C, .corners = 0x34, .cornerSize = 0x20};
constexpr found::ObjectLayout kSteamObjects{.entrySize = 0x10, .entryObject = 0x4, .entryShown = 0xC, .number = 0, .mesh = 0xA0, .flags = 0,
                                            .boundsMin = 0x460, .boundsMax = 0x46C, .faceCount = 0x234, .faces = 0x25C, .vertices = 0x258,
                                            .faceSize = 0x74, .faceType = 0, .faceCorners = 0x6, .vertexSize = 0x44, .vertexWorld = 0x20,
                                            .character = 0x8, .fixed = 0x10, .noCollisions = 0x200, .hidden = 0x200};
constexpr std::int32_t kSteamProjectedCentre = 0x20, kSteamPortalCorners = 0xB4, kSteamPortalCornerSize = 0x20, kSteamVertexView = 0x38;
constexpr std::uint16_t kPanels = 0x0001 | 0x0004 | 0x0080 | 0x0100;
// The fakes below keep each field apart from the others and from the game's,
// so that a read of the wrong field, or of the game's own offset, is met by
// the tests.
constexpr found::Grid kGrid{.width = 0x106, .depth = 0x104, .xScale = 0x110, .zScale = 0x10C, .cells = 0x118,
                            .cellSize = 0x30, .cellPolyCount = 0x6, .cellPolys = 0x20};
constexpr found::Polygons kPolygons{
    .type = 8, .quad = 0x100, .seeThrough = 0x2, .passable = 0x2 | 0x20 | 0x1000, .size = 0x120, .corners = 0x40, .cornerSize = 0x1C};
// A flag the fake level's water has: in kPolygons.passable, not in seeThrough.
constexpr std::uint32_t kWater = 0x20;
constexpr found::ObjectLayout kObjects{.entrySize = 0x18, .entryObject = 0xC, .entryShown = 0x4, .number = 0x10, .mesh = 0x30, .flags = 0x10,
                                       .boundsMin = 0x50, .boundsMax = 0x64, .faceCount = 0x8, .faces = 0x14, .vertices = 0x1C,
                                       .faceSize = 0x20, .faceType = 2, .faceCorners = 0xA, .vertexSize = 0x30, .vertexWorld = 0x10,
                                       .character = 0x20, .fixed = 0x40, .noCollisions = 0x800, .hidden = 0x1000};
// A flag of neither a character nor a fixed object, as an item has.
constexpr std::uint32_t kItem = 0x4;

// A level laid out as kGrid and kPolygons say, with a 100 unit grid of 8 by 8
// cells.
struct FakeLevel {
    std::vector<std::uint8_t> background = std::vector<std::uint8_t>(kGrid.cells + 4);
    std::vector<std::uint8_t> cells = std::vector<std::uint8_t>(64 * kGrid.cellSize);
    std::vector<std::vector<std::uint8_t>> polys = std::vector<std::vector<std::uint8_t>>(64);

    template <class T>
    static void Put(std::uint8_t* at, T v) {
        std::memcpy(at, &v, sizeof v);
    }

    FakeLevel() {
        Put<std::int16_t>(&background[kGrid.width], 8);
        Put<std::int16_t>(&background[kGrid.depth], 8);
        Put<float>(&background[kGrid.xScale], 0.01f);
        Put<float>(&background[kGrid.zScale], 0.01f);
        Put<std::uintptr_t>(&background[kGrid.cells], reinterpret_cast<std::uintptr_t>(cells.data()));
    }

    // A polygon kept in cell (x, z); a quad when its type has kPolygons.quad.
    void Add(int x, int z, std::uint32_t type, const V3& a, const V3& b, const V3& c, const V3& d) {
        std::vector<std::uint8_t>& list = polys[x + z * 8];
        const std::size_t at = list.size();
        list.resize(at + kPolygons.size);
        Put<std::uint32_t>(&list[at + kPolygons.type], type);
        const V3 corners[4] = {a, b, c, d};
        for (int i = 0; i < 4; ++i) {
            std::uint8_t* corner = &list[at + kPolygons.corners + i * kPolygons.cornerSize];
            Put<float>(corner, static_cast<float>(corners[i].x));
            Put<float>(corner + 4, static_cast<float>(corners[i].y));
            Put<float>(corner + 8, static_cast<float>(corners[i].z));
        }
        std::uint8_t* cell = &cells[(x + z * 8) * kGrid.cellSize];
        Put<std::int16_t>(cell + kGrid.cellPolyCount, static_cast<std::int16_t>(list.size() / kPolygons.size));
        Put<std::uintptr_t>(cell + kGrid.cellPolys, reinterpret_cast<std::uintptr_t>(list.data()));
    }

    std::uintptr_t Address() const { return reinterpret_cast<std::uintptr_t>(background.data()); }
    world::Scene Scene() const { return {Address(), kGrid, kPolygons, 0, 0, kObjects}; }
};

// Objects near the player laid out as kObjects says: each a box of faces
// from `lo` to `hi`, with the bounds the game drew it at.
struct FakeObjects {
    struct One {
        std::vector<std::uint8_t> object = std::vector<std::uint8_t>(kObjects.boundsMax + 12);
        std::vector<std::uint8_t> mesh = std::vector<std::uint8_t>(kObjects.vertices + 4);
        std::vector<std::uint8_t> faces;
        std::vector<std::uint8_t> vertices;
    };
    std::vector<std::unique_ptr<One>> all;
    std::vector<std::uint8_t> list;

    template <class T>
    static void Put(std::uint8_t* at, T v) {
        std::memcpy(at, &v, sizeof v);
    }

    // A box's front face at z = lo.z (two triangles), facing the line along +z.
    void Add(std::int32_t number, std::uint32_t flags, std::int32_t shown, const V3& lo, const V3& hi, std::uint32_t faceType = 0) {
        auto one = std::make_unique<One>();
        Put<std::uint32_t>(&one->object[kObjects.flags], flags);
        Put<std::uintptr_t>(&one->object[kObjects.mesh], reinterpret_cast<std::uintptr_t>(one->mesh.data()));
        const float bounds[6] = {static_cast<float>(lo.x), static_cast<float>(lo.y), static_cast<float>(lo.z),
                                 static_cast<float>(hi.x), static_cast<float>(hi.y), static_cast<float>(hi.z)};
        std::memcpy(&one->object[kObjects.boundsMin], &bounds[0], 3 * sizeof(float));
        std::memcpy(&one->object[kObjects.boundsMax], &bounds[3], 3 * sizeof(float));
        const V3 corners[4] = {{lo.x, lo.y, lo.z}, {hi.x, lo.y, lo.z}, {lo.x, hi.y, lo.z}, {hi.x, hi.y, lo.z}};
        one->vertices.resize(4 * kObjects.vertexSize);
        for (int i = 0; i < 4; ++i) {
            std::uint8_t* v = &one->vertices[i * kObjects.vertexSize + kObjects.vertexWorld];
            Put<float>(v, static_cast<float>(corners[i].x));
            Put<float>(v + 4, static_cast<float>(corners[i].y));
            Put<float>(v + 8, static_cast<float>(corners[i].z));
        }
        const std::uint16_t ids[2][3] = {{0, 1, 2}, {1, 3, 2}};
        one->faces.resize(2 * kObjects.faceSize);
        for (int f = 0; f < 2; ++f) {
            Put<std::uint32_t>(&one->faces[f * kObjects.faceSize + kObjects.faceType], faceType);
            for (int k = 0; k < 3; ++k) Put<std::uint16_t>(&one->faces[f * kObjects.faceSize + kObjects.faceCorners + 2 * k], ids[f][k]);
        }
        Put<std::int32_t>(&one->mesh[kObjects.faceCount], 2);
        Put<std::uintptr_t>(&one->mesh[kObjects.faces], reinterpret_cast<std::uintptr_t>(one->faces.data()));
        Put<std::uintptr_t>(&one->mesh[kObjects.vertices], reinterpret_cast<std::uintptr_t>(one->vertices.data()));
        const std::size_t at = list.size();
        list.resize(at + kObjects.entrySize);
        Put<std::int32_t>(&list[at + kObjects.number], number);
        Put<std::uintptr_t>(&list[at + kObjects.entryObject], reinterpret_cast<std::uintptr_t>(one->object.data()));
        Put<std::int32_t>(&list[at + kObjects.entryShown], shown);
        all.push_back(std::move(one));
    }

    world::Scene With(std::uintptr_t background) const {
        return {background, kGrid, kPolygons, reinterpret_cast<std::uintptr_t>(list.data()), static_cast<int>(list.size() / kObjects.entrySize),
                kObjects};
    }
};

void TheLevelIsMetExactly() {
    constexpr std::uint32_t kQuad = kPolygons.quad;
    FakeLevel level;
    // A wall across x = 350, kept in the cell next to the one it stands in, as
    // the game can keep a polygon.
    level.Add(2, 1, kQuad, {350, -300, 100}, {350, -300, 200}, {350, 100, 100}, {350, 100, 200});
    // A see-through pane at x = 250, which neither sight nor the body stops at.
    level.Add(2, 1, kQuad | kPolygons.seeThrough, {250, -300, 100}, {250, -300, 200}, {250, 100, 100}, {250, 100, 200});
    // Water at x = 300: it stops sight, not the body.
    level.Add(3, 1, kQuad | kWater, {300, -300, 100}, {300, -300, 200}, {300, 100, 100}, {300, 100, 200});
    const V3 from{150, -170, 150}, east{1, 0, 0};
    world::Trace t = world::Distance(level.Scene(), from, east, 1000, world::Stops::Body);
    CHECK(t.level && t.hit && Near(*t.hit, 200, 1e-3));
    t = world::Distance(level.Scene(), from, east, 1000, world::Stops::Sight);
    CHECK(t.level && t.hit && Near(*t.hit, 150, 1e-3));
    // The quad's second triangle.
    t = world::Distance(level.Scene(), {150, 50, 190}, east, 1000, world::Stops::Body);
    CHECK(t.hit && Near(*t.hit, 200, 1e-3));
    // Short of the wall, clear; the other way, clear.
    t = world::Distance(level.Scene(), from, east, 199, world::Stops::Body);
    CHECK(t.level && !t.hit);
    t = world::Distance(level.Scene(), from, {-1, 0, 0}, 1000, world::Stops::Body);
    CHECK(t.level && !t.hit);
    // A line from outside the grid that enters it still meets the wall.
    t = world::Distance(level.Scene(), {-50, -170, 150}, east, 1000, world::Stops::Body);
    CHECK(t.hit && Near(*t.hit, 400, 1e-3));
    // A line that clips the corner of cell (2, 4) between two samples, in cells
    // (2, 3) and (3, 4), meets a polygon there kept in cell (1, 5), two cells
    // from either sample.
    level.Add(1, 5, 0, {294, -300, 405}, {300, -300, 399}, {297, 100, 402}, {});
    const double r2 = std::sqrt(0.5);
    t = world::Distance(level.Scene(), {290, -170, 395}, {r2, 0, r2}, 1000, world::Stops::Body);
    CHECK(t.hit && Near(*t.hit, 7 * std::sqrt(2.0), 1e-3));
    // No level loaded: nothing asked.
    CHECK(!world::Distance(world::Scene{}, from, east, 1000, world::Stops::Body).level);
}

void ObjectsAreMetByTheirFaces() {
    FakeLevel level;
    FakeObjects objects;
    const V3 from{150, -170, 150}, north{0, 0, 1};
    // The player himself, though in the line's way, is never met.
    objects.Add(0, 0, 1, {100, -300, 160}, {200, 0, 170});
    // A chest (fixed) 50 ahead.
    objects.Add(7, kObjects.fixed, 1, {100, -300, 200}, {200, 0, 260});
    world::Trace t = world::Distance(objects.With(level.Address()), from, north, 1000, world::Stops::Body);
    CHECK(t.level && t.hit && Near(*t.hit, 50, 1e-3) && t.object);
    // What the player walks through stops sight, not the body: an item, and a
    // fixed object or a character marked as no collision. A character stops both.
    for (const std::uint32_t flags : {kItem, kObjects.fixed | kObjects.noCollisions, kObjects.character | kObjects.noCollisions}) {
        FakeObjects ghost;
        ghost.Add(3, flags, 1, {100, -300, 180}, {200, 0, 190});
        t = world::Distance(ghost.With(level.Address()), from, north, 1000, world::Stops::Body);
        CHECK(t.level && !t.hit);
        t = world::Distance(ghost.With(level.Address()), from, north, 1000, world::Stops::Sight);
        CHECK(t.hit && Near(*t.hit, 30, 1e-3) && t.object);
    }
    FakeObjects character;
    character.Add(4, kObjects.character, 1, {100, -300, 180}, {200, 0, 190});
    t = world::Distance(character.With(level.Address()), from, north, 1000, world::Stops::Body);
    CHECK(t.hit && Near(*t.hit, 30, 1e-3));
    // Not in the scene, hidden faces, or bounds inside out (never drawn): not met.
    FakeObjects unseen;
    unseen.Add(5, kObjects.fixed, 2, {100, -300, 180}, {200, 0, 190});
    unseen.Add(6, kObjects.fixed, 1, {100, -300, 180}, {200, 0, 190}, kObjects.hidden);
    unseen.Add(8, kObjects.fixed, 1, {200, 0, 190}, {100, -300, 180});
    CHECK(!world::Distance(unseen.With(level.Address()), from, north, 1000, world::Stops::Sight).hit);
    // The level's wall nearer than an object is what is met.
    level.Add(1, 1, kPolygons.quad, {100, -300, 175}, {200, -300, 175}, {100, 100, 175}, {200, 100, 175});
    t = world::Distance(objects.With(level.Address()), from, north, 1000, world::Stops::Body);
    CHECK(t.hit && Near(*t.hit, 25, 1e-3) && !t.object);
    // An object nearer than the wall is what is met.
    FakeObjects near;
    near.Add(9, kObjects.fixed, 1, {100, -300, 160}, {200, 0, 170});
    t = world::Distance(near.With(level.Address()), from, north, 1000, world::Stops::Body);
    CHECK(t.hit && Near(*t.hit, 10, 1e-3) && t.object);
}

struct InstalledBuild {
    const char* game;
    std::uint32_t timeDateStamp, sizeOfImage;
    std::uintptr_t camera, playerAngles, activate, render, otherView;
    std::uintptr_t blocked, interface, cinemascope;
    std::uintptr_t drawBitmap, crosshairReturnsTo;
    std::uintptr_t pickAt, pickReturnsTo, mouse;
    std::uintptr_t walk, background;
    std::uintptr_t objects;
    std::uintptr_t activeCamera;
    std::vector<std::uintptr_t> projections, portals;
    std::uintptr_t objectSite, viewMatrix, viewReturnsTo;
};

// What discovery must find on the Steam arx.exe (1.21, Steam build 5044129),
// read off its code by hand (2026-11-12): the camera setup's stores of 4340,
// 900, 3 and 268, the active camera's setter the first call after them, the
// render the member of the DANAE class's table that calls it with the
// player's camera after setting the other view flag, the controls flag and the
// player's interface flags the handler of "SETPLAYERCONTROLS" writes, the
// cinematic flag the function the "CINEMASCOPE" handler calls sets, the
// crosshair the bitmap draw call that draws the texture loaded from
// "cruz.bmp", the pick the object pick call after the mouse is put at the
// screen's centre, and the line walk the one reader of the float 20000 / 1.5,
// and the level the global it loads before reading the grid at +C8004 to
// +C8014, and the objects' list the one the sphere collision walks
// (0x00429BD0); and for the roll the active camera's global, the two
// projections with no roll, the three places the portal test has projected a
// portal, the one the object draw has projected a vertex, and the view matrix
// build with its call in the screen frustum's build
// (arx-fatalis-headtracking src/build_profile.cpp:66-89).
std::vector<InstalledBuild> InstalledBuilds() {
    return {
        {"Arx Fatalis 1.21 (Steam arx.exe)", 0x5EBEEFD7, 0x00702000, 0x008D84F0, 0x00853C54, 0x0054EBF0, 0x0051C940, 0x009A47CC,
         0x00853F90, 0x00853CFA, 0x007F2DF8, 0x0053FF10, 0x0045869C, 0x005155E0, 0x00463DC0, 0x008D84EC, 0x00546910, 0x00A08BB8, 0x007F02D4,
         0x00A08BBC, {0x0054F4D0, 0x00548CC0}, {0x004B2DDF, 0x004B37BD, 0x004B3AE9}, 0x00550D8E, 0x0056D730, 0x004BD7E9},
    };
}

void InstalledGame(const std::string& path) {
    std::printf("installed game %s\n", path.c_str());
    const std::uintptr_t base = tools::MapImage(path.c_str());
    const std::uintptr_t nt = base + code::U32(base + 0x3C);
    const std::uint32_t stamp = code::U32(nt + 8), size = code::U32(nt + 0x50);
    const std::vector<InstalledBuild> builds = InstalledBuilds();
    const auto b = std::find_if(builds.begin(), builds.end(),
                                [&](const InstalledBuild& x) { return x.timeDateStamp == stamp && x.sizeOfImage == size; });
    if (b == builds.end()) {
        CHECK(!"the build is one of those with values to compare");
        std::printf("   time_date_stamp 0x%08X, size_of_image 0x%08X\n", stamp, size);
        return;
    }
    std::printf("   %s\n", b->game);
    const code::Code code(code::FromHeaders(base));
    const found::Found f = found::Discover(code);
    const found::Core& c = f.core;
    CHECK(c.camera == b->camera && c.playerAngles == b->playerAngles && c.activate == b->activate);
    CHECK(c.render == b->render && c.otherView == b->otherView);
    const found::CameraLayout& cam = c.layout;
    std::printf("   camera: eye +%X, focal +%X, angles +%X, centre +%X, far plane +%X\n", cam.eye, cam.focal, cam.angles, cam.centre, cam.depth);
    CHECK(cam == kSteamCamera);
    if (!f.controls.value) std::printf("   no controls: %s\n", f.controls.why.c_str());
    CHECK(f.controls.value && f.controls.value->blocked == b->blocked && f.controls.value->interface == b->interface &&
          f.controls.value->panels == kPanels);
    if (!f.cinemascope.value) std::printf("   no cinemascope: %s\n", f.cinemascope.why.c_str());
    CHECK(f.cinemascope.value && f.cinemascope.value->flag == b->cinemascope);
    if (!f.crosshair.value) std::printf("   no crosshair: %s\n", f.crosshair.why.c_str());
    CHECK(f.crosshair.value && f.crosshair.value->drawBitmap == b->drawBitmap && f.crosshair.value->returnsTo == b->crosshairReturnsTo);
    if (!f.pick.value) std::printf("   no pick: %s\n", f.pick.why.c_str());
    CHECK(f.pick.value && f.pick.value->pickAt == b->pickAt && f.pick.value->returnsTo == b->pickReturnsTo &&
          f.pick.value->mouse == b->mouse);
    if (!f.level.value) std::printf("   no level: %s\n", f.level.why.c_str());
    CHECK(f.level.value && f.level.value->walk == b->walk && f.level.value->background == b->background);
    if (const auto& l = f.level.value) {
        const found::Polygons& p = l->polygons;
        std::printf("   polygons: type +%X, quad flag %X, see-through %X, passable %X, %X bytes, corners at +%X, %X apart\n", p.type, p.quad,
                    p.seeThrough, p.passable, p.size, p.corners, p.cornerSize);
        CHECK(p == kSteamPolygons);
        const found::Grid& g = l->grid;
        std::printf("   grid: width +%X, depth +%X, x scale +%X, z scale +%X, cells +%X, a cell %X bytes, its count +%X, its polygons +%X\n",
                    g.width, g.depth, g.xScale, g.zScale, g.cells, g.cellSize, g.cellPolyCount, g.cellPolys);
        CHECK(g == kSteamGrid);
    }
    if (!f.objects.value) std::printf("   no objects: %s\n", f.objects.why.c_str());
    CHECK(f.objects.value && f.objects.value->list == b->objects && f.objects.value->count == b->objects + 4);
    if (const auto& o = f.objects.value) {
        const found::ObjectLayout& l = o->layout;
        std::printf("   objects: number +%X, flags +%X, face type +%X, character %X, fixed %X, no collision %X, hidden %X\n", l.number, l.flags,
                    l.faceType, l.character, l.fixed, l.noCollisions, l.hidden);
        std::printf("   objects: entry %X bytes, object +%X, shown +%X; object mesh +%X, bounds +%X to +%X; mesh face count +%X, faces +%X, "
                    "vertices +%X; face %X bytes, corners +%X; vertex %X bytes, world +%X\n",
                    l.entrySize, l.entryObject, l.entryShown, l.mesh, l.boundsMin, l.boundsMax, l.faceCount, l.faces, l.vertices, l.faceSize,
                    l.faceCorners, l.vertexSize, l.vertexWorld);
        CHECK(l == kSteamObjects);
    }
    CHECK(c.activeCamera == b->activeCamera);
    if (!f.roll.value) std::printf("   no roll: %s\n", f.roll.why.c_str());
    CHECK(f.roll.value);
    if (const auto& r = f.roll.value) {
        std::vector<std::uintptr_t> projections = r->projections, portals = r->portals;
        std::sort(projections.begin(), projections.end());
        std::sort(portals.begin(), portals.end());
        std::vector<std::uintptr_t> wantProjections = b->projections, wantPortals = b->portals;
        std::sort(wantProjections.begin(), wantProjections.end());
        std::sort(wantPortals.begin(), wantPortals.end());
        CHECK(projections == wantProjections && portals == wantPortals);
        CHECK(r->object == b->objectSite && r->viewMatrix == b->viewMatrix && r->viewReturnsTo == b->viewReturnsTo);
        CHECK(r->portalType == kSteamPolygons.type && r->portalQuad == kSteamPolygons.quad);
        std::printf("   roll: projected centre +%X, portal corners +%X %X apart, vertex view +%X\n", r->projectedCentre, r->portalCorners,
                    r->portalCornerSize, r->vertexView);
        CHECK(r->projectedCentre == kSteamProjectedCentre && r->portalCorners == kSteamPortalCorners &&
              r->portalCornerSize == kSteamPortalCornerSize && r->vertexView == kSteamVertexView);
    }
}

}  // namespace

int main() {
    uht::test::Run("TheDecoderReadsTheStoresDiscoveryLooksFor", [] { TheDecoderReadsTheStoresDiscoveryLooksFor(); });
    uht::test::Run("TheImmediatesReadAsDiscoveryKeepsThem", [] { TheImmediatesReadAsDiscoveryKeepsThem(); });
    uht::test::Run("ForwardIsWhereTheProjectionLooks", [] { ForwardIsWhereTheProjectionLooks(); });
    uht::test::Run("TheCameraGoesIntoTheSharedFrame", [] { TheCameraGoesIntoTheSharedFrame(); });
    uht::test::Run("TheRollTurnsTheScreenAndTheFrustumAlike", [] { TheRollTurnsTheScreenAndTheFrustumAlike(); });
    uht::test::Run("TheHeadTurnsTheDrawnAngles", [] { TheHeadTurnsTheDrawnAngles(); });
    uht::test::Run("TheFocalMapsToTheFovTheEngineDraws", [] { TheFocalMapsToTheFovTheEngineDraws(); });
    uht::test::Run("TheAimShowsWhereTheDrawnViewPutsIt", [] { TheAimShowsWhereTheDrawnViewPutsIt(); });
    uht::test::Run("ALineMeetsATriangleWhereItCrossesIt", [] { ALineMeetsATriangleWhereItCrossesIt(); });
    uht::test::Run("TheLevelIsMetExactly", [] { TheLevelIsMetExactly(); });
    uht::test::Run("ObjectsAreMetByTheirFaces", [] { ObjectsAreMetByTheirFaces(); });
    const char* exes = std::getenv("ARX_GAME_EXES");
    if (!exes || !*exes) {
        std::printf("No exe named in ARX_GAME_EXES: the installed-game check did not run.\n");
    } else {
        const std::string list = exes;
        for (std::size_t start = 0; start <= list.size();) {
            const std::size_t end = list.find(';', start);
            const std::string one = list.substr(start, end == std::string::npos ? std::string::npos : end - start);
            if (!one.empty()) {
                try {
                    InstalledGame(one);
                } catch (const std::exception& e) {
                    ++uht::test::g_failures;
                    std::printf("FAIL InstalledGame %s threw: %s\n", one.c_str(), e.what());
                }
            }
            if (end == std::string::npos) break;
            start = end + 1;
        }
    }
    return uht::test::Tally();
}
