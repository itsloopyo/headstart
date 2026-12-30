// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// Creation Engine discovery against a synthetic process: a module with MSVC
// RTTI for PlayerCamera and NiCamera, the camera (a heap object behind a
// global, or a static), and its scene graph laid out as each generation lays
// it out. Then the frame conversions, the shipped profiles, the code finders
// against a synthetic image, and, for every exe named in CREATION_GAME_EXES
// (semicolon separated), the code finders against the real thing.

#include <exception>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include "aim_projection.h"
#include "creation_code.h"
#include "creation_discovery.h"
#include "creation_features.h"
#include "creation_lean.h"
#include "creation_profile.h"
#include "first_person_pass.h"
#include "member_scan.h"
#include "node_math.h"
#include "ship_math.h"
#include "sights.h"
#include "weapon_pass.h"
#include "../../common/tests/profile_dirs.h"

using namespace uht;
using namespace uht::creation;

namespace {

int g_checks = 0;
int g_failures = 0;

#define CHECK(cond)                                                     \
    do {                                                                \
        ++g_checks;                                                     \
        if (!(cond)) {                                                  \
            ++g_failures;                                               \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        }                                                               \
    } while (0)

#define CHECK_NEAR(a, b, tol)                                                                              \
    do {                                                                                                   \
        ++g_checks;                                                                                        \
        const double va = (a), vb = (b);                                                                   \
        if (!(std::abs(va - vb) <= (tol))) {                                                               \
            ++g_failures;                                                                                  \
            std::printf("FAIL %s:%d: %s == %s (%.6f vs %.6f)\n", __FILE__, __LINE__, #a, #b, va, vb); \
        }                                                                                                  \
    } while (0)

constexpr std::uintptr_t kBase = 0x140000000;
constexpr std::uintptr_t kCode = kBase + 0x1000;
constexpr std::uintptr_t kRdata = kBase + 0x10000;
constexpr std::uintptr_t kData = kBase + 0x40000;
constexpr std::uintptr_t kEnd = kBase + 0x80000;
constexpr std::uintptr_t kHeap = 0x250000000;
constexpr std::size_t kHeapSize = 0x10000;

class Process final : public cameraunlock::memory::Memory {
public:
    Process() : image_(kEnd - kBase), heap_(kHeapSize) {
        map.base = kBase;
        map.end = kEnd;
        map.code = {{kCode, kRdata}};
        map.readonly = {{kRdata, kData}};
        map.writable = {{kData, kEnd}};
    }

    bool Read(std::uintptr_t addr, void* out, std::size_t size) const override {
        if (const std::uint8_t* p = At(addr, size)) {
            std::memcpy(out, p, size);
            return true;
        }
        return false;
    }

    template <class T>
    void Put(std::uintptr_t addr, const T& v) {
        std::uint8_t* p = const_cast<std::uint8_t*>(At(addr, sizeof(T)));
        if (!p) throw std::runtime_error("write outside the process");
        std::memcpy(p, &v, sizeof(T));
    }
    void PutText(std::uintptr_t addr, const std::string& s) {
        for (std::size_t i = 0; i <= s.size(); ++i) Put<char>(addr + i, i < s.size() ? s[i] : '\0');
    }

    // A class with RTTI: type descriptor in .data, locator and vtable in
    // .rdata, every slot pointing at code. Returns the vtable.
    std::uintptr_t AddClass(const std::string& name, int slots) {
        const std::uintptr_t td = nextData_;
        nextData_ += 0x10 + ((name.size() + 4 + 3 + 1 + 15) & ~std::size_t{15});
        Put<std::uint64_t>(td, kRdata + 0x8);  // type_info's vtable
        PutText(td + 0x10, ".?AV" + name + "@@");
        const std::uintptr_t col = nextRdata_;
        const std::uint32_t d[6] = {1, 0, 0, static_cast<std::uint32_t>(td - kBase), 0,
                                    static_cast<std::uint32_t>(col - kBase)};
        for (int i = 0; i < 6; ++i) Put<std::uint32_t>(col + i * 4, d[i]);
        Put<std::uint64_t>(col + 24, col);
        const std::uintptr_t vtable = col + 32;
        for (int i = 0; i < slots; ++i) Put<std::uint64_t>(vtable + i * 8, kCode + 0x100 * (nextFn_++));
        nextRdata_ = vtable + slots * 8 + 16;
        return vtable;
    }

    std::uintptr_t Heap(std::size_t size) {
        const std::uintptr_t at = nextHeap_;
        nextHeap_ += (size + 15) & ~std::size_t{15};
        return at;
    }

    std::uintptr_t DataSlot() {
        const std::uintptr_t at = nextData_;
        nextData_ += 16;
        return at;
    }

    cameraunlock::memory::ModuleMap map;

private:
    const std::uint8_t* At(std::uintptr_t addr, std::size_t size) const {
        if (addr >= kBase && addr + size <= kEnd) return image_.data() + (addr - kBase);
        if (addr >= kHeap && addr + size <= kHeap + kHeapSize) return heap_.data() + (addr - kHeap);
        return nullptr;
    }

    std::vector<std::uint8_t> image_, heap_;
    std::uintptr_t nextData_ = kData + 0x100, nextRdata_ = kRdata + 0x100, nextHeap_ = kHeap + 0x100;
    int nextFn_ = 1;
};

using M3 = double[3][3];

void RotZ(double deg, M3 m) {
    const double r = deg * 3.14159265358979323846 / 180, c = std::cos(r), s = std::sin(r);
    const double v[3][3] = {{c, -s, 0}, {s, c, 0}, {0, 0, 1}};
    std::memcpy(m, v, sizeof(v));
}
void RotX(double deg, M3 m) {
    const double r = deg * 3.14159265358979323846 / 180, c = std::cos(r), s = std::sin(r);
    const double v[3][3] = {{1, 0, 0}, {0, c, -s}, {0, s, c}};
    std::memcpy(m, v, sizeof(v));
}

// Stores a column-convention rotation `m` (columns are the node's axes) as a
// generation keeps it.
void PutRotation(Process& p, std::uintptr_t at, const M3 m, Storage s, Orientation o, const double t[3]) {
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c)
            p.Put<float>(at + r * RowStride(s) + c * 4, static_cast<float>(o == Orientation::AxesInColumns ? m[r][c] : m[c][r]));
    for (int k = 0; k < 3; ++k) p.Put<float>(at + TranslateAt(s) + k * 4, static_cast<float>(t[k]));
    p.Put<float>(at + TranslateAt(s) + 12, 1.0f);
}

struct Planted {
    std::uintptr_t playerCameraVtable, niCameraVtable, camera, slot, niCamera;
};

// A player camera whose root is turned `yaw` about Z and pitched `pitch`
// about the body's right axis, with the NiCamera under it.
Planted Plant(Process& p, const Layout& L, Orientation o, bool staticCamera, double yaw, double pitch) {
    Planted out{};
    out.playerCameraVtable = p.AddClass("PlayerCamera", 8);
    out.niCameraVtable = p.AddClass("NiCamera", 8);
    p.AddClass("ThirdPersonState", 4);
    out.camera = staticCamera ? p.DataSlot() : p.Heap(0x200);
    if (staticCamera) {
        // A static camera needs room for its members in .data.
        for (int i = 0; i < 0x20; ++i) p.DataSlot();
    } else {
        out.slot = p.DataSlot();
        p.Put<std::uint64_t>(out.slot, out.camera);
    }
    p.Put<std::uint64_t>(out.camera, out.playerCameraVtable);
    const std::uintptr_t root = p.Heap(0x200);
    const std::uintptr_t children = p.Heap(0x20);
    out.niCamera = p.Heap(0x200);
    p.Put<std::uint64_t>(out.camera + L.cameraRoot, root);
    p.Put<std::uint64_t>(root + L.children, children);
    p.Put<std::uint64_t>(children, out.niCamera);
    p.Put<std::uint64_t>(out.niCamera, out.niCameraVtable);

    M3 yawM, pitchM, parent;
    RotZ(yaw, yawM);
    RotX(pitch, pitchM);
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) parent[i][j] = yawM[i][0] * pitchM[0][j] + yawM[i][1] * pitchM[1][j] + yawM[i][2] * pitchM[2][j];
    // The camera's forward is the body's Y, its up the body's Z, its right the body's X.
    const M3 local = {{0, 0, 1}, {1, 0, 0}, {0, 1, 0}};
    M3 world;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) world[i][j] = parent[i][0] * local[0][j] + parent[i][1] * local[1][j] + parent[i][2] * local[2][j];
    const double rootPos[3] = {100, 200, 300}, zero[3] = {0, 0, 0};
    PutRotation(p, root + L.world, parent, L.storage, o, rootPos);
    PutRotation(p, out.niCamera + L.local, local, L.storage, o, zero);
    PutRotation(p, out.niCamera + L.world, world, L.storage, o, rootPos);
    return out;
}

// How each generation's nodes keep their children and transforms, as the
// game's code says (TestChildList, TestTransform and the installed games).
NodeShape NodesFor(const char* name) {
    if (std::strcmp(name, "skyrim-se") == 0) return {0x118, 0x122, 8, Storage::Packed, 0x30, 0x34, 0x30, 0x48, 0x7C, 0x10, 0};
    if (std::strcmp(name, "fallout-4") == 0) return {0x128, 0x132, 8, Storage::Padded, 0x3C, 0x40, 0x28, 0x30, 0x70, 0x10, 0x18};
    if (std::strcmp(name, "starfield") == 0) return {0x138, 0x142, 8, Storage::Padded, 0x3C, 0x40, 0x38, 0x40, 0x80, 0x10, 0x18};
    throw std::runtime_error(name);
}

// Where each generation's TESCamera keeps its root node and which slot of
// PlayerCamera's vtable its TESCamera::Update is in, as the game's code says
// (TestCameraState, TestCameraUpdate and the installed games).
CameraShape CameraFor(const char* name) {
    if (std::strcmp(name, "skyrim-se") == 0) return {0x20, 2};
    if (std::strcmp(name, "fallout-4") == 0) return {0x20, 3};
    if (std::strcmp(name, "starfield") == 0) return {0x08, 3};
    throw std::runtime_error(name);
}

// The layout Discover fills in from each generation's nodes and camera.
Layout LayoutNamed(const char* name) {
    const NodeShape n = NodesFor(name);
    const CameraShape c = CameraFor(name);
    Layout l;
    l.cameraRoot = c.cameraRoot;
    l.updateSlot = c.updateSlot;
    l.children = n.children;
    l.childCount = n.childCount;
    l.childStride = n.childStride;
    l.storage = n.storage;
    l.scale = n.scale;
    l.transformSize = n.transformSize;
    l.parent = n.parent;
    l.local = n.local;
    l.world = n.world;
    l.nodeName = n.name;
    l.nameText = n.nameText;
    return l;
}

void TestDiscovery(const char* name, Orientation o, bool staticCamera) {
    Process p;
    const Layout& L = LayoutNamed(name);
    const Planted planted = Plant(p, L, o, staticCamera, 40, -10);
    const auto pc = FindRtti(p, p.map, "PlayerCamera");
    CHECK(pc && pc->vtable == planted.playerCameraVtable);
    CHECK(ClassOf(p, p.map, planted.niCamera) == "NiCamera");
    CHECK(ClassOf(p, p.map, planted.camera) == "PlayerCamera");

    const Result r = Discover(p, p.map, NodesFor(name), CameraFor(name));
    if (!r.found) std::printf("  %s: %s\n", name, r.why.c_str());
    CHECK(r.found.has_value());
    if (!r.found) return;
    CHECK(r.found->layout.cameraRoot == L.cameraRoot && r.found->layout.world == L.world && r.found->layout.nodeName == L.nodeName &&
          r.found->layout.nameText == L.nameText);
    CHECK(r.found->orientation == o);
    CHECK(r.found->playerCamera == planted.camera);
    CHECK(r.found->playerCameraSlot == planted.slot);
    CHECK(r.found->niCameraVtable == planted.niCameraVtable);
    CHECK(r.found->update == p.Ptr(planted.playerCameraVtable + L.updateSlot * 8));
}

void TestRestPoseRetries() {
    Process p;
    Plant(p, LayoutNamed("skyrim-se"), Orientation::AxesInColumns, false, 0, 0);
    const Result r = Discover(p, p.map, NodesFor("skyrim-se"), CameraFor("skyrim-se"));
    CHECK(!r.found);
    CHECK(r.retry);
}

// A ship cell holds the camera root at identity: the profile's order is taken
// then, and a turned root that composes the other way refuses it.
void TestRestPoseTakesProfileAxes() {
    {
        Process p;
        Plant(p, LayoutNamed("starfield"), Orientation::AxesInRows, true, 0, 0);
        const Result r = Discover(p, p.map, NodesFor("starfield"), CameraFor("starfield"), Orientation::AxesInRows);
        if (!r.found) std::printf("  rest with axes: %s\n", r.why.c_str());
        CHECK(r.found.has_value());
        CHECK(r.found && r.found->orientation == Orientation::AxesInRows && r.found->fromProfile);
    }
    {
        Process p;
        Plant(p, LayoutNamed("starfield"), Orientation::AxesInRows, true, 40, -10);
        const Result r = Discover(p, p.map, NodesFor("starfield"), CameraFor("starfield"), Orientation::AxesInRows);
        CHECK(r.found && r.found->orientation == Orientation::AxesInRows && !r.found->fromProfile);
    }
    {
        Process p;
        Plant(p, LayoutNamed("starfield"), Orientation::AxesInColumns, true, 40, -10);
        const Result r = Discover(p, p.map, NodesFor("starfield"), CameraFor("starfield"), Orientation::AxesInRows);
        CHECK(!r.found);
        CHECK(!r.retry);
        CHECK(r.why.find("not as the profile's axes say") != std::string::npos);
    }
}

// A root turned so it commutes with the camera's local is at rest but not at
// identity: the profile's order is not the case it stands in for, so the
// camera is waited for.
void TestCommutingRootWaits() {
    Process p;
    const Layout& L = LayoutNamed("starfield");
    const Planted planted = Plant(p, L, Orientation::AxesInRows, true, 0, 0);
    // The camera's local turns a third about (1,1,1); a root holding that same
    // turn commutes with it.
    const M3 local = {{0, 0, 1}, {1, 0, 0}, {0, 1, 0}};
    M3 world;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) world[i][j] = local[i][0] * local[0][j] + local[i][1] * local[1][j] + local[i][2] * local[2][j];
    const double rootPos[3] = {100, 200, 300};
    const std::uintptr_t root = p.Ptr(planted.camera + L.cameraRoot);
    PutRotation(p, root + L.world, local, L.storage, Orientation::AxesInRows, rootPos);
    PutRotation(p, planted.niCamera + L.world, world, L.storage, Orientation::AxesInRows, rootPos);
    const Result r = Discover(p, p.map, NodesFor("starfield"), CameraFor("starfield"), Orientation::AxesInRows);
    CHECK(!r.found);
    CHECK(r.retry);
    CHECK(r.why.find("too near its rest pose") != std::string::npos);
}

void TestSeeOrder() {
    M3 yaw, pitch, parent, local, cols, rows;
    RotZ(40, yaw);
    RotX(-10, pitch);
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) parent[i][j] = yaw[i][0] * pitch[0][j] + yaw[i][1] * pitch[1][j] + yaw[i][2] * pitch[2][j];
    RotX(25, local);
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) {
            cols[i][j] = parent[i][0] * local[0][j] + parent[i][1] * local[1][j] + parent[i][2] * local[2][j];
            rows[i][j] = local[i][0] * parent[0][j] + local[i][1] * parent[1][j] + local[i][2] * parent[2][j];
        }
    CHECK(SeeOrder(parent, local, cols) == OrderSeen::Columns);
    CHECK(SeeOrder(parent, local, rows) == OrderSeen::Rows);
    // A world neither order composes shows nothing.
    CHECK(SeeOrder(parent, local, parent) == OrderSeen::CannotTell);
    // A root at identity, or one turned about the local's own axis, commutes.
    const M3 identity = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    CHECK(SeeOrder(identity, local, local) == OrderSeen::CannotTell);
    M3 alsoX;
    RotX(-60, alsoX);
    M3 both;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) both[i][j] = alsoX[i][0] * local[0][j] + alsoX[i][1] * local[1][j] + alsoX[i][2] * local[2][j];
    CHECK(SeeOrder(alsoX, local, both) == OrderSeen::CannotTell);
}

void TestSceneParse() {
    const std::string base = "schema = 1\n[game]\nname = \"T\"\nexe = \"T.exe\"\nengine = \"creation\"\n";
    const std::string scene = base + "[scene]\nunits_per_metre = 70.0\n";
    CHECK(!creation::profile::Parse(base, "test").axes);
    CHECK(!creation::profile::Parse(base, "test").scene);
    const creation::profile::Profile plain = creation::profile::Parse(scene, "test");
    CHECK(!plain.axes);
    CHECK(plain.scene && plain.scene->unitsPerMetre == 70.0);
    CHECK(creation::profile::Parse(scene + "axes = \"rows\"\n", "test").axes == Orientation::AxesInRows);
    CHECK(creation::profile::Parse(scene + "axes = \"columns\"\n", "test").axes == Orientation::AxesInColumns);
    const auto refused = [](const std::string& text, const char* why) {
        try {
            creation::profile::Parse(text, "test");
        } catch (const std::exception& e) {
            CHECK(std::string(e.what()).find(why) != std::string::npos);
            return;
        }
        CHECK(!"parsed");
    };
    refused(scene + "axes = \"diagonal\"\n", "axes must be");
    refused(base + "[scene]\naxes = \"rows\"\n", "needs units_per_metre");
    refused(base + "[scene]\nunits_per_metre = 0.0\n", "needs units_per_metre");
    refused(scene + "name_text = 0x18\n", "name_text");
    refused(scene + "units = 3\n", "units");
}

void TestNoCameraYet() {
    Process p;
    p.AddClass("PlayerCamera", 8);
    p.AddClass("NiCamera", 8);
    const Result r = Discover(p, p.map, NodesFor("skyrim-se"), CameraFor("skyrim-se"));
    CHECK(!r.found);
    CHECK(r.stage == Stage::CameraObject);
    CHECK(r.retry);
}

Transform Make(const M3 colRot, Orientation o, double x, double y, double z) {
    Transform t;
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) t.rot[r][c] = o == Orientation::AxesInColumns ? colRot[r][c] : colRot[c][r];
    t.t[0] = x, t.t[1] = y, t.t[2] = z;
    return t;
}

void TestComposeRoundTrip(Orientation o) {
    M3 a, b;
    RotZ(30, a);
    RotX(20, b);
    const Transform parent = Make(a, o, 10, 20, 30), local = Make(b, o, 1, 2, 3);
    const Transform world = Compose(parent, local, o);
    const Transform back = LocalFor(parent, world, o);
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) CHECK_NEAR(back.rot[r][c], local.rot[r][c], 1e-9);
    for (int k = 0; k < 3; ++k) CHECK_NEAR(back.t[k], local.t[k], 1e-9);
    Transform scaled = parent;
    scaled.scale = 1.5;
    const Transform up = ParentFor(Compose(scaled, local, o), local, o);
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) CHECK_NEAR(up.rot[r][c], scaled.rot[r][c], 1e-9);
    for (int k = 0; k < 3; ++k) CHECK_NEAR(up.t[k], scaled.t[k], 1e-9);
    CHECK_NEAR(up.scale, 1.5, 1e-12);
    // A child one unit along the parent's X lands on the parent's X axis.
    M3 id = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    const Transform w2 = Compose(parent, Make(id, o, 1, 0, 0), o);
    CHECK_NEAR(w2.t[0], 10 + std::cos(30 * 3.14159265358979323846 / 180), 1e-9);
    CHECK_NEAR(w2.t[1], 20 + std::sin(30 * 3.14159265358979323846 / 180), 1e-9);
}

// A camera's world frame from its forward and up, as columns forward, up, right.
Transform CameraFacing(const double f[3], const double u[3], Orientation o) {
    const double r[3] = {f[1] * u[2] - f[2] * u[1], f[2] * u[0] - f[0] * u[2], f[0] * u[1] - f[1] * u[0]};
    M3 m;
    for (int k = 0; k < 3; ++k) m[k][0] = f[k], m[k][1] = u[k], m[k][2] = r[k];
    return Make(m, o, 70, 140, 210);
}

void TestSharedFrame(Orientation o) {
    // Facing world +X, level: the shared frame's rest pose.
    const double east[3] = {1, 0, 0}, north[3] = {0, 1, 0}, up[3] = {0, 0, 1};
    Vec3 eye;
    Rot view;
    ToShared(CameraFacing(east, up, o), o, 70.0, eye, view);
    CHECK_NEAR(view.pitch, 0, 1e-6);
    CHECK_NEAR(view.yaw, 0, 1e-6);
    CHECK_NEAR(view.roll, 0, 1e-6);
    CHECK_NEAR(eye.x, 100, 1e-6);  // 70 units is a metre
    CHECK_NEAR(eye.y, -200, 1e-6);
    CHECK_NEAR(eye.z, 300, 1e-6);

    // Facing north, which is a left turn from east with Z up: negative yaw.
    ToShared(CameraFacing(north, up, o), o, 70.0, eye, view);
    CHECK_NEAR(view.yaw, -90, 1e-6);

    // Looking 30 degrees up.
    const double c = std::cos(30 * 3.14159265358979323846 / 180), s = std::sin(30 * 3.14159265358979323846 / 180);
    const double f[3] = {c, 0, s}, u[3] = {-s, 0, c};
    ToShared(CameraFacing(f, u, o), o, 70.0, eye, view);
    CHECK_NEAR(view.pitch, 30, 1e-6);
    CHECK_NEAR(view.yaw, 0, 1e-6);

    // A turn to the right in the shared frame faces the camera from east
    // towards south: clockwise seen from above.
    Transform w = CameraFacing(east, up, o);
    FromShared({100, -200, 300}, {0, 10, 0}, o, 70.0, w);
    double fw[3], rt[3];
    Axis(w.rot, o, 0, fw);
    Axis(w.rot, o, 2, rt);
    CHECK_NEAR(fw[0], std::cos(10 * 3.14159265358979323846 / 180), 1e-6);
    CHECK_NEAR(fw[1], -std::sin(10 * 3.14159265358979323846 / 180), 1e-6);
    CHECK_NEAR(rt[2], 0, 1e-6);
    CHECK_NEAR(w.t[0], 70, 1e-6);
    CHECK_NEAR(w.t[1], 140, 1e-6);

    // Any frame survives the round trip.
    const double f2[3] = {0.6, 0.64, 0.48};
    const double n = std::sqrt(f2[0] * f2[0] + f2[1] * f2[1] + f2[2] * f2[2]);
    const double fn[3] = {f2[0] / n, f2[1] / n, f2[2] / n};
    double u2[3] = {-fn[0] * fn[2], -fn[1] * fn[2], 1 - fn[2] * fn[2]};
    const double un = std::sqrt(u2[0] * u2[0] + u2[1] * u2[1] + u2[2] * u2[2]);
    for (double& v : u2) v /= un;
    const Transform t0 = CameraFacing(fn, u2, o);
    ToShared(t0, o, 1.0, eye, view);
    Transform t1 = t0;
    FromShared(eye, view, o, 1.0, t1);
    for (int r = 0; r < 3; ++r)
        for (int k = 0; k < 3; ++k) CHECK_NEAR(t1.rot[r][k], t0.rot[r][k], 1e-9);
    for (int k = 0; k < 3; ++k) CHECK_NEAR(t1.t[k], t0.t[k], 1e-9);
}

void TestProjection(Orientation o) {
    const double east[3] = {1, 0, 0}, up[3] = {0, 0, 1};
    const Transform clean = CameraFacing(east, up, o);
    const double right = std::tan(40 * 3.14159265358979323846 / 180), top = right * 9 / 16;
    double x = 9, y = 9;

    // No pose: the aim is the middle of the view.
    CHECK(AimOnView(clean, clean, o, right, top, x, y));
    CHECK_NEAR(x, 0, 1e-12);
    CHECK_NEAR(y, 0, 1e-12);

    // The view turned 20 degrees right: the aim falls left of the middle by
    // tan 20 over the frustum's tangent.
    Transform turned = clean;
    FromShared({100, -200, 300}, {0, 20, 0}, o, 70.0, turned);
    CHECK(AimOnView(clean, turned, o, right, top, x, y));
    CHECK_NEAR(x, -std::tan(20 * 3.14159265358979323846 / 180) / right, 1e-9);
    CHECK_NEAR(y, 0, 1e-9);

    // The view looking 10 degrees up: the aim falls below the middle.
    Transform raised = clean;
    FromShared({100, -200, 300}, {10, 0, 0}, o, 70.0, raised);
    CHECK(AimOnView(clean, raised, o, right, top, x, y));
    CHECK_NEAR(x, 0, 1e-9);
    CHECK_NEAR(y, -std::tan(10 * 3.14159265358979323846 / 180) / top, 1e-9);

    // Behind the tracked view: nothing to show.
    Transform back = clean;
    FromShared({100, -200, 300}, {0, 180, 0}, o, 70.0, back);
    CHECK(!AimOnView(clean, back, o, right, top, x, y));
}

// A worldToCam that gives a point's coordinates in the camera's own frame.
void CameraFrame(const Transform& camera, Orientation o, float m[4][4]) {
    double origin[3];
    RotateInverse(camera.rot, o, camera.t, origin);
    for (int j = 0; j < 3; ++j) {
        const double axis[3] = {j == 0 ? 1.0 : 0.0, j == 1 ? 1.0 : 0.0, j == 2 ? 1.0 : 0.0};
        double local[3];
        RotateInverse(camera.rot, o, axis, local);
        for (int i = 0; i < 3; ++i) m[i][j] = static_cast<float>(local[i]);
    }
    for (int i = 0; i < 3; ++i) m[i][3] = static_cast<float>(-origin[i]);
    m[3][0] = m[3][1] = m[3][2] = 0;
    m[3][3] = 1;
}

void TestRebase(Orientation o) {
    const double east[3] = {1, 0, 0}, up[3] = {0, 0, 1};
    Transform tracked = CameraFacing(east, up, o), clean = tracked;
    FromShared({100, -200, 300}, {12, 35, -8}, o, 70.0, tracked);
    FromShared({90, -180, 310}, {-3, 5, 0}, o, 70.0, clean);
    float built[4][4], rebased[4][4], want[4][4];
    CameraFrame(tracked, o, built);
    RebaseWorldToCam(built, tracked, clean, o, rebased);
    CameraFrame(clean, o, want);
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) CHECK_NEAR(rebased[i][j], want[i][j], 1e-3);

    // The clean camera's own eye and forward are its view axis; the tracked
    // forward from the same eye, or the clean forward from a step aside, are not.
    double f[3], tf[3];
    Axis(clean.rot, o, 0, f);
    Axis(tracked.rot, o, 0, tf);
    const float eye[3] = {static_cast<float>(clean.t[0]), static_cast<float>(clean.t[1]), static_cast<float>(clean.t[2])};
    const float aside[3] = {eye[0] + 1, eye[1], eye[2]};
    const float forward[3] = {static_cast<float>(f[0]), static_cast<float>(f[1]), static_cast<float>(f[2])};
    const float other[3] = {static_cast<float>(tf[0]), static_cast<float>(tf[1]), static_cast<float>(tf[2])};
    CHECK(IsViewAxisRay(eye, forward, clean, o));
    CHECK(!IsViewAxisRay(eye, other, clean, o));
    CHECK(!IsViewAxisRay(aside, forward, clean, o));
}

std::string ReadText(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::ostringstream s;
    s << in.rdbuf();
    return s.str();
}

// A light carried by the head: a 20 degree head yaw turns it 30 at x1.5, about
// the eye, and the eye's lean goes with it 1:1.
void TestCarry(Orientation o) {
    M3 body, nodeRot, turned;
    RotZ(40, body);
    RotX(10, nodeRot);
    M3 nodeWorldRot;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            nodeWorldRot[i][j] = body[i][0] * nodeRot[0][j] + body[i][1] * nodeRot[1][j] + body[i][2] * nodeRot[2][j];
    const Transform clean = Make(body, o, 10, 20, 30);
    M3 yaw20;
    RotZ(20, yaw20);
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) turned[i][j] = yaw20[i][0] * body[0][j] + yaw20[i][1] * body[1][j] + yaw20[i][2] * body[2][j];
    const Transform view = Make(turned, o, 11, 20, 30);
    const Transform node = Make(nodeWorldRot, o, 10, 25, 30);

    const Transform carried = CarriedWorld(node, clean, view, o, 1.5);
    CHECK_NEAR(TurnBetween(node.rot, carried.rot), 30.0, 1e-6);
    CHECK_NEAR(TurnBetween(clean.rot, view.rot), 20.0, 1e-6);
    // 5 units ahead of the eye on world Y, turned 30 degrees about Z and moved with the lean.
    const double a = 30 * 3.14159265358979323846 / 180;
    CHECK_NEAR(carried.t[0], 11 - 5 * std::sin(a), 1e-9);
    CHECK_NEAR(carried.t[1], 20 + 5 * std::cos(a), 1e-9);
    CHECK_NEAR(carried.t[2], 30, 1e-9);
    // With the view clean the node stays where the game put it.
    const Transform still = CarriedWorld(node, clean, clean, o, 1.5);
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) CHECK_NEAR(still.rot[r][c], node.rot[r][c], 1e-9);
    for (int k = 0; k < 3; ++k) CHECK_NEAR(still.t[k], node.t[k], 1e-9);
    // Back through the parent's frame to the local a node stores.
    const Transform parent = Make(body, o, 3, 4, 5);
    const Transform local = LocalFor(parent, carried, o);
    const Transform again = Compose(parent, local, o);
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) CHECK_NEAR(again.rot[r][c], carried.rot[r][c], 1e-9);
}

// A third-person head bone: a 20 degree head yaw turns it 20 about its own
// origin, wherever the camera stands, and a clean view leaves it be.
void TestTurnInPlace(Orientation o) {
    M3 body, yaw20, turned;
    RotZ(40, body);
    RotZ(20, yaw20);
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) turned[i][j] = yaw20[i][0] * body[0][j] + yaw20[i][1] * body[1][j] + yaw20[i][2] * body[2][j];
    const Transform clean = Make(body, o, -300, 20, 30);
    const Transform view = Make(turned, o, -300, 20, 30);
    M3 tilt;
    RotX(10, tilt);
    const Transform node = Make(tilt, o, 10, 25, 150);
    const Transform head = TurnedInPlace(node, clean, view, o);
    CHECK_NEAR(TurnBetween(node.rot, head.rot), 20.0, 1e-6);
    for (int k = 0; k < 3; ++k) CHECK_NEAR(head.t[k], node.t[k], 1e-12);
    // A turn about world Z leaves how far each axis points up as it was.
    for (int axis = 0; axis < 3; ++axis) {
        double before[3], after[3];
        Axis(node.rot, o, axis, before);
        Axis(head.rot, o, axis, after);
        CHECK_NEAR(after[2], before[2], 1e-9);
    }
    const Transform still = TurnedInPlace(node, clean, clean, o);
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) CHECK_NEAR(still.rot[r][c], node.rot[r][c], 1e-12);
}

void TestProfiles() {
    int parsed = 0;
    for (const auto& e : ShippedProfiles(UHT_PROFILES_DIR)) {
        if (e.path().extension() != ".toml") continue;
        try {
            const creation::profile::Profile p = creation::profile::Parse(ReadText(e.path()), e.path().string());
            CHECK(!p.exes.empty());
            CHECK(p.scene.has_value());
            ++parsed;
        } catch (const std::exception& ex) {
            ++g_checks;
            ++g_failures;
            std::printf("FAIL shipped profile: %s\n", ex.what());
        }
    }
    CHECK(parsed >= 1);

    const std::string base = "schema = 1\n[game]\nname = \"X\"\nexe = \"x.exe\"\nengine = \"creation\"\n";
    const auto throws = [&](const std::string& text) {
        try {
            creation::profile::Parse(text, "test");
        } catch (const std::runtime_error&) {
            return true;
        }
        return false;
    };
    CHECK(!throws(base));
    CHECK(throws(base + "[light]\nx = 1\n"));
    CHECK(throws(base + "[frame_rate]\n"));
    CHECK(throws(base + "[frame_rate]\ntimer_clamp = \"iFPSClamp:General\"\nfloor = 1\n"));
    CHECK(creation::profile::Parse(base + "[frame_rate]\ntimer_clamp = \"iFPSClamp:General\"\n", "test").timerClamp == "iFPSClamp:General");
    try {
        creation::profile::Parse(base + "[frame_rate]\ntimer_clamp = \"iFPSClamp:General\"\non_by_default = true\n", "test");
        CHECK(false);
    } catch (const std::runtime_error& e) {
        CHECK(std::string(e.what()).find("has no key 'on_by_default'") != std::string::npos);
    }
    CHECK(throws(base + "[[follow]]\ncomponent = \"camera_state\"\n"));
    CHECK(throws(base + "[[gate]]\nkind = \"while_true\"\npath = \"camera_state\"\n"));
    CHECK(throws("schema = 2\n[game]\nname = \"X\"\nexe = \"x.exe\"\nengine = \"creation\"\n"));
    CHECK(throws("schema = 1\n[game]\nname = \"X\"\nexe = \"x.exe\"\nengine = \"unreal\"\n"));
    CHECK(throws(base + "[[gate]]\nkind = \"class\"\npath = \"pawn\"\nrequire = [\"A\"]\nreason = \"r\"\n"));
    CHECK(throws(base + "[[gate]]\nkind = \"class\"\npath = \"camera_state\"\nreason = \"r\"\n"));
    const creation::profile::Profile p = creation::profile::Parse(
        base + "[gates]\ncursor = false\n[[gate]]\nkind = \"class\"\npath = \"camera_state\"\nforbid = [\"VATSCameraState\"]\nreason = \"VATS\"\n",
        "test");
    CHECK(!p.cursorGate);
    CHECK(p.gates.size() == 1 && p.gates[0].forbid.size() == 1);

    const std::string reticle = R"([reticle]
menu = "HUDMenu"
movie = "HUDMenu"
clip = "A.Crosshair"
)";
    const creation::profile::Profile q = creation::profile::Parse(
        base + R"([pick]
reads = ["fActivatePickLength:Interface"]
)" + reticle + R"(beside = ["A.B"]
)",
        "test");
    CHECK(q.pickReads.size() == 1 && q.pickReads[0] == "fActivatePickLength:Interface");
    CHECK(q.reticle && q.reticle->movie == "HUDMenu" && q.reticle->beside.size() == 1);
    // The message handler's slot is read off the code.
    CHECK(throws(base + reticle + "advance_slot = 4\n"));
    CHECK(throws(base + "[pick]\n"));
    CHECK(throws(base + "[pick]\nreads = []\n"));
    CHECK(throws(base + "[pick]\nreads = [\"\"]\n"));
    CHECK(throws(base + "[[build]]\npick = 0x409FD0\n"));
    // The GFx slots discovery replaced.
    CHECK(throws(base + reticle + "set_variable_slot = 16\n"));
    CHECK(throws(base + reticle + "get_variable_slot = 17\n"));
    CHECK(throws(base + R"([reticle]
menu = "HUDMenu"
)"));
    // The floating quest markers: the game projects them through the drawn view itself.
    CHECK(throws(base + reticle + R"(marker_count = 12
)"));
    CHECK(throws(base + reticle + R"(colour = 1
)"));

    const std::string menu = R"([[menu]]
class = "PipboyMenu"
reason = "the Pip-Boy is up"
)";
    const creation::profile::Profile m = creation::profile::Parse(base + menu + "hold_after_ms = 500\n", "test");
    CHECK(m.menus.size() == 1 && m.menus[0].holdAfterMs == 500);
    CHECK(creation::profile::Parse(base + menu, "test").menus[0].holdAfterMs == 0);
    CHECK(!creation::profile::Parse(base + menu, "test").menus[0].freezes);
    CHECK(creation::profile::Parse(base + menu + "freezes = true\n", "test").menus[0].freezes);
    CHECK(throws(base + menu + "hold_after_ms = 20000\n"));
    CHECK(throws(base + "[[menu]]\nclass = \"PipboyMenu\"\n"));
    // A scope's overlay: stock sights while it is up, which needs an aiming test and holds nothing.
    const std::string scopeMenu = "[[menu]]\nclass = \"ScopeMenu\"\nreason = \"a scope's overlay is up\"\nstock_sights = true\n";
    const std::string gunAds = "[ads]\naiming = \"gun_state\"\n[gun_state]\nread_by = \"FirstPersonState\"\n";
    CHECK(!creation::profile::Parse(base + menu, "test").menus[0].stockSights);
    CHECK(creation::profile::Parse(base + gunAds + scopeMenu, "test").menus[0].stockSights);
    CHECK(throws(base + scopeMenu));
    CHECK(throws(base + gunAds + scopeMenu + "freezes = true\n"));
    CHECK(throws(base + gunAds + scopeMenu + "hold_after_ms = 500\n"));
    // The slots discovery replaced are refused.
    CHECK(throws(base + menu + "opened_slot = 0xB\n"));
    CHECK(throws(base + menu + "closed_slot = 0xC\n"));

    const std::string fire = "[fire]\nauto_aim_reads = [\"fAutoAimMaxDistance\", \"fAutoAimScreenPercentage\"]\n";
    const std::string display = R"([reticle_display]
class = "HUDCrosshair"
clip_class = "HUDCrosshair::FXCrosshairBase"
movie = "HUDMenu"
stage_width = 1280
stage_height = 720
)";
    const creation::profile::Profile f = creation::profile::Parse(base + "[activate]\nreads = [\"A\", \"B\"]\n" + fire + display, "test");
    CHECK(f.activateReads.size() == 2 && f.fire && f.fire->autoAimReads.size() == 2);
    CHECK(f.reticleDisplay && f.reticleDisplay->stageHeight == 720 &&
          f.reticleDisplay->clipClass == "HUDCrosshair::FXCrosshairBase" && f.reticleDisplay->movie == "HUDMenu");
    // The pins discovery replaced are refused, as is a recipe missing a part.
    CHECK(throws(base + "[fire]\nshooter_at = 0x20\nyaw_at = 0x4C\npitch_at = 0x50\n"));
    CHECK(throws(base + "[fire]\n"));
    CHECK(throws(base + display + "clip_at = 0xF8\n"));
    CHECK(throws(base + display + "update_slot = 4\n"));
    CHECK(throws(base + "[reticle_display]\nclass = \"HUDCrosshair\"\nclip_class = \"HUDCrosshair::\"\nmovie = \"HUDMenu\"\nstage_width = 1280\nstage_height = 720\n"));
    CHECK(throws(base + "[reticle_display]\nclass = \"HUDCrosshair\"\nmovie = \"HUDMenu\"\nstage_width = 1280\nstage_height = 720\n"));
    CHECK(throws(base + "[[build]]\ntime_date_stamp = 1\nsize_of_image = 2\nfire = 1\n"));
    CHECK(throws(base + "[[build]]\ntime_date_stamp = 1\nsize_of_image = 2\nscope_init = 1\nscope_apply = 2\n"));

    // The projection and the sky camera found in code, and a follow from a
    // node PlayerCharacter holds, found at run time.
    const std::string projection = "[aim_projection]\nreads = [\"fAutoAimMaxDistance\", \"fAutoAimScreenPercentage\"]\n";
    const std::string sky = "[sky_camera]\nsky_class = \"Sky\"\ncamera_class = \"Camera::Manager\"\n";
    const std::string image = projection + sky;
    const creation::profile::Profile s = creation::profile::Parse(
        base + image + "[[follow]]\ncomponent = \"Camera.p-AttachLight\"\nmultiplier = 1.5\n", "test");
    CHECK(s.projectionReads.size() == 2);
    CHECK(s.skyCamera && s.skyCamera->skyClass == "Sky" && s.skyCamera->cameraClass == "Camera::Manager");
    CHECK(!creation::profile::Parse(base + projection, "test").skyCamera);
    // A laser sight moved onto the weapon as [weapon_pass] draws it, and never without it.
    const std::string weaponPass = "[weapon_pass]\nscene_class = \"CreationRendererPrivate::SceneSetupRenderPass\"\ncamera_class = \"NiCamera\"\n";
    const std::string laser = "[laser_sight]\ncamera_class = \"PlayerCamera\"\n";
    const creation::profile::Profile wl = creation::profile::Parse(base + weaponPass + laser, "test");
    CHECK(wl.weaponPass && wl.laserSight && wl.laserSight->cameraClass == "PlayerCamera");
    CHECK(throws(base + laser));
    const std::string shipAim =
        "[ship_aim]\nreads = [\"fSpaceshipAimAssistReticleTracePushDistance\"]\ncamera_class = \"Camera::Manager\"\n"
        "pilot_text = \"GetPilot\"\n";
    const std::string shipReticle =
        "[ship_reticle]\nmenu = \"SpaceshipHudMenu\"\nmovie_class = \"Scaleform::GFx::MovieImpl\"\n"
        "root_class = \"Scaleform::GFx::AS3::MovieRoot\"\n"
        "clip = \"root1.Menu_mc.Reticle_mc.ShipReticle_mc\"\nscaled_by = [\"root1\", \"root1.Menu_mc\"]\n";
    const creation::profile::Profile sa = creation::profile::Parse(base + image + shipAim + shipReticle, "test");
    CHECK(sa.shipAim && sa.shipAim->aimReads.size() == 1 && sa.shipAim->cameraClass == "Camera::Manager" &&
          sa.shipAim->pilotText == "GetPilot");
    // Without the pilot every ship's shots would be turned by the head.
    CHECK(throws(base + image + "[ship_aim]\nreads = [\"f\"]\ncamera_class = \"Camera::Manager\"\n" + shipReticle));
    // Shots aimed clean need the circle that follows them.
    CHECK(throws(base + image + shipAim));
    CHECK(!s.shipAim);
    CHECK(throws(base + "[ship_aim]\ncamera_class = \"Camera::Manager\"\n"));
    CHECK(throws(base + "[ship_aim]\nreads = [\"f\"]\n"));
    // [ship_aim] needs the projection that puts the clean camera back.
    CHECK(throws(base + shipAim));
    const creation::profile::Profile sr = creation::profile::Parse(base + image + shipAim + shipReticle, "test");
    CHECK(sr.shipReticle && sr.shipReticle->scaledBy.size() == 2 && sr.shipReticle->movieClass == "Scaleform::GFx::MovieImpl" &&
          sr.shipReticle->rootClass == "Scaleform::GFx::AS3::MovieRoot");
    // The menu's and Scaleform's slots are read off the code.
    for (const char* key : {"update_slot = 11\n", "capture_slot = 25\n", "rect_slot = 18\n", "get_slot = 50\n", "set_slot = 49\n"})
        CHECK(throws(base + image + shipAim + shipReticle + key));
    // The circle goes where [ship_aim]'s shots go, and needs every part.
    CHECK(throws(base + image + shipReticle));
    CHECK(throws(base + image + shipAim + "[ship_reticle]\nmenu = \"SpaceshipHudMenu\"\n"));
    // The crosshair on foot: the same Scaleform keys, its clip and the clips beside it, with or without a ship.
    const std::string scaleform =
        "movie_class = \"Scaleform::GFx::MovieImpl\"\nroot_class = \"Scaleform::GFx::AS3::MovieRoot\"\n";
    const std::string hudReticle = "[hud_reticle]\nmenu = \"HUDMenu\"\n" + scaleform +
                                   "clip = \"root1.CenterGroup_mc.ReticleBase_mc\"\nscaled_by = [\"root1\", \"root1.CenterGroup_mc\"]\n"
                                   "beside = [\"root1.CenterGroup_mc.DirectionalHitIndicatorBase_mc\"]\n";
    const creation::profile::Profile hr = creation::profile::Parse(base + image + hudReticle, "test");
    CHECK(hr.hudReticle && hr.hudReticle->menu == "HUDMenu" && hr.hudReticle->beside.size() == 1 && hr.hudReticle->scaledBy.size() == 2 &&
          !hr.shipReticle);
    CHECK(creation::profile::Parse(base + image + shipAim + shipReticle + hudReticle, "test").hudReticle);
    // The crosshair is the free look marker only where it says so, which needs an aiming test; the ship's circle never is.
    CHECK(!hr.hudReticle->marker);
    const std::string ironAds = "[ads]\naiming = \"iron_sights\"\n[iron_sights]\nread_by = \"HUDCrosshairDataModel\"\n";
    const creation::profile::Profile marked = creation::profile::Parse(base + image + ironAds + hudReticle + "marker = true\n", "test");
    CHECK(marked.hudReticle && marked.hudReticle->marker);
    CHECK(throws(base + image + hudReticle + "marker = true\n"));
    CHECK(throws(base + image + ironAds + shipAim + shipReticle + "marker = true\n"));
    // A scope's overlay: its own menu, one Scaleform with the others, and children of the clip kept in place.
    const std::string scope = "[scope_reticle]\nmenu = \"ScopeMenu\"\n" + scaleform +
                              "clip = \"root1.Menu_mc\"\nscaled_by = [\"root1\"]\n";
    const std::string kept = "kept = [\"root1.Menu_mc.HoldBreathButton_mc\", \"root1.Menu_mc.ButtonBackground_mc\"]\n";
    const creation::profile::Profile sc = creation::profile::Parse(base + image + scope + kept, "test");
    CHECK(sc.scopeReticle && sc.scopeReticle->menu == "ScopeMenu" && sc.scopeReticle->kept.size() == 2 && !sc.hudReticle);
    CHECK(creation::profile::Parse(base + image + shipAim + shipReticle + hudReticle + scope + kept, "test").scopeReticle);
    CHECK(creation::profile::Parse(base + image + scope, "test").scopeReticle->kept.empty());
    CHECK(throws(base + image + scope + "kept = [\"root1.Other_mc\"]\n"));
    CHECK(throws(base + image + scope + "kept = [\"root1.Menu_mc\"]\n"));
    CHECK(throws(base + image + scope + "kept = [\"root1.Menu_mcX.A\"]\n"));
    CHECK(throws(base + image + scope + "kept = [\"root1.Menu_mc.A.B\"]\n"));
    CHECK(throws(base + image + scope + "kept = [\"root1.Menu_mc.A\", \"root1.Menu_mc.A\"]\n"));
    CHECK(throws(base + image + scope + "kept = [\"root1.Menu_mc.A\", \"root1.Menu_mc.B\", \"root1.Menu_mc.C\", \"root1.Menu_mc.D\", \"root1.Menu_mc.E\"]\n"));
    CHECK(throws(base + image + hudReticle + "kept = [\"root1.CenterGroup_mc.ReticleBase_mc.A\"]\n"));
    {
        std::string otherClass = scope;
        otherClass.replace(otherClass.find("AS3::MovieRoot"), 14, "AS2::MovieRoot");
        CHECK(throws(base + image + hudReticle + otherClass));
        std::string sameMenu = scope;
        sameMenu.replace(sameMenu.find("ScopeMenu"), 9, "HUDMenu");
        CHECK(throws(base + image + hudReticle + sameMenu));
    }
    // Its own scale chain is needed, one Scaleform with the ship's circle, and no second crosshair mover.
    CHECK(throws(base + image + "[hud_reticle]\nmenu = \"HUDMenu\"\n" + scaleform + "clip = \"root1.R\"\n"));
    CHECK(throws(base + image + "[hud_reticle]\nmenu = \"HUDMenu\"\n" + scaleform +
                 "clip = \"root1.R\"\nscaled_by = [\"root1\"]\nbeside = [\"root1.R\"]\n"));
    {
        std::string other = hudReticle;
        other.replace(other.find("GFx::MovieImpl"), 14, "GFx::MovieView");
        CHECK(throws(base + image + shipAim + shipReticle + other));
    }
    {
        const std::string head = base + image + "[hud_reticle]\nmenu = \"HUDMenu\"\n" + scaleform +
                                 "clip = \"root1.G.R\"\nscaled_by = [\"root1\", \"root1.G\"]\n";
        CHECK(!throws(head + "beside = [\"root1.G.A\", \"root1.G.B\", \"root1.G.C\", \"root1.G.D\"]\n"));
        CHECK(throws(head + "beside = [\"root1.G.A\", \"root1.G.B\", \"root1.G.C\", \"root1.G.D\", \"root1.G.E\"]\n"));
        // The clip's parent beside it would move the clip twice; one clip named twice moves twice.
        CHECK(throws(head + "beside = [\"root1.G\"]\n"));
        CHECK(throws(head + "beside = [\"root1.G.A\", \"root1.G.A\"]\n"));
        // The ship's circle and the crosshair are clips of two menus.
        std::string sameMenu = hudReticle;
        sameMenu.replace(sameMenu.find("HUDMenu"), 7, "SpaceshipHudMenu");
        CHECK(throws(base + image + shipAim + shipReticle + sameMenu));
    }
    // Either other crosshair mover parses alone and is refused beside [hud_reticle].
    CHECK(!throws(base + image + reticle));
    CHECK(throws(base + image + hudReticle + reticle));
    CHECK(!throws(base + image + display));
    CHECK(throws(base + image + hudReticle + display));
    CHECK(s.follows.size() == 1 && s.follows[0].component.nodes.size() == 2 && s.follows[0].component.nodes[0] == "Camera" &&
          s.follows[0].component.nodes[1] == "p-AttachLight");
    // The [[build]] pins discovery replaced are refused, whatever they hold.
    CHECK(throws(base + "[[build]]\ntime_date_stamp = 1\nsize_of_image = 2\nplayer_nodes = { Camera = 0xDF8 }\n"));
    CHECK(throws(base + "[[build]]\nversion = \"1\"\nplayer_nodes = { Camera = 0xDF8 }\n"));
    CHECK(throws(base + image + "[[build]]\ntime_date_stamp = 0x6A1E0BBE\nsize_of_image = 0x08992000\nplayer_nodes = { Camera = 0xDF8 }\n"));
    CHECK(throws(base + projection + "[[build]]\ntime_date_stamp = 1\nsize_of_image = 2\nsky_camera = 2\n"));
    CHECK(throws(base + projection + "[[build]]\ntime_date_stamp = 1\nsize_of_image = 2\nclean_from = 3\n"));
    // A recipe without the projection that puts the clean camera back, or missing a class.
    CHECK(throws(base + sky));
    CHECK(throws(base + projection + "[sky_camera]\nsky_class = \"Sky\"\n"));
    CHECK(throws(base + projection + "[sky_camera]\nsky_class = \"Sky\"\ncamera_class = \"::Manager\"\n"));
    CHECK(throws(base + "[aim_projection]\n"));
    // A follow from one node alone, an empty name, or camera_state.
    CHECK(throws(base + image + "[[follow]]\ncomponent = \"Camera\"\n"));
    CHECK(throws(base + image + "[[follow]]\ncomponent = \"Camera..x\"\n"));
    CHECK(throws(base + "[[gate]]\nkind = \"class\"\npath = \"Camera.x\"\nforbid = [\"A\"]\nreason = \"r\"\n"));
    // The player's spot light follows when [player_light] says how to find it, and not otherwise.
    const std::string lit = "[player_light]\nreads = [\"bPipboyEffectColorOnLight:Pipboy\"]\n";
    const creation::profile::Profile l = creation::profile::Parse(base + lit + "[[follow]]\ncomponent = \"spot_light\"\n", "test");
    CHECK(l.lightReads.size() == 1);
    CHECK(l.follows.size() == 1 && l.follows[0].component.root == "spot_light" && l.follows[0].component.nodes.empty());
    CHECK(throws(base + image + "[[follow]]\ncomponent = \"spot_light\"\n"));
    CHECK(throws(base + image + "player_light = 0xC38\n[[follow]]\ncomponent = \"spot_light\"\n"));
    CHECK(throws(base + image + "[[follow]]\ncomponent = \"camera_state\"\n"));
    CHECK(throws(base + lit + "[[gate]]\nkind = \"class\"\npath = \"spot_light\"\nforbid = [\"A\"]\nreason = \"r\"\n"));
    // The power armor lamp's cone reads as one; what the Pip-Boy light held there does not.
    const auto bitsAsFloat = [](std::uint32_t bits) {
        float f;
        std::memcpy(&f, &bits, sizeof(f));
        return f;
    };
    CHECK(creation::SpotCone(bitsAsFloat(0x3F51B3F3)));
    CHECK(!creation::SpotCone(0.0f) && !creation::SpotCone(bitsAsFloat(0x697)) && !creation::SpotCone(bitsAsFloat(0xC11DD2FB)));
    CHECK(!creation::SpotCone(1.0f) && !creation::SpotCone(std::nanf("")));
    CHECK(creation::LightClass("BSLight") && creation::LightClass("BSShadowSpotLight"));
    CHECK(!creation::LightClass("BSFadeNode") && !creation::LightClass("BS") && !creation::LightClass("NiPointLight"));
    // [head] names the bone, and the player's class and the class its 3D is
    // inherited from together or not at all.
    const creation::profile::Profile h = creation::profile::Parse(base + "[head]\nbone = \"NPC Head [Head]\"\n", "test");
    CHECK(h.head && h.head->bone == "NPC Head [Head]" && h.head->className.empty() && h.head->baseClass.empty());
    const creation::profile::Profile hc = creation::profile::Parse(
        base + "[head]\nbone = \"Head\"\nclass = \"PlayerCharacter\"\nbase_class = \"TESObjectREFR\"\n", "test");
    CHECK(hc.head && hc.head->className == "PlayerCharacter" && hc.head->baseClass == "TESObjectREFR");
    CHECK(throws(base + "[head]\nbone = \"Head\"\nclass = \"PlayerCharacter\"\n"));
    CHECK(throws(base + "[head]\nbone = \"Head\"\nbase_class = \"TESObjectREFR\"\n"));
    CHECK(!creation::profile::Parse(base, "test").head);
    CHECK(throws(base + "[head]\n"));
    CHECK(throws(base + "[head]\nbone = \"\"\n"));
    CHECK(throws(base + "[head]\nbone = \"HEAD\"\nneck = \"NECK\"\n"));
    // [ads] reads the gun state, which [gun_state] says how to find; each wants the other.
    const std::string gun = "[gun_state]\nread_by = \"FirstPersonState\"\n";
    const creation::profile::Profile a = creation::profile::Parse(base + "[ads]\naiming = \"gun_state\"\n" + gun, "test");
    CHECK(a.ads && a.ads->aiming.size() == 1 && a.ads->aiming[0].root == "gun_state" && a.gunState &&
          a.gunState->readBy == "FirstPersonState");
    CHECK(throws(base + "[ads]\naiming = \"gun_state\"\n"));
    CHECK(throws(base + gun));
    CHECK(throws(base + "[ads]\naiming = \"Camera.x\"\n" + gun));
    CHECK(throws(base + "[ads]\naiming = \"gun_state\"\n[gun_state]\n"));
    // Or the iron sights flag, which [iron_sights] says how to find; each wants
    // the other, and one aiming test names one section.
    const std::string iron = "[iron_sights]\nread_by = \"HUDCrosshairDataModel\"\n";
    const creation::profile::Profile is = creation::profile::Parse(base + "[ads]\naiming = \"iron_sights\"\n" + iron, "test");
    CHECK(is.ads && is.ads->aiming.size() == 1 && is.ads->aiming[0].root == "iron_sights" && is.ironSights &&
          is.ironSights->readBy == "HUDCrosshairDataModel" && !is.gunState);
    CHECK(throws(base + "[ads]\naiming = \"iron_sights\"\n"));
    CHECK(throws(base + iron));
    CHECK(throws(base + "[ads]\naiming = \"iron_sights\"\n" + iron + gun));
    CHECK(throws(base + "[ads]\naiming = \"gun_state\"\n" + gun + iron));
    CHECK(throws(base + "[ads]\naiming = [\"gun_state\", \"iron_sights\"]\n" + gun + iron));
    CHECK(throws(base + "[ads]\naiming = \"iron_sights\"\n[iron_sights]\n"));
    // [collision] names the world pick's console text, a layer and the layers a lean stops at.
    const std::string coll = "[collision]\nplace_text = \"PlaceThereFunction: Failed to hit anything\"\nlayer = 39\n";
    const creation::profile::Profile c = creation::profile::Parse(base + coll + "blocking_layers = [1, 13]\nradius_cm = 20\n", "test");
    CHECK(c.collision && c.collision->placeText == "PlaceThereFunction: Failed to hit anything" && c.collision->layer == 39 &&
          (c.collision->blockingLayers == std::vector<std::uint32_t>{1, 13}) && c.collision->shared.enabled &&
          c.collision->shared.radiusCm == 20);
    CHECK(!creation::profile::Parse(base, "test").collision);
    CHECK(throws(base + coll));
    CHECK(throws(base + coll + "blocking_layers = []\n"));
    CHECK(throws(base + coll + "blocking_layers = [1, 200]\n"));
    CHECK(throws(base + "[collision]\nlayer = 39\nblocking_layers = [1]\n"));
    CHECK(throws(base + "[collision]\nplace_text = \"x\"\nblocking_layers = [1]\n"));
    // [first_person_rig] names the classes the skeleton root is found by and wants [ads].
    const std::string fpr = "[first_person_rig]\nclass = \"PlayerCharacter\"\nbase_class = \"TESObjectREFR\"\nstate = \"FirstPersonState\"\n";
    const creation::profile::Profile r = creation::profile::Parse(base + "[ads]\naiming = \"gun_state\"\n" + gun + fpr, "test");
    CHECK(r.firstPersonRig && r.firstPersonRig->className == "PlayerCharacter" && r.firstPersonRig->baseClass == "TESObjectREFR" &&
          r.firstPersonRig->state == "FirstPersonState");
    CHECK(throws(base + fpr));
    CHECK(throws(base + "[ads]\naiming = \"gun_state\"\n" + gun + "[first_person_rig]\nclass = \"PlayerCharacter\"\n"));
    // [hit_marker] moves through [reticle_display]'s scope and wants every key.
    const std::string hudDisplay =
        "[reticle_display]\nclass = \"HUDCrosshair\"\nclip_class = \"HUDCrosshair::FXCrosshairBase\"\n"
        "movie = \"HUDMenu\"\nstage_width = 1280\nstage_height = 720\n";
    const std::string hit = "[hit_marker]\nclass = \"FlashHitIndicator\"\nsink = \"PlayerCharacter\"\n"
                            "event = \"TESHitEvent\"\n";
    const creation::profile::Profile hm = creation::profile::Parse(base + hudDisplay + hit + "impact_at = 0x0\n", "test");
    CHECK(hm.hitMarker && hm.hitMarker->className == "FlashHitIndicator" &&
          hm.hitMarker->sink == "PlayerCharacter" && hm.hitMarker->event == "TESHitEvent" && hm.hitMarker->impactAt == 0);
    CHECK(throws(base + hit + "impact_at = 0x0\n"));
    CHECK(throws(base + hudDisplay + hit));
    CHECK(throws(base + hudDisplay + hit + "impact_at = -8\n"));
    CHECK(throws(base + hudDisplay + hit + "impact_at = 0x0\nupdate_slot = 4\n"));
}

// A PE image laid out as the loader maps it, built from synthetic bytes: the
// headers, then .text, .rdata, .data and .pdata, each 0x1000 bytes.
class SynthImage {
public:
    static constexpr std::uint64_t kBase = 0x140000000;
    static constexpr std::uint32_t kText = 0x1000, kRdata = 0x2000, kData = 0x3000, kPdata = 0x4000, kSize = 0x5000;

    SynthImage() : bytes_(kSize, 0) {
        Put16(0, 0x5A4D);
        Put32(0x3C, kNt);
        Put32(kNt, 0x00004550);
        Put16(kNt + 4, 0x8664);
        Put16(kNt + 6, 4);
        Put32(kNt + 8, 0x12345678);
        Put16(kNt + 0x14, 0xF0);
        Put16(kNt + 0x18, 0x20B);
        Put32(kNt + 0x18 + 0x38, kSize);
        Put32(kNt + 0x18 + 0x6C, 16);  // NumberOfRvaAndSizes
        const char* names[] = {".text", ".rdata", ".data", ".pdata"};
        const std::uint32_t rvas[] = {kText, kRdata, kData, kPdata};
        for (int i = 0; i < 4; ++i) {
            const std::uint32_t sec = kNt + 0x18 + 0xF0 + i * 40;
            std::memcpy(&bytes_[sec], names[i], std::strlen(names[i]));
            Put32(sec + 8, 0x1000);
            Put32(sec + 12, rvas[i]);
        }
        // One unwind info every function shares: version 1, no codes.
        bytes_[kUnwind] = 1;
    }

    // A function's bytes at the next free spot in .text, with its unwind entry.
    std::uint32_t Function(const std::vector<std::uint8_t>& code) {
        const std::uint32_t at = text_;
        std::memcpy(&bytes_[at], code.data(), code.size());
        text_ += static_cast<std::uint32_t>((code.size() + 15) & ~std::size_t{15});
        Put32(pdata_, at);
        Put32(pdata_ + 4, at + static_cast<std::uint32_t>(code.size()));
        Put32(pdata_ + 8, kUnwind);
        pdata_ += 12;
        Put32(kNt + 0x18 + 0x70 + 3 * 8, kPdata);
        Put32(kNt + 0x18 + 0x70 + 3 * 8 + 4, pdata_ - kPdata);
        return at;
    }
    // A second .text after the others, after .pdata.
    void SecondText() {
        const std::uint32_t sec = kNt + 0x18 + 0xF0 + 4 * 40;
        std::memcpy(&bytes_[sec], ".text", 5);
        Put32(sec + 8, 0x100);
        Put32(sec + 12, kPdata + 0xF00);
        Put16(kNt + 6, 5);
    }

    // The RVA the next Function lands at.
    std::uint32_t Next() const { return text_; }

    std::uint32_t String(const std::string& text) {
        const std::uint32_t at = rdata_;
        std::memcpy(&bytes_[at], text.c_str(), text.size() + 1);
        rdata_ += static_cast<std::uint32_t>((text.size() + 16) & ~std::size_t{15});
        return at;
    }
    // A Setting named `name` in .data, as Fallout 4 and Skyrim lay theirs out
    // before the game runs: its vtable, value and name pointer. Without the
    // vtable, a struct that only holds the name.
    std::uint32_t Setting(const std::string& name, bool vtable = true) {
        const std::uint32_t text = String(name);
        const std::uint32_t at = Data();
        if (vtable) Put64(at, kBase + kRdata + 8);
        Put64(at + 0x10, kBase + text);
        return at;
    }
    // RTTI for `cls` as MSVC lays it out: its type descriptor in .data, its
    // complete object locator in .rdata, and the vtable after a pointer to the
    // locator. Returns the vtable.
    std::uint32_t Class(const std::string& cls) {
        const std::string mangled = code::MangledClass(cls);
        const std::uint32_t td = data_;
        std::memcpy(&bytes_[td + 16], mangled.c_str(), mangled.size() + 1);
        data_ += static_cast<std::uint32_t>((16 + mangled.size() + 16) & ~std::size_t{15});
        const std::uint32_t col = rdata_;
        Put32(col, 1);
        Put32(col + 12, td);
        Put32(col + 20, col);
        Put64(col + 0x20, kBase + col);
        rdata_ += 0x40;
        return col + 0x28;
    }
    // A type descriptor in .data named `mangled`.
    std::uint32_t Descriptor(const std::string& mangled) {
        const std::uint32_t td = data_;
        std::memcpy(&bytes_[td + 16], mangled.c_str(), mangled.size() + 1);
        data_ += static_cast<std::uint32_t>((16 + mangled.size() + 16) & ~std::size_t{15});
        return td;
    }
    // A base subobject's locator for the class whose descriptor is `classTd`,
    // at `offset`, its hierarchy listing `baseTd` at `mdisp`, and its vtable
    // after it, slot 1 pointing at `process`. Returns the vtable.
    std::uint32_t Subobject(std::uint32_t classTd, std::uint32_t offset, std::uint32_t baseTd, std::uint32_t mdisp,
                            std::uint32_t process) {
        const std::uint32_t bcd = rdata_, bca = rdata_ + 0x20, chd = rdata_ + 0x30, col = rdata_ + 0x40;
        Put32(bcd, baseTd);
        Put32(bcd + 8, mdisp);
        Put32(bca, bcd);
        Put32(chd + 8, 1);
        Put32(chd + 12, bca);
        Put32(col, 1);
        Put32(col + 4, offset);
        Put32(col + 12, classTd);
        Put32(col + 16, chd);
        Put32(col + 20, col);
        Put64(col + 0x20, kBase + col);
        Put64(col + 0x28, kBase + process);
        Put64(col + 0x30, kBase + process);
        rdata_ += 0x80;
        return col + 0x28;
    }
    // Slot `slot` (0 to 2: Class leaves room for three) of `vtable`, pointing at `fn`.
    void Slot(std::uint32_t vtable, int slot, std::uint32_t fn) { Put64(vtable + slot * 8, kBase + fn); }
    // Room for a setting in .data, filled in by code as the exe starts.
    std::uint32_t Data() {
        const std::uint32_t at = data_;
        data_ += 0x20;
        return at;
    }

    const std::uint8_t* Bytes() const { return bytes_.data(); }

private:
    static constexpr std::uint32_t kNt = 0x80, kUnwind = kRdata;
    void Put16(std::uint32_t at, std::uint16_t v) { std::memcpy(&bytes_[at], &v, 2); }
    void Put32(std::uint32_t at, std::uint32_t v) { std::memcpy(&bytes_[at], &v, 4); }
    void Put64(std::uint32_t at, std::uint64_t v) { std::memcpy(&bytes_[at], &v, 8); }

    std::vector<std::uint8_t> bytes_;
    std::uint32_t text_ = kText, rdata_ = kRdata + 0x10, data_ = kData, pdata_ = kPdata;
};

// Instruction bytes the synthetic functions are written in.
struct Asm {
    std::uint32_t at;  // RVA of the next instruction
    std::vector<std::uint8_t> out;

    Asm& Bytes(std::initializer_list<std::uint8_t> b) {
        out.insert(out.end(), b);
        return *this;
    }
    // A rel32 that ends its instruction, as every one written here does.
    Asm& Rel32(std::uint32_t target) {
        const auto rel = static_cast<std::int32_t>(static_cast<std::int64_t>(target) - (at + out.size() + 4));
        const auto* p = reinterpret_cast<const std::uint8_t*>(&rel);
        out.insert(out.end(), p, p + 4);
        return *this;
    }
    // movss xmm0, [rip + target]
    Asm& LoadFloat(std::uint32_t target) { return Bytes({0xF3, 0x0F, 0x10, 0x05}).Rel32(target); }
    // movss [rip + target], xmm0
    Asm& StoreFloat(std::uint32_t target) { return Bytes({0xF3, 0x0F, 0x11, 0x05}).Rel32(target); }
    // lea rcx, [rip + target]
    Asm& LeaRcx(std::uint32_t target) { return Bytes({0x48, 0x8D, 0x0D}).Rel32(target); }
    // mov rcx, [rip + target]
    Asm& LoadRcx(std::uint32_t target) { return Bytes({0x48, 0x8B, 0x0D}).Rel32(target); }
    // What a constructor does with its class's one instance: lea rax, [rip +
    // vtable]; mov [rcx], rax; mov [rip + global], rcx. With `vtableToo`, it
    // also keeps the vtable in a global of its own: mov [rip + vtableToo], rax.
    Asm& Construct(std::uint32_t vtable, std::uint32_t global, std::uint32_t vtableToo = 0) {
        Bytes({0x48, 0x8D, 0x05}).Rel32(vtable);                    // lea rax, [rip + vtable]
        Bytes({0x48, 0x89, 0x01});                                  // mov [rcx], rax
        if (vtableToo) Bytes({0x48, 0x89, 0x05}).Rel32(vtableToo);  // mov [rip + vtableToo], rax
        return Bytes({0x48, 0x89, 0x0D}).Rel32(global);             // mov [rip + global], rcx
    }
    Asm& Call(std::uint32_t target) { return Bytes({0xE8}).Rel32(target); }  // call target
    Asm& Ret() { return Bytes({0xC3}); }                                     // ret
};

bool Find(const SynthImage& s, const std::function<bool(const code::Image&, const code::Analysis&, code::Fail&)>& step,
          std::string& why) {
    why.clear();
    code::Fail fail(why);
    const code::Image img(s.Bytes(), SynthImage::kSize, SynthImage::kBase);
    const code::Analysis an(img);
    return step(img, an, fail);
}

// Which refusal a profile gets when it breaks one rule or several: the first
// rule broken, in the order Parse reads its sections.
void TestProfileRefusals() {
    const std::string base = "schema = 1\n[game]\nname = \"X\"\nexe = \"x.exe\"\nengine = \"creation\"\n";
    const auto refusal = [&](const std::string& text) -> std::string {
        try {
            creation::profile::Parse(base + text, "test");
        } catch (const std::runtime_error& e) {
            return e.what();
        }
        return "(parsed)";
    };
    const auto refuses = [&](const std::string& text, const char* why) {
        const std::string got = refusal(text);
        const bool ok = got.find(why) != std::string::npos;
        CHECK(ok);
        if (!ok) std::printf("  expected \"%s\", got \"%s\"\n", why, got.c_str());
    };
    const std::string projection = "[aim_projection]\nreads = [\"fA\"]\n";
    const std::string shipAim = "[ship_aim]\nreads = [\"fS\"]\ncamera_class = \"Camera::Manager\"\npilot_text = \"GetPilot\"\n";
    const std::string scaleform = "movie_class = \"Scaleform::GFx::MovieImpl\"\nroot_class = \"Scaleform::GFx::AS3::MovieRoot\"\n";
    const std::string shipReticle = "[ship_reticle]\nmenu = \"SpaceshipHudMenu\"\n" + scaleform +
                                    "clip = \"root1.Menu_mc.Reticle_mc\"\nscaled_by = [\"root1\", \"root1.Menu_mc\"]\n";
    const std::string hudReticle = "[hud_reticle]\nmenu = \"HUDMenu\"\n" + scaleform + "clip = \"root1.Center_mc.Reticle_mc\"\nscaled_by = [\"root1\"]\n";
    const std::string display = "[reticle_display]\nclass = \"HUDCrosshair\"\nclip_class = \"HUDCrosshair::FXCrosshairBase\"\n"
                                "movie = \"HUDMenu\"\nstage_width = 1280\nstage_height = 720\n";
    const std::string hit = "[hit_marker]\nclass = \"FlashHitIndicator\"\nsink = \"PlayerCharacter\"\nevent = \"TESHitEvent\"\nimpact_at = 0\n";

    refuses("[scene]\naxes = \"diagonal\"\n", "[scene] axes must be");
    refuses("[sky_camera]\nsky_class = \"Sky\"\ncamera_class = \"Camera::Manager\"\n", "[sky_camera] needs [aim_projection]");
    refuses(shipAim, "[ship_aim] needs [aim_projection]");
    refuses(projection + shipAim, "[ship_aim] needs [ship_reticle]");
    refuses(shipReticle, "[ship_reticle] keeps the circle");
    refuses(projection + shipAim + "[ship_reticle]\nmenu = \"SpaceshipHudMenu\"\n" + scaleform + "clip = \"root1.R\"\nscaled_by = [\"root1\"]\nbeside = [\"root1.R\"]\n",
            "beside names the clip itself");
    refuses(projection + shipAim + "[ship_reticle]\nmenu = \"SpaceshipHudMenu\"\n" + scaleform + "clip = \"root1.R\"\nscaled_by = [\"root1\"]\nbeside = [\"root1\"]\n",
            "which is in scaled_by");
    refuses(hudReticle + "marker = true\n", "[hud_reticle] marker shows the crosshair");
    {
        std::string sameMenu = hudReticle;
        sameMenu.replace(sameMenu.find("HUDMenu"), 7, "SpaceshipHudMenu");
        refuses(projection + shipAim + shipReticle + sameMenu, "name the same menu");
        std::string otherClass = hudReticle;
        otherClass.replace(otherClass.find("AS3::MovieRoot"), 14, "AS2::MovieRoot");
        refuses(projection + shipAim + shipReticle + otherClass, "[hud_reticle] and [ship_reticle] move clips of one Scaleform");
    }
    const std::string scope = "[scope_reticle]\nmenu = \"ScopeMenu\"\n" + scaleform + "clip = \"root1.Menu_mc\"\nscaled_by = [\"root1\"]\n";
    refuses(scope + "kept = [\"root1.Other_mc\"]\n", "is not a child of root1.Menu_mc");
    {
        std::string sameMenu = scope;
        sameMenu.replace(sameMenu.find("ScopeMenu"), 9, "HUDMenu");
        refuses(hudReticle + sameMenu, "[scope_reticle] names the menu another reticle moves");
        std::string otherClass = scope;
        otherClass.replace(otherClass.find("GFx::MovieImpl"), 14, "GFx::MovieView");
        refuses(hudReticle + otherClass, "[scope_reticle] moves a clip of the same Scaleform");
    }
    refuses("[ship_lock]\ntargeting_text = \"T\"\n", "[ship_lock] matches its cameras");
    refuses("[laser_sight]\ncamera_class = \"PlayerCamera\"\n" + hit, "[laser_sight] moves the beam");
    refuses(hit, "[hit_marker] moves its marker through [reticle_display]");
    refuses(hudReticle + display, "[hud_reticle] moves the crosshair, and [reticle] or [reticle_display]");
    refuses("[[menu]]\nclass = \"PipboyMenu\"\nreason = \"r\"\nhold_after_ms = 20000\n",
            "[[menu]] PipboyMenu hold_after_ms must be from 0 to 10000");
    refuses("[[menu]]\nclass = \"ScopeMenu\"\nreason = \"r\"\nstock_sights = true\n",
            "[[menu]] ScopeMenu stock_sights shapes the pose for the sights, and there is no [ads]");
    refuses("[ads]\naiming = \"gun_state\"\n[gun_state]\nread_by = \"FirstPersonState\"\n[[menu]]\nclass = \"ScopeMenu\"\nreason = \"r\"\n"
            "stock_sights = true\nfreezes = true\n",
            "[[menu]] ScopeMenu stock_sights does not hold the pose, so it takes neither freezes nor hold_after_ms");
    refuses("[collision]\nplace_text = \"P\"\nlayer = 200\nblocking_layers = [1]\n", "[collision] needs layer");
    refuses("[collision]\nplace_text = \"P\"\nlayer = 39\nblocking_layers = [1, 200]\n", "[collision] blocking_layers holds collision layers");
    refuses("[[follow]]\ncomponent = \"spot_light\"\nmultiplier = 1.5\n", "[[follow]] spot_light needs [player_light]");
    refuses("[gun_state]\nread_by = \"FirstPersonState\"\n", "[gun_state] is read only as the [ads] aiming test");
    refuses("[iron_sights]\nread_by = \"HUDCrosshairDataModel\"\n", "[iron_sights] is read only as the [ads] aiming test");
    refuses("[ads]\naiming = \"gun_state\"\n", "[ads] aiming = \"gun_state\" needs [gun_state]");
    refuses("[ads]\naiming = \"iron_sights\"\n", "[ads] aiming = \"iron_sights\" needs [iron_sights]");
    refuses("[first_person_rig]\nclass = \"PlayerCharacter\"\nbase_class = \"TESObjectREFR\"\nstate = \"FirstPersonState\"\n",
            "[first_person_rig] carries the lean");
    refuses("[frame_rate]\n", "[frame_rate] needs timer_clamp");
    refuses("[head]\n", "[head] needs bone");
}

// AsciiIs answers what Ascii(at, 128) == name answers, with no string built.
void TestAsciiIs() {
    Process p;
    const std::uintptr_t at = kHeap + 0x100;
    const auto agrees = [&](const std::string& name) {
        const bool same = AsciiIs(p, at, name) == (p.Ascii(at, 128) == name);
        CHECK(same);
        if (!same) std::printf("  AsciiIs disagrees with Ascii on '%s'\n", name.c_str());
    };
    p.PutText(at, "Camera.p-AttachLight");
    for (const char* n : {"Camera.p-AttachLight", "Camera.p-AttachLigh", "Camera.p-AttachLightX", "", "camera.p-AttachLight"}) agrees(n);
    CHECK(AsciiIs(p, at, "Camera.p-AttachLight"));
    p.PutText(at, "");
    agrees("");
    agrees("A");
    p.PutText(at, "Bad\x01Name");
    agrees("Bad\x01Name");
    agrees("Bad");
    const std::string longName(127, 'n');
    p.PutText(at, longName);
    agrees(longName);
    const std::string tooLong(128, 'n');
    p.PutText(at, tooLong);
    agrees(tooLong);
    agrees("");
    // A name ending on the last readable byte of the heap.
    const std::uintptr_t end = kHeap + kHeapSize - 4;
    p.PutText(end, "Hea");
    CHECK(AsciiIs(p, end, "Hea") && p.Ascii(end, 128) == "Hea");
    CHECK(!AsciiIs(p, end, "Head"));
}

void TestSecondText() {
    SynthImage s;
    Asm ret{s.Next()};
    s.Function(ret.Ret().out);
    s.SecondText();
    const code::Image img(s.Bytes(), SynthImage::kSize, SynthImage::kBase);
    CHECK(img.Text().rva == SynthImage::kText && img.Text().size == 0x1000);
}

void TestSettingReader() {
    SynthImage s;
    const std::uint32_t a = s.Setting("fA:Section"), b = s.Setting("fB:Section");
    // Reads both; reads A alone; writes B and reads A; takes A's address only.
    Asm both{s.Next()};
    both.LoadFloat(a + 8).LoadFloat(b + 8).Ret();
    const std::uint32_t reader = s.Function(both.out);
    Asm one{s.Next()};
    s.Function(one.LoadFloat(a + 8).Ret().out);
    Asm writes{s.Next()};
    s.Function(writes.StoreFloat(b + 8).LoadFloat(a + 8).Ret().out);
    Asm address{s.Next()};
    s.Function(address.LeaRcx(b).LoadFloat(b + 0x10).Ret().out);

    // Starfield's way: a constructor handed the setting in rcx and its name in
    // rdx as the exe starts.
    const std::uint32_t built = s.Data(), name = s.String("fD:Section");
    Asm ctor{s.Next()};
    const std::uint32_t construct = s.Function(ctor.Ret().out);
    Asm init{s.Next()};
    init.Bytes({0x48, 0x8D, 0x15}).Rel32(name);  // lea rdx, [rip+name]
    s.Function(init.LeaRcx(built).Call(construct).Ret().out);
    Asm builtReader{s.Next()};
    const std::uint32_t readsBuilt = s.Function(builtReader.LoadFloat(built + 8).Ret().out);
    // A collection the name is looked up in, handed in rcx beside this name and
    // another, is not the setting.
    const std::uint32_t table = s.Data(), looked = s.String("fF:Section"), other = s.String("fG:Section");
    for (const std::uint32_t text : {looked, other}) {
        Asm lookup{s.Next()};
        lookup.Bytes({0x48, 0x8D, 0x15}).Rel32(text);  // lea rdx, [rip+text]
        s.Function(lookup.LeaRcx(table).Call(construct).Ret().out);
    }
    Asm tableReader{s.Next()};
    s.Function(tableReader.LoadFloat(table + 8).Ret().out);
    // A struct holding a pointer to a setting's name is not that setting.
    const std::uint32_t bare = s.Setting("fE:Section", false);
    Asm bareReader{s.Next()};
    s.Function(bareReader.LoadFloat(bare + 8).Ret().out);

    std::string why;
    std::uint32_t fn = 0;
    CHECK(Find(s, [&](auto& img, auto& an, auto& fail) { return code::SettingReader(img, an, {"fA:Section", "fB:Section"}, fn, fail); }, why));
    CHECK(fn == reader);
    // A alone has three readers, B one: its store and its address are not reads.
    CHECK(!Find(s, [&](auto& img, auto& an, auto& fail) { return code::SettingReader(img, an, {"fA:Section"}, fn, fail); }, why));
    CHECK(why.find("found 3") != std::string::npos);
    CHECK(Find(s, [&](auto& img, auto& an, auto& fail) { return code::SettingReader(img, an, {"fB:Section"}, fn, fail); }, why));
    CHECK(fn == reader);
    CHECK(!Find(s, [&](auto& img, auto& an, auto& fail) { return code::SettingReader(img, an, {"fC:Section"}, fn, fail); }, why));
    CHECK(why.find("fC:Section") != std::string::npos);
    CHECK(Find(s, [&](auto& img, auto& an, auto& fail) { return code::SettingReader(img, an, {"fD:Section"}, fn, fail); }, why));
    CHECK(fn == readsBuilt);
    CHECK(!Find(s, [&](auto& img, auto& an, auto& fail) { return code::SettingReader(img, an, {"fE:Section"}, fn, fail); }, why));
    CHECK(why.find("found 0") != std::string::npos);
    CHECK(!Find(s, [&](auto& img, auto& an, auto& fail) { return code::SettingReader(img, an, {"fF:Section"}, fn, fail); }, why));
    CHECK(why.find("found 0") != std::string::npos);
    // A name that is only the tail of another string is not that setting.
    CHECK(!Find(s, [&](auto& img, auto& an, auto& fail) { return code::SettingReader(img, an, {"A:Section"}, fn, fail); }, why));
}

// Scaleform calls on the movie view the HUD reads from its menu's member at
// +0x10: GetVariable(&value, path) and
// SetVariable(path, &value, 0) through the view's vtable, beside Invokes
// (name, &result, args, count) of the same register shape but a fifth
// argument, and calls of that shape on things that are not the view. One
// GetVariable caller loads the value's type (+8) and masks it, another, on a
// view it did not read from the menu, loads its number (+0x10), and the
// SetVariable caller writes a number's type and the number.
void TestMovieVariables() {
    std::string why;
    code::MovieVariables found;
    enum Extra {
        kNone, kInvoke, kZeroedInvoke, kSecondGet, kNotView, kSpilled, kBeforeRet, kNoNumber, kNoReadNumber, kOtherType, kJumpAfter,
        kPadding, kNoRelease, kTestByte, kOtherRelease, kUnguarded, kWrongWay
    };
    std::uint32_t release = 0;
    const auto run = [&](std::initializer_list<Extra> extras) {
        SynthImage s;
        const std::uint32_t path = s.String("Root.Crosshair._x"), word = s.String("Crosshair");
        Asm r{s.Next()};
        release = s.Function(r.Ret().out);
        Asm o{s.Next()};
        const std::uint32_t other = s.Function(o.Ret().out);
        Asm a{s.Next()};
        const auto view = [&] {
            a.Bytes({0x48, 0x8B, 0x4B, 0x10});  // mov rcx, [rbx+0x10]
            a.Bytes({0x48, 0x8B, 0x01});        // mov rax, [rcx]
        };
        const auto getShape = [&](std::uint32_t text) {
            a.Bytes({0x48, 0x8D, 0x54, 0x24, 0x30});  // lea rdx, [rsp+0x30]
            a.Bytes({0x4C, 0x8D, 0x05}).Rel32(text);  // lea r8, [rip+text]
        };
        const auto setShape = [&] {
            a.Bytes({0x48, 0x8D, 0x15}).Rel32(path);  // lea rdx, [rip+path]
            a.Bytes({0x4C, 0x8D, 0x44, 0x24, 0x30});  // lea r8, [rsp+0x30]
            a.Bytes({0x45, 0x33, 0xC9});              // xor r9d, r9d
        };
        // The value's release, handed its interface, the value and its object,
        // on the value at [rsp+0x30].
        const auto letGo = [&](std::uint32_t fn) {
            a.Bytes({0x4C, 0x8B, 0x44, 0x24, 0x40});  // mov r8, [rsp+0x40]
            a.Bytes({0x48, 0x8D, 0x54, 0x24, 0x30});  // lea rdx, [rsp+0x30]
            a.Bytes({0x48, 0x8B, 0x4C, 0x24, 0x30});  // mov rcx, [rsp+0x30]
            a.Call(fn);
        };
        const auto shifted = [&] {
            a.Bytes({0x8B, 0x44, 0x24, 0x38});  // mov eax, [rsp+0x38]
            a.Bytes({0xC1, 0xE8, 0x06});        // shr eax, 6
            a.Bytes({0xA8, 0x01});              // test al, 1
            a.Bytes({0x74, 0x14});              // je past the release
        };
        const auto has = [&](Extra e) { return std::find(extras.begin(), extras.end(), e) != extras.end(); };
        view();
        getShape(path);
        a.Bytes({0xFF, 0x90, 0x88, 0x00, 0x00, 0x00});  // call [rax+0x88]
        a.Bytes({0x84, 0xC0});                          // test al, al
        a.Bytes({0x8B, 0x44, 0x24, 0x38});              // mov eax, [rsp+0x38]
        a.Bytes({0x24, 0x8F});                          // and al, 0x8F
        if (!has(kNoRelease)) {
            shifted();
            letGo(release);
        }
        a.Bytes({0x48, 0x8B, 0xCF});  // mov rcx, rdi (a view not read from the menu's member)
        a.Bytes({0x48, 0x8B, 0x01});  // mov rax, [rcx]
        getShape(path);
        a.Bytes({0xFF, 0x90, 0x88, 0x00, 0x00, 0x00});  // call [rax+0x88]
        if (!has(kNoNumber) && !has(kNoReadNumber)) a.Bytes({0xF2, 0x0F, 0x10, 0x4C, 0x24, 0x40});  // movsd xmm1, [rsp+0x40]
        view();
        a.Bytes({0xC7, 0x44, 0x24, 0x38, 0x03, 0x00, 0x00, 0x00});                 // mov dword [rsp+0x38], 3
        if (has(kPadding)) a.Bytes({0xC7, 0x44, 0x24, 0x3C, 0x00, 0x00, 0x00, 0x00});  // mov dword [rsp+0x3C], 0
        if (!has(kNoNumber)) a.Bytes({0xF2, 0x0F, 0x11, 0x44, 0x24, 0x40});  // movsd [rsp+0x40], xmm0
        setShape();
        a.Bytes({0xFF, 0x90, 0x80, 0x00, 0x00, 0x00});  // call [rax+0x80]
        // A name with no dot is not a path.
        view();
        getShape(word);
        a.Bytes({0xFF, 0x90, 0x98, 0x00, 0x00, 0x00});  // call [rax+0x98]
        for (const Extra e : extras) {
            switch (e) {
                case kInvoke:
                    view();
                    a.Bytes({0xC7, 0x44, 0x24, 0x20, 0x01, 0x00, 0x00, 0x00});  // mov dword [rsp+0x20], 1
                    setShape();
                    a.Bytes({0xFF, 0x90, 0xB8, 0x00, 0x00, 0x00});  // call [rax+0xB8]
                    break;
                case kZeroedInvoke:
                    view();
                    a.Bytes({0x48, 0x83, 0x64, 0x24, 0x20, 0x00});  // and qword [rsp+0x20], 0
                    setShape();
                    a.Bytes({0xFF, 0x90, 0xB0, 0x00, 0x00, 0x00});  // call [rax+0xB0]
                    break;
                case kSecondGet:
                    view();
                    getShape(path);
                    a.Bytes({0xFF, 0x90, 0x90, 0x00, 0x00, 0x00});  // call [rax+0x90]
                    break;
                case kNotView:
                    a.Bytes({0x48, 0x8B, 0x4B, 0x18});  // mov rcx, [rbx+0x18]
                    a.Bytes({0x48, 0x8B, 0x01});        // mov rax, [rcx]
                    getShape(path);
                    a.Bytes({0xFF, 0x90, 0xA0, 0x00, 0x00, 0x00});  // call [rax+0xA0]
                    break;
                case kSpilled:
                    view();
                    getShape(path);
                    a.Bytes({0xFF, 0x54, 0x24, 0x40});  // call [rsp+0x40]
                    break;
                case kBeforeRet:
                    view();
                    getShape(path);
                    a.Ret();
                    a.Bytes({0xFF, 0x90, 0xA8, 0x00, 0x00, 0x00});  // call [rax+0xA8]
                    break;
                case kOtherType:
                    view();
                    getShape(path);
                    a.Bytes({0xFF, 0x90, 0x88, 0x00, 0x00, 0x00});  // call [rax+0x88]
                    a.Bytes({0x8B, 0x4C, 0x24, 0x30});              // mov ecx, [rsp+0x30]
                    a.Bytes({0x81, 0xE1, 0x8F, 0x00, 0x00, 0x00});  // and ecx, 0x8F
                    break;
                case kJumpAfter:
                    view();
                    getShape(path);
                    a.Bytes({0xFF, 0x90, 0x88, 0x00, 0x00, 0x00});  // call [rax+0x88]
                    a.Bytes({0xEB, 0x06});                          // jmp past the load
                    a.Bytes({0xF2, 0x0F, 0x10, 0x4C, 0x24, 0x48});  // movsd xmm1, [rsp+0x48]
                    break;
                case kTestByte:
                    view();
                    getShape(path);
                    a.Bytes({0xFF, 0x90, 0x88, 0x00, 0x00, 0x00});  // call [rax+0x88]
                    a.Bytes({0xF6, 0x44, 0x24, 0x38, 0x40});        // test byte [rsp+0x38], 0x40
                    a.Bytes({0x74, 0x14});                          // je past the release
                    letGo(release);
                    break;
                case kOtherRelease:
                    view();
                    getShape(path);
                    a.Bytes({0xFF, 0x90, 0x88, 0x00, 0x00, 0x00});  // call [rax+0x88]
                    shifted();
                    letGo(other);
                    break;
                case kWrongWay:
                    // The call is skipped for a managed value, so it is not the release.
                    view();
                    getShape(path);
                    a.Bytes({0xFF, 0x90, 0x88, 0x00, 0x00, 0x00});  // call [rax+0x88]
                    a.Bytes({0x8B, 0x44, 0x24, 0x38});              // mov eax, [rsp+0x38]
                    a.Bytes({0xC1, 0xE8, 0x06});                    // shr eax, 6
                    a.Bytes({0xA8, 0x01});                          // test al, 1
                    a.Bytes({0x75, 0x14});                          // jne past the call
                    letGo(other);
                    break;
                case kUnguarded:
                    // Handed the value, but not under its managed bit.
                    view();
                    getShape(path);
                    a.Bytes({0xFF, 0x90, 0x88, 0x00, 0x00, 0x00});  // call [rax+0x88]
                    a.Bytes({0x84, 0xC0});                          // test al, al
                    a.Bytes({0x74, 0x14});                          // je past the call
                    letGo(other);
                    break;
                case kNone:
                case kNoNumber:
                case kNoReadNumber:
                case kPadding:
                case kNoRelease:
                    break;
            }
        }
        s.Function(a.Ret().out);
        return Find(s, [&](auto& img, auto& an, auto& fail) { return code::FindMovieVariables(img, an, 0x10, found, fail); }, why);
    };
    CHECK(run({}) && found.setSlot == 16 && found.getSlot == 17 && found.typeAt == 8 && found.numberAt == 0x10 &&
          found.release.fn == release && found.release.interfaceAt == 0 && found.release.objectAt == 0x10);
    CHECK(run({kNoRelease, kTestByte, kUnguarded, kWrongWay}) && found.release.fn == release);
    CHECK(!run({kNoRelease}) && why.find("one call, found 0") != std::string::npos);
    CHECK(!run({kOtherRelease}) && why.find("one call, found 2") != std::string::npos);
    CHECK(run({kInvoke, kZeroedInvoke, kNotView, kSpilled, kBeforeRet}) && found.setSlot == 16 && found.getSlot == 17);
    CHECK(!run({kSecondGet}) && why.find("found 1 (0x10) and 2 (0x11, 0x12)") != std::string::npos);
    CHECK(!run({kNoNumber}) && why.find("numbers at 0") != std::string::npos);
    CHECK(run({kNoReadNumber}) && found.typeAt == 8 && found.numberAt == 0x10);
    CHECK(!run({kOtherType}) && why.find("types at 2 offsets") != std::string::npos);
    // What follows a jump is another block, and a zero is no type.
    CHECK(run({kJumpAfter, kPadding}) && found.typeAt == 8 && found.numberAt == 0x10);
}

// Starfield's sky: Sky::CopyCamera(sky, Camera::Manager::Get(manager)).
void TestSkyCamera() {
    std::string why;
    std::uint32_t found = 0;
    // `shapes` callers of copies: 0 the right one, 1 a camera not from the
    // manager, 2 the right one by a tail call, 3 a camera from before a ret, 4
    // the right one through a jump inside the caller, which is not a copy.
    const auto run = [&](std::initializer_list<int> shapes, std::uint32_t& copy) {
        SynthImage s;
        const std::uint32_t skyGlobal = s.Data(), managerGlobal = s.Data();
        const std::uint32_t skyVtable = s.Class("Sky"), managerVtable = s.Class("Camera::Manager");
        Asm a{s.Next()};
        s.Function(a.Construct(skyVtable, skyGlobal, s.Data()).Ret().out);
        Asm b{s.Next()};
        s.Function(b.Construct(managerVtable, managerGlobal).Ret().out);
        Asm get{s.Next()};
        const std::uint32_t camera = s.Function(get.Ret().out);
        copy = 0;
        for (const int shape : shapes) {
            Asm target{s.Next()};
            const std::uint32_t fn = s.Function(target.Ret().out);
            if (shape == 0 && !copy) copy = fn;
            Asm caller{s.Next()};
            caller.LoadRcx(shape == 1 ? skyGlobal : managerGlobal).Call(camera);
            caller.Bytes({0x48, 0x8B, 0xD0});  // mov rdx, rax
            if (shape == 3) {
                // A register set before a ret holds nothing after it.
                caller.Ret();
            }
            caller.LoadRcx(skyGlobal);
            // shape 2 copies by a tail call.
            if (shape == 2) s.Function(caller.Bytes({0xE9}).Rel32(fn).out);  // jmp fn
            else if (shape == 4) {
                // A jump to a label of its own, which calls the copy after.
                const std::uint32_t label = caller.at + static_cast<std::uint32_t>(caller.out.size()) + 5;
                caller.Bytes({0xE9}).Rel32(label);  // jmp label
                s.Function(caller.Call(fn).Ret().out);
            }
            else s.Function(caller.Call(fn).Ret().out);
        }
        return Find(s, [&](auto& img, auto& an, auto& fail) {
            return code::FindSkyCamera(img, an, "Sky", "Camera::Manager", found, fail);
        }, why);
    };
    std::uint32_t copy = 0;
    CHECK(run({0}, copy) && found == copy);
    CHECK(run({1, 0, 1, 3}, copy) && found == copy);
    CHECK(!run({1}, copy) && why.find("found 0") != std::string::npos);
    CHECK(!run({3}, copy) && why.find("found 0") != std::string::npos);
    CHECK(!run({0, 0}, copy) && why.find("found 2") != std::string::npos);
    CHECK(!run({0, 2}, copy) && why.find("found 2") != std::string::npos);
    CHECK(!run({4}, copy) && why.find("found 0") != std::string::npos);
}

// Starfield's ship camera: Convert(context, cell, camera, &parent), the camera
// what a virtual of a Camera::Manager member returned, held over other calls.
void TestCameraConvert() {
    std::string why;
    std::uint32_t found = 0;
    // `shapes` callers: 0 the right one, 1 a camera asked of the singleton
    // itself, 2 a camera from before a ret, 3 the camera in rdx, 4 the right
    // one by a tail call.
    const auto run = [&](std::initializer_list<int> shapes, std::uint32_t& convert) {
        SynthImage s;
        const std::uint32_t managerGlobal = s.Data();
        const std::uint32_t managerVtable = s.Class("Camera::Manager");
        Asm b{s.Next()};
        s.Function(b.Construct(managerVtable, managerGlobal).Ret().out);
        Asm other{s.Next()};
        const std::uint32_t unrelated = s.Function(other.Ret().out);
        convert = 0;
        for (const int shape : shapes) {
            Asm target{s.Next()};
            const std::uint32_t fn = s.Function(target.Ret().out);
            if ((shape == 0 || shape == 4) && !convert) convert = fn;
            Asm caller{s.Next()};
            if (shape == 1) {
                caller.LoadRcx(managerGlobal).Call(unrelated);
            } else {
                caller.Bytes({0x48, 0x8B, 0x05}).Rel32(managerGlobal);  // mov rax, [rip+manager]
                caller.Bytes({0x48, 0x8B, 0x48, 0x20});                 // mov rcx, [rax+0x20]
                caller.Bytes({0x48, 0x8B, 0x01});                       // mov rax, [rcx]
                caller.Bytes({0xFF, 0x50, 0x08});                       // call [rax+8]
            }
            caller.Bytes({0x48, 0x8B, 0xF8});  // mov rdi, rax
            caller.Call(unrelated);            // rdi outlives a call
            if (shape == 2) caller.Ret();
            caller.Bytes(shape == 3 ? std::initializer_list<std::uint8_t>{0x48, 0x8B, 0xD7}    // mov rdx, rdi
                                    : std::initializer_list<std::uint8_t>{0x4C, 0x8B, 0xC7});  // mov r8, rdi
            if (shape == 4) s.Function(caller.Bytes({0xE9}).Rel32(fn).out);  // jmp fn
            else s.Function(caller.Call(fn).Ret().out);
        }
        return Find(s, [&](auto& img, auto& an, auto& fail) { return code::FindCameraConvert(img, an, "Camera::Manager", found, fail); },
                    why);
    };
    std::uint32_t convert = 0;
    CHECK(run({0}, convert) && found == convert);
    CHECK(run({1, 0, 2, 3}, convert) && found == convert);
    CHECK(run({4}, convert) && found == convert);
    CHECK(!run({1}, convert) && why.find("found 0") != std::string::npos);
    CHECK(!run({2}, convert) && why.find("found 0") != std::string::npos);
    CHECK(!run({3}, convert) && why.find("found 0") != std::string::npos);
    CHECK(!run({0, 4}, convert) && why.find("found 2") != std::string::npos);
}

// The ship camera's conversion, against the fleet mod's formulas: a view
// turned 30 degrees about the camera's up from the clean one and leaned 5
// units right, converted by a parent rotation; the clean camera comes back in
// the exterior space as the clean rotation times the parent, with the lean
// carried by it, whatever the exterior camera's own eye.
void TestShipMath() {
    const auto turn = [](double deg, int a, int b, double out[3][3]) {
        const double r = deg * 3.14159265358979323846 / 180.0;
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j) out[i][j] = i == j ? 1 : 0;
        out[a][a] = std::cos(r);
        out[a][b] = std::sin(r);
        out[b][a] = -std::sin(r);
        out[b][b] = std::cos(r);
    };
    creation::Transform clean{}, view{};
    double base[3][3], head[3][3], parent[3][3];
    turn(20, 0, 1, base);
    turn(30, 0, 2, head);
    turn(-50, 1, 2, parent);
    std::memcpy(clean.rot, base, sizeof(base));
    creation::ship::MulRows(head, base, view.rot);  // rows are axes: the head turns them in camera space
    clean.t[0] = 100;
    clean.t[1] = 200;
    clean.t[2] = 300;
    double lean[3] = {0, 0, 5}, leanWorld[3];
    creation::ship::MulRow(lean, view.rot, leanWorld);
    for (int k = 0; k < 3; ++k) view.t[k] = clean.t[k] + leanWorld[k];
    const creation::ship::Converted c = creation::ship::Convert(view, view, clean, parent);
    double expectView[3][3], expectClean[3][3];
    creation::ship::MulRows(view.rot, parent, expectView);
    creation::ship::MulRows(clean.rot, parent, expectClean);
    CHECK(creation::ship::RotationDifference(c.view, expectView) < 1e-20);
    CHECK(creation::ship::RotationDifference(c.clean, expectClean) < 1e-20);
    const double back[3] = {-leanWorld[0], -leanWorld[1], -leanWorld[2]};
    double expectEye[3];
    creation::ship::MulRow(back, parent, expectEye);
    for (int k = 0; k < 3; ++k) CHECK(std::abs(c.eye[k] - expectEye[k]) < 1e-9);
    // The exterior camera stands elsewhere, holding the converted view.
    creation::Transform held{};
    std::memcpy(held.rot, c.view, sizeof(c.view));
    held.t[0] = -7;
    held.t[1] = 8;
    held.t[2] = 9;
    const creation::Transform out = creation::ship::CleanOf(held, c);
    CHECK(creation::ship::RotationDifference(out.rot, expectClean) < 1e-20);
    for (int k = 0; k < 3; ++k) CHECK(std::abs(out.t[k] - (held.t[k] + expectEye[k])) < 1e-9);
    // The camera converted holds the drawn view re-composed under a parent
    // that has turned 2 degrees since: the clean camera comes back turned the
    // same way, still 30 degrees from it about the camera's up.
    {
        double drift[3][3], source[3][3], cleanMoved[3][3];
        turn(2, 0, 1, drift);
        creation::Transform src = view;
        creation::ship::MulRows(view.rot, drift, source);
        std::memcpy(src.rot, source, sizeof(source));
        const creation::ship::Converted d = creation::ship::Convert(src, view, clean, parent);
        creation::ship::MulRows(clean.rot, drift, cleanMoved);
        double expectDrift[3][3];
        creation::ship::MulRows(cleanMoved, parent, expectDrift);
        CHECK(creation::ship::RotationDifference(d.clean, expectDrift) < 1e-20);
        creation::Transform dheld{};
        std::memcpy(dheld.rot, d.view, sizeof(d.view));
        CHECK(creation::ship::RotationDifference(creation::ship::CleanOf(dheld, d).rot, expectDrift) < 1e-20);
    }
    // With no head turn the exterior camera is handed back as it is.
    const creation::ship::Converted same = creation::ship::Convert(clean, clean, clean, parent);
    std::memcpy(held.rot, same.view, sizeof(same.view));
    const creation::Transform kept = creation::ship::CleanOf(held, same);
    CHECK(creation::ship::RotationDifference(kept.rot, held.rot) < 1e-20);
    for (int k = 0; k < 3; ++k) CHECK(kept.t[k] == held.t[k]);
}

// Scaleform's value release: the first call GetVariable (here slot 1) makes,
// handed the value that arrived in rdx.
void TestValueRelease() {
    std::string why;
    std::uint32_t found = 0;
    // 0: mov rax, rdx; mov rcx, rax; call. 1: mov rcx, r8; call. 2: a jmp
    // before the call. 3: mov rcx, rdx; xor ecx, ecx; call. 4: the slot holds
    // no code.
    const auto run = [&](int shape, std::uint32_t& release) {
        SynthImage s;
        const std::uint32_t vtable = s.Class("Scaleform::GFx::AS3::MovieRoot");
        Asm r{s.Next()};
        release = s.Function(r.Ret().out);
        Asm g{s.Next()};
        if (shape == 0) {
            g.Bytes({0x48, 0x8B, 0xC2});  // mov rax, rdx
            g.Bytes({0x48, 0x8B, 0xC8});  // mov rcx, rax
        }
        if (shape == 1) g.Bytes({0x49, 0x8B, 0xC8});  // mov rcx, r8
        if (shape == 2) {
            g.Bytes({0x48, 0x8B, 0xCA});  // mov rcx, rdx
            g.Bytes({0xEB, 0x00});        // jmp +0
        }
        if (shape == 3) {
            g.Bytes({0x48, 0x8B, 0xCA});  // mov rcx, rdx
            g.Bytes({0x31, 0xC9});        // xor ecx, ecx
        }
        const std::uint32_t get = s.Function(g.Call(release).Ret().out);
        s.Slot(vtable, 1, shape == 4 ? vtable : get);
        return Find(s, [&](auto& img, auto& an, auto& fail) {
            return code::FindValueRelease(img, an, "Scaleform::GFx::AS3::MovieRoot", 1, found, fail);
        }, why);
    };
    std::uint32_t release = 0;
    CHECK(run(0, release) && found == release);
    CHECK(!run(1, release) && why.find("something other than its value") != std::string::npos);
    CHECK(!run(2, release) && why.find("before its first jump") != std::string::npos);
    CHECK(!run(3, release) && why.find("something other than its value") != std::string::npos);
    CHECK(!run(4, release) && why.find("not code") != std::string::npos);
}

// The ship's pilot: the first call of the one function using the GetPilot
// text, handed the ship from r8, and the first global it loads.
void TestShipPilot() {
    std::string why;
    code::ShipPilot found;
    // 0: the right shape. 1: the first call is handed something else. 2: two
    // users of the text. 3: the pilot loads no global first.
    const auto run = [&](int shape, std::uint32_t& pilot, std::uint32_t& player) {
        SynthImage s;
        const std::uint32_t text = s.String("GetPilot: %s (%08X)");
        player = s.Data();
        Asm p{s.Next()};
        if (shape != 3) p.Bytes({0x48, 0x8B, 0x1D}).Rel32(player);  // mov rbx, [rip+player]
        p.Bytes({0x48, 0x8B, 0xC3});  // mov rax, rbx
        pilot = s.Function(p.Ret().out);
        for (int k = 0; k < (shape == 2 ? 2 : 1); ++k) {
            Asm c{s.Next()};
            c.Bytes(shape == 1 ? std::initializer_list<std::uint8_t>{0x48, 0x8B, 0xCA}    // mov rcx, rdx
                               : std::initializer_list<std::uint8_t>{0x49, 0x8B, 0xC8});  // mov rcx, r8
            c.Call(pilot);
            c.Bytes({0x48, 0x8D, 0x15}).Rel32(text);  // lea rdx, [rip+text]
            s.Function(c.Ret().out);
        }
        found = {};
        return Find(s, [&](auto& img, auto& an, auto& fail) { return code::FindShipPilot(img, an, "GetPilot: %s (%08X)", found, fail); },
                    why);
    };
    std::uint32_t pilot = 0, player = 0;
    CHECK(run(0, pilot, player) && found.pilot == pilot && found.player == player);
    CHECK(!run(1, pilot, player) && why.find("something other than its ship") != std::string::npos);
    CHECK(!run(2, pilot, player) && why.find("found 2") != std::string::npos);
    CHECK(!run(3, pilot, player) && why.find("loads no global") != std::string::npos);
}

// The ship's target picker: the call of the text's one user that copies the
// forward (+0x80) and eye (+0xB0) of [[global]+0xA8] into its frame and hands
// a context pointing at both copies to a scorer.
void TestTargetPicker() {
    std::string why;
    code::TargetPicker found;
    // 0: the right shape, the context's eye in slot 0 and forward in slot 1.
    // 1: the forward's first float is written over before the call. 2: the
    // context has a gap after the eye, so the forward lies past its end. 3:
    // the eye is copied from another member. 5: its caller keeps no dword of
    // what it hands back. 6: it adds to a global in place.
    std::uint32_t kept = 0, kind = 0, back = 0;
    const auto run = [&](int shape, std::uint32_t& picker, std::uint32_t& scorer, std::uint32_t& global) {
        SynthImage s;
        const std::uint32_t text = s.String("UI_Ship_Targeting_Mode_FocusGeneric");
        global = s.Data();
        kept = s.Data();
        kind = s.Data();
        Asm sc{s.Next()};
        scorer = s.Function(sc.Ret().out);
        Asm p{s.Next()};
        p.Bytes({0x48, 0x81, 0xEC, 0x88, 0x00, 0x00, 0x00});         // sub rsp, 0x88
        p.Bytes({0x48, 0x8B, 0x05}).Rel32(global);                      // mov rax, [rip+global]
        p.Bytes({0x48, 0x8B, 0x88, 0xA8, 0x00, 0x00, 0x00});         // mov rcx, [rax+0xA8]
        p.Bytes({0x48, 0x8B, 0x90, 0xB0, 0x00, 0x00, 0x00});         // mov rdx, [rax+0xB0]
        p.Bytes({0xF3, 0x0F, 0x10, 0x81, 0x80, 0x00, 0x00, 0x00});   // movss xmm0, [rcx+0x80]
        p.Bytes({0xF3, 0x0F, 0x11, 0x44, 0x24, 0x20});               // movss [rsp+0x20], xmm0
        p.Bytes({0xF3, 0x0F, 0x10, 0x81, 0x84, 0x00, 0x00, 0x00});   // movss xmm0, [rcx+0x84]
        p.Bytes({0xF3, 0x0F, 0x11, 0x44, 0x24, 0x24});               // movss [rsp+0x24], xmm0
        p.Bytes({0xF3, 0x0F, 0x10, 0x81, 0x88, 0x00, 0x00, 0x00});   // movss xmm0, [rcx+0x88]
        p.Bytes({0xF3, 0x0F, 0x11, 0x44, 0x24, 0x28});               // movss [rsp+0x28], xmm0
        if (shape == 3) p.Bytes({0x48, 0x8B, 0xCA});                  // mov rcx, rdx: another camera
        p.Bytes({0xF2, 0x0F, 0x10, 0x89, 0xB0, 0x00, 0x00, 0x00});   // movsd xmm1, [rcx+0xB0]
        p.Bytes({0xF2, 0x0F, 0x11, 0x4C, 0x24, 0x30});               // movsd [rsp+0x30], xmm1
        p.Bytes({0x8B, 0x81, 0xB8, 0x00, 0x00, 0x00});               // mov eax, [rcx+0xB8]
        p.Bytes({0x89, 0x44, 0x24, 0x38});                           // mov [rsp+0x38], eax
        p.Bytes({0x48, 0x8D, 0x44, 0x24, 0x30});                     // lea rax, [rsp+0x30]
        p.Bytes({0x48, 0x89, 0x44, 0x24, 0x40});                     // mov [rsp+0x40], rax
        p.Bytes({0x48, 0x8D, 0x44, 0x24, 0x20});                     // lea rax, [rsp+0x20]
        if (shape == 2) p.Bytes({0x48, 0x89, 0x44, 0x24, 0x50});     // mov [rsp+0x50], rax
        else p.Bytes({0x48, 0x89, 0x44, 0x24, 0x48});                // mov [rsp+0x48], rax
        if (shape == 1) p.Bytes({0xF3, 0x0F, 0x11, 0x54, 0x24, 0x20});  // movss [rsp+0x20], xmm2
        p.Bytes({0x48, 0x8D, 0x4C, 0x24, 0x40});                     // lea rcx, [rsp+0x40]
        p.Call(scorer);
        p.Bytes({0x89, 0x05}).Rel32(kind);                             // mov [rip+kind], eax
        if (shape == 6) p.Bytes({0xFF, 0x05}).Rel32(kind);             // inc dword [rip+kind]
        p.Bytes({0x48, 0x81, 0xC4, 0x88, 0x00, 0x00, 0x00});         // add rsp, 0x88
        picker = s.Function(p.Ret().out);
        Asm u{s.Next()};
        u.Bytes({0x48, 0x8D, 0x15}).Rel32(text);                       // lea rdx, [rip+text]
        u.Call(picker);
        back = u.at + static_cast<std::uint32_t>(u.out.size());
        u.Bytes({0x8B, 0x08});                                         // mov ecx, [rax]
        if (shape == 5) u.Bytes({0x89, 0xCA});                         // mov edx, ecx
        else u.Bytes({0x89, 0x0D}).Rel32(kept);                        // mov [rip+kept], ecx
        s.Function(u.Ret().out);
        found = {};
        return Find(s,
                    [&](auto& img, auto& an, auto& fail) {
                        return code::FindTargetPicker(img, an, "UI_Ship_Targeting_Mode_FocusGeneric", 0x80, 0xB0, found, fail);
                    },
                    why);
    };
    std::uint32_t picker = 0, scorer = 0, global = 0;
    CHECK(run(0, picker, scorer, global) && found.pick == picker && found.global == global && found.member == 0xA8 &&
          found.scorers.size() == 1 && found.scorers[0].fn == scorer && found.scorers[0].eyeSlot == 0 && found.scorers[0].forwardSlot == 1);
    CHECK(found.callers.size() == 1 && found.callers[0].ret == back && found.callers[0].global == kept);
    CHECK(found.stores.size() == 1 && found.stores[0].global == kind && found.stores[0].bytes == 4);
    for (const int shape : {1, 2, 3}) {
        const bool ok = run(shape, picker, scorer, global);
        if (ok || why.find("found 0") == std::string::npos) std::printf("  picker shape %d: %s\n", shape, why.c_str());
        CHECK(!ok && why.find("found 0") != std::string::npos);
    }
    CHECK(!run(5, picker, scorer, global) && why.find("does not keep the dword") != std::string::npos);
    CHECK(!run(6, picker, scorer, global) && why.find("in place") != std::string::npos);
}

// The ship's lock angle: hands its ship to the pilot first, then reads the
// forward and eye of what a call on the Camera::Manager singleton returns.
void TestLockAngle() {
    std::string why;
    code::LockAngle found;
    // 0: the right shape. 1: the camera is asked before the pilot. 2: only
    // the forward is read. 3: two such functions.
    const auto run = [&](int shape, std::uint32_t& angle, std::uint32_t& camera, std::uint32_t& back) {
        SynthImage s;
        const std::uint32_t managerGlobal = s.Data();
        const std::uint32_t managerVtable = s.Class("Camera::Manager");
        Asm b{s.Next()};
        s.Function(b.Construct(managerVtable, managerGlobal).Ret().out);
        Asm pl{s.Next()};
        const std::uint32_t pilot = s.Function(pl.Ret().out);
        Asm cam{s.Next()};
        camera = s.Function(cam.Ret().out);
        for (int k = 0; k < (shape == 3 ? 2 : 1); ++k) {
            Asm a{s.Next()};
            if (shape != 1) a.Call(pilot);
            a.LoadRcx(managerGlobal).Call(camera);
            back = a.at + static_cast<std::uint32_t>(a.out.size());
            if (shape == 1) a.Call(pilot);
            a.Bytes({0x48, 0x8B, 0xD8});                                        // mov rbx, rax
            a.Bytes({0xF3, 0x0F, 0x10, 0x83, 0x80, 0x00, 0x00, 0x00});         // movss xmm0, [rbx+0x80]
            if (shape != 2) a.Bytes({0xF2, 0x0F, 0x10, 0x8B, 0xB0, 0x00, 0x00, 0x00});  // movsd xmm1, [rbx+0xB0]
            angle = s.Function(a.Ret().out);
        }
        found = {};
        return Find(s, [&](auto& img, auto& an, auto& fail) { return code::FindLockAngle(img, an, "Camera::Manager", pilot, 0x80, 0xB0, found, fail); },
                    why);
    };
    std::uint32_t angle = 0, camera = 0, back = 0;
    CHECK(run(0, angle, camera, back) && found.angle == angle && found.camera == camera && found.cameraReturn == back);
    // The widest read, [rbx+0xB0], counted as 32 bytes.
    CHECK(found.cameraSpan == 0xD0);
    CHECK(!run(1, angle, camera, back) && why.find("found 0") != std::string::npos);
    CHECK(!run(2, angle, camera, back) && why.find("found 0") != std::string::npos);
    CHECK(!run(3, angle, camera, back) && why.find("found 2") != std::string::npos);
}

// How far the ray builder reads its camera: through copies, lea and the calls
// handed it, kept over calls.
void TestCameraReadSpan() {
    std::string why;
    std::size_t span = 0;
    // 0: reads [rdx+0x90]. 1: mov r10, rdx; a call; reads [r10+0xA0]; hands
    // r10 in rcx to a callee reading [rcx+0x1F0]. 2: lea rax, [rdx+0x100];
    // reads [rax+0x40]. 3: hands it to a call through a pointer.
    const auto run = [&](int shape) {
        SynthImage s;
        Asm leaf{s.Next()};
        leaf.Bytes({0xC5, 0xFA, 0x10, 0x81, 0xF0, 0x01, 0x00, 0x00});  // vmovss xmm0, [rcx+0x1F0]
        const std::uint32_t deep = s.Function(leaf.Ret().out);
        Asm other{s.Next()};
        const std::uint32_t unrelated = s.Function(other.Ret().out);
        Asm a{s.Next()};
        if (shape == 0) a.Bytes({0xC5, 0xFA, 0x10, 0x82, 0x90, 0x00, 0x00, 0x00});  // vmovss xmm0, [rdx+0x90]
        if (shape == 1) {
            a.Bytes({0x4C, 0x8B, 0xD2});                                      // mov r10, rdx
            a.Call(unrelated);
            a.Bytes({0xC4, 0xC1, 0x7A, 0x10, 0x82, 0xA0, 0x00, 0x00, 0x00});  // vmovss xmm0, [r10+0xA0]
            a.Bytes({0x49, 0x8B, 0xCA});                                      // mov rcx, r10
            a.Call(deep);
        }
        if (shape == 2) {
            a.Bytes({0x48, 0x8D, 0x82, 0x00, 0x01, 0x00, 0x00});  // lea rax, [rdx+0x100]
            a.Bytes({0x48, 0x8B, 0x48, 0x40});                    // mov rcx, [rax+0x40]
        }
        if (shape == 3) {
            a.Bytes({0x48, 0x8B, 0xCA});  // mov rcx, rdx
            a.Bytes({0x48, 0x8B, 0x01});  // mov rax, [rcx]
            a.Bytes({0xFF, 0x50, 0x08});  // call [rax+8]
        }
        const std::uint32_t fn = s.Function(a.Ret().out);
        span = 0;
        return Find(s, [&](auto&, auto& an, auto& fail) { return code::CameraReadSpan(an, fn, 2, span, fail); }, why);
    };
    CHECK(run(0) && span == 0xB0);
    CHECK(run(1) && span == 0x210);
    CHECK(run(2) && span == 0x160);
    CHECK(!run(3) && why.find("through a pointer") != std::string::npos);
}

// The history of drawn frames a conversion is paired with, the conversions
// kept for the shots, the parent's rotation check and the circle's offset.
void TestShipHistory() {
    constexpr double kPi = 3.14159265358979323846;
    const auto turn = [](double deg, double out[3][3]) {
        const double r = deg * kPi / 180.0;
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j) out[i][j] = i == j ? 1 : 0;
        out[0][0] = std::cos(r);
        out[0][2] = std::sin(r);
        out[2][0] = -std::sin(r);
        out[2][2] = std::cos(r);
    };
    const auto pair = [&](double clean, double view) {
        creation::ship::Pair p;
        turn(clean, p.clean.rot);
        turn(view, p.view.rot);
        return p;
    };
    double rot[3][3];
    creation::ship::FramePairs<4> pairs;
    turn(10, rot);
    CHECK(!pairs.Nearest(rot).any);
    for (int k = 0; k < 6; ++k) pairs.Add(pair(k, k + 30));
    // The ring keeps the last four, frames 2 to 5: a view of 31 degrees is
    // nearest frame 2's 32, not frame 1's 31.
    turn(31, rot);
    creation::ship::Match m = pairs.Nearest(rot);
    CHECK(m.any && !m.clean && std::abs(m.pair.view.rot[0][2] - std::sin(32 * kPi / 180.0)) < 1e-12);
    turn(35, rot);
    m = pairs.Nearest(rot);
    CHECK(m.any && !m.clean && m.error < 1e-20);
    // A camera holding a frame's clean camera matches it as clean.
    turn(4, rot);
    m = pairs.Nearest(rot);
    CHECK(m.any && m.clean && m.error < 1e-20 && std::abs(m.pair.view.rot[0][2] - std::sin(34 * kPi / 180.0)) < 1e-12);
    pairs.Clear();
    CHECK(!pairs.Nearest(rot).any);

    creation::ship::Conversions<3> kept;
    creation::ship::Kept k, out;
    double error = 0;
    CHECK(!kept.Newest(out) && !kept.Find(rot, 1e-7, out, error) && std::isinf(error));
    for (int i = 0; i < 5; ++i) {
        turn(i * 10, k.c.view);
        k.at = static_cast<std::uint64_t>(i);
        kept.Keep(k);
    }
    // Only the last three are kept; the newest within the bound is found.
    turn(10, rot);
    CHECK(!kept.Find(rot, 1e-7, out, error) && error > 1e-3);
    turn(30, rot);
    CHECK(kept.Find(rot, 1e-7, out, error) && out.at == 3 && error < 1e-20);
    CHECK(kept.Find(rot, 1.0, out, error) && out.at == 4);
    CHECK(kept.Newest(out) && out.at == 4);

    double m3[3][3];
    turn(0, m3);
    CHECK(creation::ship::IsRotation(m3, 1e-3));
    turn(73, m3);
    CHECK(creation::ship::IsRotation(m3, 1e-3));
    m3[1][1] = -1;  // a mirror
    CHECK(!creation::ship::IsRotation(m3, 1e-3));
    turn(73, m3);
    for (auto& row : m3)
        for (double& v : row) v *= 1.01;  // scaled
    CHECK(!creation::ship::IsRotation(m3, 1e-3));
    turn(73, m3);
    m3[0][0] = NAN;
    CHECK(!creation::ship::IsRotation(m3, 1e-3));

    // A 1920 by 1080 frame under scales 2 and 0.5: the aim halfway to the
    // right edge and a quarter of the way down moves the clip 240 right and
    // 270 down in its parent's units; behind the view, two widths right.
    double dx = 0, dy = 0;
    creation::ship::CircleOffset(true, 0.5, -0.25, 1920, 1080, 2, 0.5, 2.0, dx, dy);
    CHECK(std::abs(dx - 240) < 1e-9 && std::abs(dy - 270) < 1e-9);
    creation::ship::CircleOffset(false, 0.5, -0.25, 1920, 1080, 2, 0.5, 2.0, dx, dy);
    CHECK(std::abs(dx - 1920) < 1e-9 && dy == 0);
}

// The lean's ray: bodies off the blocking layers are passed, a wall stops the
// eye its standoff off along the wall's normal, a failed pick is no answer.
void TestLeanWalk() {
    const std::vector<std::uint32_t> blocking{1, 13};
    const auto walk = [&](std::vector<lean::Ray> rays, std::vector<std::pair<float, float>>* casts = nullptr) {
        std::size_t k = 0;
        return lean::Walk(30.0f, 10.0f, blocking, [&](float at, float length) {
            if (casts) casts->push_back({at, length});
            return k < rays.size() ? rays[k++] : lean::Ray{true, false};
        });
    };
    // Range 30 + 10 / 0.1 = 130. Nothing hit: clear.
    auto a = walk({{true, false}});
    CHECK(a.queried && !a.blocked);
    // A wall head on at 0.5 of 130 = 65 units: room 55.
    a = walk({{true, true, 0.5f, -1.0f, 1}});
    CHECK(a.queried && a.blocked && std::abs(a.distance - 55.0f) < 1e-4f);
    // Met at cosine 0.5: 65 - 10 / 0.5 = 45. The layer is the filter's low 7 bits.
    a = walk({{true, true, 0.5f, 0.5f, 0x1234560D}});
    CHECK(a.blocked && std::abs(a.distance - 45.0f) < 1e-4f);
    // Nearer than the standoff: no room, never negative.
    a = walk({{true, true, 0.01f, -1.0f, 1}});
    CHECK(a.blocked && a.distance == 0.0f);
    // An actor (layer 8) at 26 units is passed, the next cast starts a unit
    // past it, and the wall it meets half way along what is left counts from
    // the start.
    std::vector<std::pair<float, float>> casts;
    a = walk({{true, true, 0.2f, -1.0f, 8}, {true, true, 0.5f, -1.0f, 1}}, &casts);
    CHECK(casts.size() == 2 && casts[1].first == 27.0f && std::abs(casts[1].second - 103.0f) < 1e-4f);
    CHECK(a.blocked && std::abs(a.distance - (27.0f + 51.5f - 10.0f)) < 1e-3f);
    // A pick that does not run is no answer, not a clear path.
    a = walk({{true, true, 0.2f, -1.0f, 8}, {false}});
    CHECK(!a.queried);
    // Bodies passed one after another until the passes run out: clear.
    std::vector<lean::Ray> actors(lean::kMaxBodiesPassed, lean::Ray{true, true, 0.01f, -1.0f, 8});
    a = walk(actors);
    CHECK(a.queried && !a.blocked);
}

// The console command placing an object: init(buffer, filter, ...) then
// pick([player + 0xB8], buffer), then the hit point read back and the world
// at buffer + 0xC0 released. The layout comes off the code: the init's stores
// from its arguments, the pick's world cast (rdx the buffer) setting the
// skipped byte, its layer mask of the hit filter, and its hit test (rcx the
// buffer) before the world is read.
void TestCellPick() {
    std::string why;
    code::CellPick found;
    // 0: the right shape. 1: the init sets no hit distance. 2: two users of
    // the text. 3: the world released from +0xB0. 4: the call before the pick
    // is handed another buffer. 5: the init zeroes edx before the filter
    // store. 6: the init reads no origin or direction (fallout-4-headtracking's
    // PickData Construct). 7: the pick masks nothing with 0x7F. 8: the hit
    // test compares nothing with 0. 9: the command reads back neither vector
    // the init zeroes. 10: the world cast sets no byte. 11: the length never
    // reaches a lane of the buffer. 12: the command reads back +0x70, so the
    // normal is +0x60. 13: the world is released with no cmpxchg (its lock prefix
    // is not checked).
    // 14: the release calls through a rip-relative pointer, not the world's
    // vtable. 15: the init stores through a copy of rcx. 16: the init also
    // stores the reciprocal vector at +0xE0 with movdqu, so it reaches +0xF0.
    // 17: movsd xmm1, xmm7 overwrites the length's lane before the store. 18:
    // the init stores the direction and length twice, so two dwords hold it.
    // 19: test al, 1, test ax, 1 and test eax, 1 (A8, 66 A9, A9) in the init,
    // which write nothing and are followed.
    const auto run = [&](int shape, std::uint32_t& init, std::uint32_t& pick, std::uint32_t& player) {
        SynthImage s;
        const char* text = "PlaceThereFunction: Failed to hit anything";
        const std::uint32_t str = s.String(text);
        player = s.Data();
        Asm i{s.Next()};
        if (shape != 6) {
            i.Bytes({0x41, 0x0F, 0x10, 0x00});                                      // movups xmm0, [r8]
            i.Bytes({0x41, 0x0F, 0x10, 0x09});                                      // movups xmm1, [r9]
        }
        i.Bytes({0xF3, 0x0F, 0x10, 0x54, 0x24, 0x28});                              // movss xmm2, [rsp+0x28]
        i.Bytes({0x0F, 0xC6, 0xD2, 0x00});                                          // shufps xmm2, xmm2, 0
        i.Bytes({0x0F, 0x28, 0xD9});                                                // movaps xmm3, xmm1
        i.Bytes({0x0F, 0x15, 0xDA});                                                // unpckhps xmm3, xmm2
        if (shape != 11) i.Bytes({0x0F, 0xC6, 0xCB, 0xC4});                         // shufps xmm1, xmm3, 0xC4: x, y, z, length
        if (shape == 17) i.Bytes({0xF2, 0x0F, 0x11, 0xF9});                         // movsd xmm1, xmm7
        if (shape == 18) i.Bytes({0x0F, 0x29, 0x89, 0xE0, 0x00, 0x00, 0x00});       // movaps [rcx+0xE0], xmm1
        i.Bytes({0x0F, 0x57, 0xED});                                                // xorps xmm5, xmm5
        i.Bytes({0x45, 0x33, 0xD2});                                                // xor r10d, r10d
        i.Bytes({0x0F, 0x29, 0x49, 0x30});                                          // movaps [rcx+0x30], xmm1
        i.Bytes({0x0F, 0x53, 0xE1});                                                // rcpps xmm4, xmm1
        i.Bytes({0x0F, 0x29, 0x61, 0x40});                                          // movaps [rcx+0x40], xmm4
        i.Bytes({0x0F, 0x29, 0x69, 0x60});                                          // movaps [rcx+0x60], xmm5
        i.Bytes({0x0F, 0x29, 0x69, 0x70});                                          // movaps [rcx+0x70], xmm5
        i.Bytes({0x44, 0x89, 0x91, 0xAC, 0x00, 0x00, 0x00});                        // mov [rcx+0xAC], r10d
        i.Bytes({0x4C, 0x89, 0x91, 0xB8, 0x00, 0x00, 0x00});                        // mov [rcx+0xB8], r10
        i.Bytes({0x4C, 0x89, 0x91, 0xC0, 0x00, 0x00, 0x00});                        // mov [rcx+0xC0], r10
        if (shape != 1) i.Bytes({0xC7, 0x81, 0x80, 0x00, 0x00, 0x00, 0xEE, 0xFF, 0x7F, 0x7F});  // mov dword [rcx+0x80], 0x7F7FFFEE
        i.Bytes({0x66, 0xC7, 0x81, 0xDC, 0x00, 0x00, 0x00, 0x01, 0x01});  // mov word [rcx+0xDC], 0x101
        i.Bytes({0x44, 0x88, 0x91, 0xDE, 0x00, 0x00, 0x00});              // mov [rcx+0xDE], r10b
        if (shape == 5) i.Bytes({0x33, 0xD2});                             // xor edx, edx
        if (shape == 15) {
            i.Bytes({0x48, 0x8B, 0xC1});        // mov rax, rcx
            i.Bytes({0x0F, 0x29, 0x68, 0x50});  // movaps [rax+0x50], xmm5
        }
        if (shape == 16) i.Bytes({0xF3, 0x0F, 0x7F, 0xA1, 0xE0, 0x00, 0x00, 0x00});  // movdqu [rcx+0xE0], xmm4
        if (shape == 19) i.Bytes({0xA8, 0x01, 0x66, 0xA9, 0x01, 0x00, 0xA9, 0x01, 0x00, 0x00, 0x00});  // test al, 1; test ax, 1; test eax, 1
        i.Bytes({0x89, 0x51, 0x0C});                                      // mov [rcx+0xC], edx
        init = s.Function(i.Ret().out);
        Asm w{s.Next()};
        w.Bytes({0x48, 0x8B, 0xFA});                                                   // mov rdi, rdx
        if (shape != 10) w.Bytes({0xC6, 0x87, 0xDE, 0x00, 0x00, 0x00, 0x01});         // mov byte [rdi+0xDE], 1
        const std::uint32_t cast = s.Function(w.Ret().out);
        Asm t{s.Next()};
        if (shape != 8) t.Bytes({0x83, 0xB9, 0xBC, 0x00, 0x00, 0x00, 0x00});  // cmp dword [rcx+0xBC], 0
        t.Bytes({0x48, 0x8B, 0x81, 0xC0, 0x00, 0x00, 0x00});                  // mov rax, [rcx+0xC0]
        const std::uint32_t tester = s.Function(t.Ret().out);
        Asm k{s.Next()};
        k.Bytes({0x48, 0x8B, 0xF2});                               // mov rsi, rdx
        k.Bytes({0x48, 0x8B, 0xD6});                               // mov rdx, rsi
        k.Call(cast);
        k.Bytes({0x8B, 0x86, 0xAC, 0x00, 0x00, 0x00});             // mov eax, [rsi+0xAC]
        if (shape != 7) k.Bytes({0x83, 0xE0, 0x7F});               // and eax, 0x7F
        k.Bytes({0x48, 0x8B, 0xCE});                               // mov rcx, rsi
        k.Call(tester);
        pick = s.Function(k.Ret().out);
        for (int n = 0; n < (shape == 2 ? 2 : 1); ++n) {
            Asm c{s.Next()};
            c.Bytes({0x48, 0x8D, 0x4D, static_cast<std::uint8_t>(shape == 4 ? 0xB0 : 0xC0)});  // lea rcx, [rbp-0x40] (shape 4: [rbp-0x50])
            c.Call(init);
            c.Bytes({0x48, 0x8B, 0x05}).Rel32(player);            // mov rax, [rip+player]
            c.Bytes({0x48, 0x8D, 0x55, 0xC0});                    // lea rdx, [rbp-0x40]
            c.Bytes({0x48, 0x8B, 0x88, 0xB8, 0x00, 0x00, 0x00});  // mov rcx, [rax+0xB8]
            c.Call(pick);
            // The pick's result at +0x60 (shape 12: +0x70; shape 9: +0x50).
            if (shape == 9) c.Bytes({0x0F, 0x28, 0x55, 0x10});  // movaps xmm2, [rbp+0x10]
            else c.Bytes({0x0F, 0x28, 0x55, static_cast<std::uint8_t>(shape == 12 ? 0x30 : 0x20)});  // movaps xmm2, [rbp+0x20] (shape 12: [rbp+0x30])
            c.Bytes({0x48, 0x8B, 0x95, static_cast<std::uint8_t>(shape == 3 ? 0x70 : 0x80), 0x00, 0x00, 0x00});  // mov rdx, [rbp+0x80] (shape 3: [rbp+0x70])
            c.Bytes({0x66, 0x83, 0x7A, 0x0A, 0x00});  // cmp word [rdx+0xA], 0
            if (shape != 13) c.Bytes({0xF0, 0x44, 0x0F, 0xB1, 0x42, 0x08});  // lock cmpxchg [rdx+8], r8d
            c.Bytes({0x48, 0x8B, 0x02});  // mov rax, [rdx]
            c.Bytes({0x48, 0x8B, 0xCA});  // mov rcx, rdx
            if (shape == 14) c.Bytes({0xFF, 0x15}).Rel32(player);  // call [rip+player]
            else c.Bytes({0xFF, 0x50, 0x18});                       // call [rax+0x18]
            c.Bytes({0x48, 0x8D, 0x15}).Rel32(str);                            // lea rdx, [rip+text]
            s.Function(c.Ret().out);
        }
        found = {};
        return Find(s, [&](auto& img, auto& an, auto& fail) { return code::FindCellPick(img, an, text, found, fail); }, why);
    };
    std::uint32_t init = 0, pick = 0, player = 0;
    CHECK(run(0, init, pick, player) && found.init == init && found.pick == pick && found.player == player && found.cellAt == 0xB8 &&
          found.worldAt == 0xC0);
    CHECK(found.filterAt == 0xC && found.lengthAt == 0x3C && found.normalAt == 0x70 && found.hitDistanceAt == 0x80 &&
          found.hitFilterAt == 0xAC && found.hitAt == 0xBC && found.budgetAt == 0xDC && found.skippedAt == 0xDE && found.extent == 0xDF);
    CHECK(found.worldLiveAt == 0xA && found.worldCountAt == 8 && found.worldReleaseSlot == 3);
    CHECK(!run(1, init, pick, player) && why.find("0x7F7FFFEE, found 0") != std::string::npos);
    CHECK(!run(2, init, pick, player) && why.find("found 2") != std::string::npos);
    CHECK(!run(3, init, pick, player) && why.find("+0xB0") != std::string::npos);
    CHECK(!run(4, init, pick, player) && why.find("not handed the pick's buffer") != std::string::npos);
    CHECK(!run(5, init, pick, player) && why.find("filter it is handed in edx in one dword, found 0") != std::string::npos);
    CHECK(!run(6, init, pick, player) && why.find("origin and direction") != std::string::npos);
    CHECK(!run(7, init, pick, player) && why.find("with 0x7F after the world cast, found 0") != std::string::npos);
    CHECK(!run(8, init, pick, player) && why.find("test one dword of the buffer before reading the world, found 0") != std::string::npos);
    CHECK(!run(9, init, pick, player) && why.find("read back one of the vectors") != std::string::npos);
    CHECK(!run(10, init, pick, player) && why.find("set to 1 one byte") != std::string::npos);
    CHECK(!run(11, init, pick, player) && why.find("length it is handed fifth in one dword, found 0") != std::string::npos);
    CHECK(run(12, init, pick, player) && found.normalAt == 0x60);
    CHECK(!run(13, init, pick, player) && why.find("cmpxchg of the dword below that word") != std::string::npos);
    CHECK(!run(14, init, pick, player) && why.find("call through its vtable") != std::string::npos);
    CHECK(!run(15, init, pick, player) && why.find("neither onto the stack nor into the buffer") != std::string::npos);
    CHECK(run(16, init, pick, player) && found.extent == 0xF0 && found.lengthAt == 0x3C);
    CHECK(!run(17, init, pick, player) && why.find("length it is handed fifth in one dword, found 0") != std::string::npos);
    CHECK(!run(18, init, pick, player) && why.find("length it is handed fifth in one dword, found 2") != std::string::npos);
    CHECK(run(19, init, pick, player) && found.init == init && found.filterAt == 0xC && found.lengthAt == 0x3C && found.extent == 0xDF);
}

// PlayerCharacter's Get3D: the first-person 3D in one branch, TESObjectREFR's
// own function by a tail jump in the other.
void TestFirstPersonRoot() {
    std::string why;
    std::uint64_t at = 0;
    // 0: the right shape in slot 1. 1: the other branch jumps somewhere else.
    // 2: the member is read off rdx, not the object. 3: a second override in
    // slot 2 hands back +0xB80 the same way. Slot 0 is shared and never read.
    const auto run = [&](int shape) {
        SynthImage s;
        const std::uint32_t ref = s.Class("TESObjectREFR"), pc = s.Class("PlayerCharacter");
        Asm shared{s.Next()};
        shared.Bytes({0x48, 0x8B, 0x81, 0x00, 0x01, 0x00, 0x00});  // mov rax, [rcx+0x100]
        const std::uint32_t f0 = s.Function(shared.Ret().out);
        s.Slot(ref, 0, f0);
        s.Slot(pc, 0, f0);
        for (int slot = 1; slot <= 2; ++slot) {
            Asm b{s.Next()};
            const std::uint32_t own = s.Function(b.Ret().out);
            s.Slot(ref, slot, own);
            Asm o{s.Next()};
            const bool decoy = slot == 2 && shape != 3;
            o.Bytes({0x48, 0x8B, 0xD9});  // mov rbx, rcx
            o.Bytes({0x75, 0x08});        // jne +8, to the jmp
            // mov rax, [rbx or rdx + member]
            o.Bytes({0x48, 0x8B, static_cast<std::uint8_t>(shape == 2 && slot == 1 ? 0x82 : 0x83),
                     static_cast<std::uint8_t>(slot == 1 ? 0x78 : 0x80), 0x0B, 0x00, 0x00});
            o.Bytes({0xC3});  // ret
            o.Bytes({0xE9});  // jmp base
            o.Rel32(decoy || (shape == 1 && slot == 1) ? f0 : own);
            s.Slot(pc, slot, s.Function(o.out));
        }
        at = 0;
        return Find(s, [&](auto& img, auto& an, auto& fail) {
            return code::FindFirstPersonRoot(img, an, "PlayerCharacter", "TESObjectREFR", at, fail);
        }, why);
    };
    CHECK(run(0) && at == 0xB78);
    CHECK(!run(1) && why.find("found 0") != std::string::npos);
    CHECK(!run(2) && why.find("found 0") != std::string::npos);
    CHECK(!run(3) && why.find("found 2") != std::string::npos);
}

void TestLoaded3D() {
    std::string why;
    code::Loaded3D found;
    // TESObjectREFR's own Get3D, which PlayerCharacter's override tail-jumps
    // to. It first hands back a cached answer with rcx overwritten, then on
    // the branch it jumps over that to, loads the loaded data and hands back
    // the 3D in it. 0: so. 1: the loaded data is read off rdx. 2: a second path hands back another chain. 3: the
    // override's other branch jumps somewhere else. 4: the 3D is handed back
    // through a short jump and an epilogue. 5: 70 nops first, past the walk's
    // budget.
    const auto run = [&](int shape) {
        SynthImage s;
        const std::uint32_t ref = s.Class("TESObjectREFR"), pc = s.Class("PlayerCharacter");
        Asm other{s.Next()};
        const std::uint32_t elsewhere = s.Function(other.Ret().out);
        Asm b{s.Next()};
        for (int k = 0; k < 70 && shape == 5; ++k) b.Bytes({0x90});
        b.Bytes({0x48, 0x85, 0xC9});                    // test rcx, rcx
        b.Bytes({0x75, 0x08});                          // jne +8, past the cached answer
        b.Bytes({0xB9, 0x34, 0x02, 0x00, 0x00});        // mov ecx, 0x234
        b.Bytes({0x31, 0xC0});                          // xor eax, eax
        b.Ret();
        if (shape == 2) {
            b.Bytes({0x85, 0xD2});                                  // test edx, edx
            b.Bytes({0x75, 0x0C});                                  // jne +12, past the other chain
            b.Bytes({0x48, 0x8B, 0x81, 0xE0, 0x00, 0x00, 0x00});    // mov rax, [rcx+0xE0]
            b.Bytes({0x48, 0x8B, 0x40, 0x10});                      // mov rax, [rax+0x10]
            b.Ret();
        }
        b.Bytes({0x48, 0x8B, static_cast<std::uint8_t>(shape == 1 ? 0x82 : 0x81), 0xF0, 0x00, 0x00, 0x00});  // mov rax, [rcx or rdx+0xF0]
        b.Bytes({0x48, 0x85, 0xC0});        // test rax, rax
        b.Bytes({0x74, static_cast<std::uint8_t>(shape == 4 ? 0x0D : 0x05)});  // je to the last ret
        b.Bytes({0x48, 0x8B, 0x40, 0x08});                                    // mov rax, [rax+8]
        if (shape == 4) {
            b.Bytes({0xEB, 0x01, 0xCC});        // jmp +1, over an int3
            b.Bytes({0x48, 0x83, 0xC4, 0x28});  // add rsp, 0x28
            b.Bytes({0x5B});                    // pop rbx
        }
        b.Ret().Ret();
        const std::uint32_t own = s.Function(b.out);
        s.Slot(ref, 1, own);
        Asm o{s.Next()};
        o.Bytes({0x48, 0x8B, 0xD9});                                // mov rbx, rcx
        o.Bytes({0x75, 0x08});                                      // jne +8, to the jmp
        o.Bytes({0x48, 0x8B, 0x83, 0x78, 0x0B, 0x00, 0x00});        // mov rax, [rbx+0xB78]
        o.Ret();
        o.Bytes({0xE9}).Rel32(shape == 3 ? elsewhere : own);        // jmp base
        s.Slot(pc, 1, s.Function(o.out));
        Asm shared{s.Next()};
        const std::uint32_t f0 = s.Function(shared.Ret().out);
        s.Slot(ref, 0, f0);
        s.Slot(pc, 0, f0);
        found = {};
        return Find(s, [&](auto& img, auto& an, auto& fail) {
            return code::FindLoaded3D(img, an, "PlayerCharacter", "TESObjectREFR", found, fail);
        }, why);
    };
    CHECK(run(0) && found.loadedAt == 0xF0 && found.data3DAt == 0x08);
    CHECK(!run(1) && why.find("found 0") != std::string::npos);
    CHECK(!run(2) && why.find("found 2") != std::string::npos);
    CHECK(!run(3) && why.find("loaded 3D: expected one PlayerCharacter virtual") != std::string::npos);
    CHECK(run(4) && found.loadedAt == 0xF0 && found.data3DAt == 0x08);
    CHECK(!run(5) && why.find("more than 64 instructions") != std::string::npos);
}

void TestFlatBones() {
    std::string why;
    code::FlatBones found;
    // BSFlattenedBoneTree's walk of its table: the count off the tree, the
    // table loaded off it each pass, sixteen dwords stored into each entry
    // and the index stepped by the stride.
    // 0: so, in slot 0. 1: fifteen stores. 2: a stride no larger than the
    // world. 3: the walk again in slot 1. 4: slot 0 calls the walk. 5:
    // sixteen more stored just before them, one run of 32.
    const auto walk = [](Asm& a, int stores, std::uint8_t stride, bool before = false) {
        a.Bytes({0x8B, 0x81, 0x40, 0x01, 0x00, 0x00});        // mov eax, [rcx+0x140]
        a.Bytes({0x4C, 0x8B, 0xC9});                          // mov r9, rcx
        a.Bytes({0x4D, 0x8B, 0x81, 0x48, 0x01, 0x00, 0x00});  // mov r8, [r9+0x148]
        for (int k = 0; k < 16 && before; ++k)
            a.Bytes({0xF3, 0x41, 0x0F, 0x11, 0x44, 0x10, static_cast<std::uint8_t>(4 * k)});  // movss [r8+rdx+4k], xmm0
        for (int k = 0; k < stores; ++k)
            a.Bytes({0xF3, 0x41, 0x0F, 0x11, 0x44, 0x10, static_cast<std::uint8_t>(0x40 + 4 * k)});  // movss [r8+rdx+0x40+4k], xmm0
        a.Bytes({0x48, 0x81, 0xC2, stride, 0x00, 0x00, 0x00});  // add rdx, stride
        a.Ret();
    };
    const auto run = [&](int shape) {
        SynthImage s;
        const std::uint32_t tree = s.Class("BSFlattenedBoneTree");
        Asm a{s.Next()};
        walk(a, shape == 1 ? 15 : 16, shape == 2 ? 0x40 : 0xA0, shape == 5);
        const std::uint32_t fn = s.Function(a.out);
        if (shape == 4) {
            Asm caller{s.Next()};
            s.Slot(tree, 0, s.Function(caller.Call(fn).Ret().out));
        } else {
            s.Slot(tree, 0, fn);
        }
        if (shape == 3) {
            Asm again{s.Next()};
            walk(again, 16, 0xA0);
            s.Slot(tree, 1, s.Function(again.out));
        }
        found = {};
        return Find(s, [&](auto& img, auto& an, auto& fail) { return code::FindFlatBones(img, an, "BSFlattenedBoneTree", found, fail); },
                    why);
    };
    const auto right = [&] { return found.countAt == 0x140 && found.tableAt == 0x148 && found.stride == 0xA0 && found.worldAt == 0x40; };
    CHECK(run(0) && right());
    CHECK(!run(1) && why.find("found 0") != std::string::npos);
    CHECK(!run(2) && why.find("found 0") != std::string::npos);
    CHECK(!run(3) && why.find("found 2") != std::string::npos);
    CHECK(run(4) && right());
    CHECK(!run(5) && why.find("found 0") != std::string::npos);
}

// FindSpotLight: the light reader calls a builder that calls the light
// adder, which hands the light in rsi to the type setter with a constant 6 and
// stores the next call's float at +0xA4. 0: so. 1: a load between that call
// and the store. 2: the adder one call further down. 3: a second adder handing
// the setter 7 and storing at +0xA8. 4: the type in edx not a constant.
void TestSpotLight() {
    std::string why;
    code::SpotLight spot;
    const auto run = [&](int shape) {
        SynthImage s;
        const std::uint32_t a = s.Setting("bA:Light"), b = s.Setting("fB:Light");
        Asm set{s.Next()};
        set.Bytes({0x39, 0x91, 0x80, 0x01, 0x00, 0x00});  // cmp [rcx+0x180], edx
        set.Bytes({0x74, 0x06});                          // je +6
        set.Bytes({0x89, 0x91, 0x80, 0x01, 0x00, 0x00});  // mov [rcx+0x180], edx
        const std::uint32_t setter = s.Function(set.Ret().out);
        Asm c{s.Next()};
        const std::uint32_t cosine = s.Function(c.Ret().out);
        const auto adder = [&](std::uint8_t type, std::uint8_t cone) {
            Asm d{s.Next()};
            d.Bytes({0x48, 0x8B, 0xF1});  // mov rsi, rcx
            if (shape == 4) d.Bytes({0x8B, 0x56, 0x50});  // mov edx, [rsi+0x50]
            else d.Bytes({0xBA, type, 0x00, 0x00, 0x00});  // mov edx, type
            d.Bytes({0x48, 0x8B, 0xCE});  // mov rcx, rsi
            d.Call(setter).Call(cosine);
            if (shape == 1) d.Bytes({0x8B, 0x46, 0x50});  // mov eax, [rsi+0x50]
            d.Bytes({0xF3, 0x0F, 0x11, 0x86, cone, 0x00, 0x00, 0x00});  // movss [rsi+cone], xmm0
            return s.Function(d.Ret().out);
        };
        std::uint32_t add = adder(6, 0xA4);
        if (shape == 2) {
            Asm hop{s.Next()};
            add = s.Function(hop.Call(add).Ret().out);
        }
        const std::uint32_t other = shape == 3 ? adder(7, 0xA8) : 0;
        Asm build{s.Next()};
        build.Call(add);
        if (other) build.Call(other);
        const std::uint32_t builder = s.Function(build.Ret().out);
        Asm reader{s.Next()};
        s.Function(reader.LoadFloat(a + 8).LoadFloat(b + 8).Call(builder).Ret().out);
        spot = {};
        return Find(s, [&](auto& img, auto& an, auto& fail) { return code::FindSpotLight(img, an, {"bA:Light", "fB:Light"}, spot, fail); },
                    why);
    };
    CHECK(run(0) && spot.typeAt == 0x180 && spot.spotType == 6 && spot.coneAt == 0xA4);
    CHECK(!run(1) && why.find("found 0") != std::string::npos);
    CHECK(!run(2) && why.find("found 0") != std::string::npos);
    CHECK(!run(3) && why.find("found 2") != std::string::npos);
    CHECK(!run(4) && why.find("found 0") != std::string::npos);
}

// FindChildList: NiNode's own virtual looping over its children (+0x128,
// u16 count +0x132, 8 bytes a child), beside a loop over the extra data list
// (+0x20, count +0x28) that NiAVObject's virtual makes too. 0: so. 1: NiNode
// overrides that virtual with a copy of the extra data loop. 2: the children
// read at an index other than the one compared with the count.
void TestChildList() {
    std::string why;
    code::ChildList found;
    const auto run = [&](int shape) {
        SynthImage s;
        const std::uint32_t avo = s.Class("NiAVObject"), node = s.Class("NiNode");
        const auto loop = [&](std::uint16_t count, std::uint16_t array, std::uint8_t sib) {
            Asm a{s.Next()};
            a.Bytes({0x48, 0x8B, 0xF9, 0x33, 0xDB});  // mov rdi, rcx; xor ebx, ebx
            a.Bytes({0x66, 0x3B, 0x9F, static_cast<std::uint8_t>(count), static_cast<std::uint8_t>(count >> 8), 0x00, 0x00});  // cmp bx, word [rdi+count]
            a.Bytes({0x48, 0x8B, 0x87, static_cast<std::uint8_t>(array), static_cast<std::uint8_t>(array >> 8), 0x00, 0x00});  // mov rax, [rdi+array]
            a.Bytes({0x48, 0x8B, 0x0C, sib});  // mov rcx, [rax+index*8]
            return s.Function(a.Ret().out);
        };
        const std::uint32_t extra = loop(0x28, 0x20, 0xD8);
        s.Slot(avo, 0, extra);
        s.Slot(avo, 1, extra);
        s.Slot(node, 0, shape == 1 ? loop(0x28, 0x20, 0xD8) : extra);
        s.Slot(node, 1, loop(0x132, 0x128, shape == 2 ? 0xF0 : 0xD8));
        found = {};
        return Find(s, [&](auto& img, auto& an, auto& fail) { return code::FindChildList(img, an, "NiNode", "NiAVObject", found, fail); },
                    why);
    };
    CHECK(run(0) && found.childrenAt == 0x128 && found.countAt == 0x132 && found.stride == 8);
    CHECK(!run(1) && why.find("found 2") != std::string::npos);
    CHECK(!run(2) && why.find("found 0") != std::string::npos);
}

void TestTransform() {
    std::string why;
    code::TransformShape found;
    // NiAVObject's virtual calls the multiply. 0: Skyrim's floats of three.
    // 1: Fallout 4's rows of four, the top lane spread by shufps. 2:
    // Starfield's, by vshufps. 3: a row of four with its first row unread.
    // 4: Skyrim's and Fallout 4's both called. 5: Skyrim's with r8 written
    // first. 6: Skyrim's, only not called by the virtual. Each call is handed
    // the parent's world (rcx = [this+0x30], add rcx, 0x7C) and its own local
    // at +0x48. 7: Starfield's (rax = [this+0x38],
    // lea rcx, [rax+0x80], local +0x40). 8: Starfield's sub rcx, -0x80. 9:
    // a second call with a local at +0x50. 10: rcx the node's own world. 11:
    // Fallout 4's, the call in a block a je jumps to over an epilogue that
    // pops rbx (rcx = [this+0x28], add rcx, 0x70, local +0x30).
    const auto run = [&](int shape) {
        SynthImage s;
        const std::uint32_t avo = s.Class("NiAVObject");
        const auto floats = [&](bool clobbered) {
            Asm a{s.Next()};
            if (clobbered) a.Bytes({0x4C, 0x8B, 0xC0});  // mov r8, rax
            a.Bytes({0xF3, 0x41, 0x0F, 0x10, 0x40, 0x30});  // movss xmm0, [r8+0x30]
            a.Bytes({0xF3, 0x0F, 0x59, 0x41, 0x30});        // mulss xmm0, [rcx+0x30]
            a.Bytes({0xF3, 0x0F, 0x11, 0x42, 0x30});        // movss [rdx+0x30], xmm0
            return s.Function(a.Ret().out);
        };
        const auto rows = [&](bool first) {
            Asm a{s.Next()};
            if (first) a.Bytes({0x44, 0x0F, 0x28, 0x01});  // movaps xmm8, [rcx]
            a.Bytes({0x0F, 0x28, 0x71, 0x10});              // movaps xmm6, [rcx+0x10]
            a.Bytes({0x44, 0x0F, 0x28, 0x49, 0x20});        // movaps xmm9, [rcx+0x20]
            a.Bytes({0x44, 0x0F, 0x28, 0x51, 0x30});        // movaps xmm10, [rcx+0x30]
            a.Bytes({0x41, 0x0F, 0x28, 0xCA});              // movaps xmm1, xmm10
            a.Bytes({0x41, 0x0F, 0xC6, 0xCA, 0xFF});        // shufps xmm1, xmm10, 0xFF
            return s.Function(a.Ret().out);
        };
        const auto vexRows = [&] {
            Asm a{s.Next()};
            a.Bytes({0xC5, 0x78, 0x10, 0x51, 0x30});        // vmovups xmm10, [rcx+0x30]
            a.Bytes({0xC5, 0x78, 0x10, 0x59, 0x10});        // vmovups xmm11, [rcx+0x10]
            a.Bytes({0xC5, 0x78, 0x10, 0x21});              // vmovups xmm12, [rcx]
            a.Bytes({0xC5, 0x78, 0x10, 0x69, 0x20});        // vmovups xmm13, [rcx+0x20]
            a.Bytes({0xC4, 0xC1, 0x28, 0xC6, 0xD2, 0xFF});  // vshufps xmm2, xmm10, xmm10, 0xFF
            return s.Function(a.Ret().out);
        };
        std::vector<std::uint32_t> called;
        if (shape == 0 || shape == 4) called.push_back(floats(false));
        if (shape == 1 || shape == 4) called.push_back(rows(true));
        if (shape == 2) called.push_back(vexRows());
        if (shape == 3) called.push_back(rows(false));
        if (shape == 5) called.push_back(floats(true));
        if (shape == 6) floats(false);
        if (shape >= 7) called.push_back(rows(true));
        Asm v{s.Next()};
        v.Bytes({0x48, 0x8B, 0xD9});  // mov rbx, rcx
        for (const std::uint32_t fn : called) {
            if (shape == 7) {
                v.Bytes({0x48, 0x8B, 0x43, 0x38});                    // mov rax, [rbx+0x38]
                v.Bytes({0x48, 0x8D, 0x88, 0x80, 0x00, 0x00, 0x00});  // lea rcx, [rax+0x80]
                v.Bytes({0x4C, 0x8D, 0x43, 0x40});                    // lea r8, [rbx+0x40]
            } else if (shape == 8) {
                v.Bytes({0x48, 0x8B, 0x4B, 0x38});  // mov rcx, [rbx+0x38]
                v.Bytes({0x48, 0x83, 0xE9, 0x80});  // sub rcx, -0x80
                v.Bytes({0x4C, 0x8D, 0x43, 0x40});  // lea r8, [rbx+0x40]
            } else if (shape == 11) {
                v.Bytes({0x48, 0x8B, 0x4B, 0x28});  // mov rcx, [rbx+0x28]
                v.Bytes({0x48, 0x85, 0xC9});        // test rcx, rcx
                v.Bytes({0x74, 0x02});              // je over the epilogue
                v.Bytes({0x5B, 0xC3});              // pop rbx; ret
                v.Bytes({0x4C, 0x8D, 0x43, 0x30});  // lea r8, [rbx+0x30]
                v.Bytes({0x48, 0x83, 0xC1, 0x70});  // add rcx, 0x70
            } else if (shape == 10) {
                v.Bytes({0x48, 0x8D, 0x4B, 0x7C});  // lea rcx, [rbx+0x7C]
                v.Bytes({0x4C, 0x8D, 0x43, 0x48});  // lea r8, [rbx+0x48]
            } else {
                v.Bytes({0x48, 0x8B, 0x4B, 0x30});  // mov rcx, [rbx+0x30]
                v.Bytes({0x48, 0x83, 0xC1, 0x7C});  // add rcx, 0x7C
                v.Bytes({0x4C, 0x8D, 0x43, 0x48});  // lea r8, [rbx+0x48]
            }
            v.Call(fn);
            if (shape == 9) {
                v.Bytes({0x48, 0x8B, 0x4B, 0x30});  // mov rcx, [rbx+0x30]
                v.Bytes({0x48, 0x83, 0xC1, 0x7C});  // add rcx, 0x7C
                v.Bytes({0x4C, 0x8D, 0x43, 0x50});  // lea r8, [rbx+0x50]
                v.Call(fn);
            }
        }
        s.Slot(avo, 0, s.Function(v.Ret().out));
        found = {};
        return Find(s, [&](auto& img, auto& an, auto& fail) { return code::FindTransform(img, an, "NiAVObject", found, fail); }, why);
    };
    CHECK(run(0) && !found.padded && found.scaleAt == 0x30 && found.size == 0x34);
    CHECK(found.parentAt == 0x30 && found.worldAt == 0x7C && found.localAt == 0x48);
    CHECK(run(7) && found.padded && found.parentAt == 0x38 && found.worldAt == 0x80 && found.localAt == 0x40);
    CHECK(run(8) && found.parentAt == 0x38 && found.worldAt == 0x80 && found.localAt == 0x40);
    CHECK(run(11) && found.parentAt == 0x28 && found.worldAt == 0x70 && found.localAt == 0x30);
    CHECK(!run(9) && why.find("found 2 (parent 0x30 world 0x7C local 0x48, parent 0x30 world 0x7C local 0x50)") != std::string::npos);
    CHECK(!run(10) && why.find("one parent's world and the node's own local, found 0") != std::string::npos);
    CHECK(run(1) && found.padded && found.scaleAt == 0x3C && found.size == 0x40);
    CHECK(run(2) && found.padded && found.scaleAt == 0x3C && found.size == 0x40);
    CHECK(!run(3) && why.find("found 0") != std::string::npos);
    CHECK(!run(4) && why.find("found 2 (float 0x30, row 0x30)") != std::string::npos);
    CHECK(!run(5) && why.find("found 0") != std::string::npos);
    CHECK(!run(6) && why.find("found 0") != std::string::npos);
}

// The lookup by name: the name it is handed compared with the node's own at
// +0x10, the node handed back when they match. 1: the compare is with a
// member of what rdx points at, not the name. 2: a second virtual compares
// +0x18. 3: the node is not what cmove hands back.
void TestNodeName() {
    std::string why;
    std::uint64_t at = 0;
    const auto run = [&](int shape) {
        SynthImage s;
        const std::uint32_t avo = s.Class("NiAVObject");
        const auto byName = [&](std::uint8_t disp, bool deref, bool self) {
            Asm a{s.Next()};
            if (deref) a.Bytes({0x48, 0x8B, 0x12});                   // mov rdx, [rdx]
            else a.Bytes({0x48, 0x8B, 0x52, 0x08});                   // mov rdx, [rdx+8]
            a.Bytes({0x33, 0xC0});                                    // xor eax, eax
            a.Bytes({0x48, 0x39, 0x51, disp});                        // cmp [rcx+disp], rdx
            if (self) a.Bytes({0x48, 0x0F, 0x44, 0xC1});              // cmove rax, rcx
            else a.Bytes({0x48, 0x0F, 0x44, 0xC2});                   // cmove rax, rdx
            return s.Function(a.Ret().out);
        };
        s.Slot(avo, 0, byName(0x10, shape != 1, shape != 3));
        if (shape == 2) s.Slot(avo, 1, byName(0x18, true, true));
        at = 0;
        return Find(s, [&](auto& img, auto& an, auto& fail) { return code::FindNodeName(img, an, "NiAVObject", at, fail); }, why);
    };
    CHECK(run(0) && at == 0x10);
    CHECK(!run(1) && why.find("found 0") != std::string::npos);
    CHECK(!run(2) && why.find("found 2 (0x10, 0x18)") != std::string::npos);
    CHECK(!run(3) && why.find("found 0") != std::string::npos);
}

// NiObjectNET's destructor hands &name (+0x10) to the string pool's release.
// 0: Skyrim's, through a forwarder, whose release steps back 0x18 over the
// header. 1: Fallout 4's, through a jump thunk, whose release reads the flags
// at +8 and the proxy at +0x10, beside the text getter that follows them and a
// getter of another pool whose flags the release never reads. 2: Starfield's,
// from the destructor the deleting one calls, flags +0x14 and proxy +8. 3: two
// getters the release matches, disagreeing. 4: no getter. 5: the name handed
// to two functions. 6: only +0x18 handed on. 7: Fallout 4's with a getter
// that jumps back short. 8: Skyrim's with a release that also reads +8 off
// the pointer.
void TestNameText() {
    std::string why;
    std::uint64_t at = 0;
    const auto run = [&](int shape) {
        SynthImage s;
        const std::uint32_t net = s.Class("NiObjectNET");
        const auto getter = [&](std::uint8_t flags, std::initializer_list<std::uint8_t> shift, std::uint8_t proxy, std::uint8_t text) {
            Asm a{s.Next()};
            a.Bytes({0x8B, 0x41, flags});  // mov eax, [rcx+flags]
            a.Bytes(shift);                // shr eax, n
            const std::size_t back = a.out.size() + 8;
            if (shape == 7) a.Bytes({0xA8, 0x01, 0x74, 0x06, 0x48, 0x8B, 0x49, proxy, 0xEB});  // test al, 1; je lea; mov rcx, [rcx+proxy]; jmp
            if (shape == 7) a.Bytes({static_cast<std::uint8_t>(-static_cast<int>(back + 2))});  // itself
            if (shape != 7) a.Bytes({0xA8, 0x01, 0x74, 0x09, 0x48, 0x8B, 0x49, proxy});      // test al, 1; je lea; mov rcx, [rcx+proxy]
            if (shape != 7) a.Bytes({0xE9}).Rel32(a.at);                                       // jmp itself
            a.Bytes({0x48, 0x8D, 0x41, text});    // lea rax, [rcx+text]
            return s.Function(a.Ret().out);
        };
        std::uint32_t release = 0;
        if (shape == 0 || shape == 8) {
            Asm r{s.Next()};
            r.Bytes({0x48, 0x8B, 0x01, 0x48, 0x85, 0xC0});  // mov rax, [rcx]; test rax, rax
            r.Bytes({0x48, 0x8D, 0x70, 0xE8});              // lea rsi, [rax-0x18]
            if (shape == 8) r.Bytes({0x8B, 0x50, 0x08});    // mov edx, [rax+8]
            r.Bytes({0x8B, 0x46, 0x08});                    // mov eax, [rsi+8]
            const std::uint32_t pool = s.Function(r.Ret().out);
            Asm w{s.Next()};
            w.Bytes({0x48, 0x83, 0xEC, 0x28}).Call(pool).Bytes({0x48, 0x83, 0xC4, 0x28});  // sub rsp; call; add rsp
            release = s.Function(w.Ret().out);
        } else if (shape == 2) {
            Asm r{s.Next()};
            r.Bytes({0x48, 0x8B, 0x31, 0x8B, 0x46, 0x14});  // mov rsi, [rcx]; mov eax, [rsi+0x14]
            r.Bytes({0x48, 0x8B, 0xDE, 0x48, 0x8B, 0x73, 0x08});  // mov rbx, rsi; mov rsi, [rbx+8]
            release = s.Function(r.Ret().out);
            getter(0x14, {0xD1, 0xE8}, 0x08, 0x18);
        } else {
            Asm r{s.Next()};
            r.Bytes({0x48, 0x8B, 0x11, 0x8B, 0x42, 0x08});  // mov rdx, [rcx]; mov eax, [rdx+8]
            r.Bytes({0x48, 0x8B, 0x4A, 0x10});              // mov rcx, [rdx+0x10]
            const std::uint32_t pool = s.Function(r.Ret().out);
            Asm j{s.Next()};
            release = s.Function(j.Bytes({0xE9}).Rel32(pool).out);
            if (shape != 4) getter(0x08, {0xC1, 0xE8, 0x0E}, 0x10, 0x18);
            if (shape == 3) getter(0x08, {0xC1, 0xE8, 0x0D}, 0x10, 0x20);
            getter(0x30, {0xC1, 0xE8, 0x0E}, 0x10, 0x60);
        }
        Asm other{s.Next()};
        const std::uint32_t elsewhere = s.Function(other.Ret().out);
        Asm d{s.Next()};
        d.Bytes({0x48, 0x8B, 0xD9});                                        // mov rbx, rcx
        d.Bytes({0x48, 0x8D, 0x4B, shape == 6 ? std::uint8_t{0x18} : std::uint8_t{0x10}}).Call(release);  // lea rcx, [rbx+0x10]
        if (shape == 5) d.Bytes({0x48, 0x8D, 0x4B, 0x10}).Call(elsewhere);
        const std::uint32_t dtor = s.Function(d.Ret().out);
        if (shape == 2) {
            Asm deleting{s.Next()};
            deleting.Bytes({0x48, 0x8B, 0xF9}).Call(dtor);  // mov rdi, rcx; call the destructor
            s.Slot(net, 0, s.Function(deleting.Ret().out));
        } else {
            s.Slot(net, 0, dtor);
        }
        at = 0xFF;
        return Find(s, [&](auto& img, auto& an, auto& fail) { return code::FindNameText(img, an, "NiObjectNET", 0x10, at, fail); }, why);
    };
    CHECK(run(0) && at == 0);
    CHECK(run(1) && at == 0x18);
    CHECK(run(2) && at == 0x18);
    CHECK(!run(3) && why.find("found 2 (0x18, 0x20") != std::string::npos);
    CHECK(!run(4) && why.find("found 0") != std::string::npos);
    CHECK(!run(5) && why.find("one release, found 2") != std::string::npos);
    CHECK(!run(6) && why.find("one release, found 0") != std::string::npos);
    CHECK(run(7) && at == 0x18);
    CHECK(!run(8) && why.find("both before and after") != std::string::npos);
}

void TestLightObject() {
    std::string why;
    std::uint64_t at = 0;
    // BSLight's light setter: the light it is handed in rdx kept in a member,
    // through a copy in rbx. 0: so. 1: stored after a
    // call. 2: a second virtual storing it at +0xC0. 3: rdx stored into
    // another object.
    const auto run = [&](int shape) {
        SynthImage s;
        const std::uint32_t light = s.Class("BSLight");
        Asm other{s.Next()};
        const std::uint32_t callee = s.Function(other.Ret().out);
        const auto setter = [&](std::uint8_t member, bool afterCall, bool elsewhere) {
            Asm a{s.Next()};
            a.Bytes({0x48, 0x8B, 0xF9});  // mov rdi, rcx
            a.Bytes({0x48, 0x8B, 0xDA});  // mov rbx, rdx
            if (afterCall) a.Call(callee);
            if (elsewhere) a.Bytes({0x48, 0x8B, 0x7F, 0x10});  // mov rdi, [rdi+0x10]
            a.Bytes({0x48, 0x89, 0x9F, member, 0x00, 0x00, 0x00});  // mov [rdi+member], rbx
            return s.Function(a.Ret().out);
        };
        s.Slot(light, 0, setter(0xB8, shape == 1, shape == 3));
        if (shape == 2) s.Slot(light, 1, setter(0xC0, false, false));
        at = 0;
        return Find(s, [&](auto& img, auto& an, auto& fail) { return code::FindLightObject(img, an, "BSLight", at, fail); }, why);
    };
    CHECK(run(0) && at == 0xB8);
    CHECK(!run(1) && why.find("found 0") != std::string::npos);
    CHECK(!run(2) && why.find("found 2") != std::string::npos);
    CHECK(!run(3) && why.find("found 0") != std::string::npos);
}

// FindDisplayFields: the setter the scope's apply tail-jumps to tests
// each DisplayInfo flag in the u16 at +0xD4 of the DisplayInfo it was handed
// in r8 (copied to rsi) and loads the double the flag guards. x is tested on
// the byte in memory, y after a shr by one, the scales after a shr by an
// immediate and another flag (0x400, at +0x48) after a word load; `yTwice` has y
// guard a second double, `noYScale` leaves the y scale out.
void TestDisplayFields() {
    std::string why;
    code::DisplayFields f;
    const auto run = [&](bool yTwice, bool noYScale) {
        SynthImage s;
        const auto flag = [](Asm& a, std::initializer_list<std::uint8_t> shift, std::uint8_t field) {
            a.Bytes({0x0F, 0xB6, 0x86, 0xD4, 0x00, 0x00, 0x00});  // movzx eax, byte [rsi+0xD4]
            a.Bytes(shift);
            a.Bytes({0xA8, 0x01, 0x74, 0x05});                    // test al, 1; je over the load
            a.Bytes({0xF2, 0x0F, 0x10, 0x46, field});             // movsd xmm0, [rsi+field]
        };
        Asm set{s.Next()};
        set.Bytes({0x49, 0x8B, 0xF0});                                     // mov rsi, r8
        set.Bytes({0xF6, 0x86, 0xD4, 0x00, 0x00, 0x00, 0x01, 0x74, 0x05});  // test byte [rsi+0xD4], 1; je
        set.Bytes({0xF2, 0x44, 0x0F, 0x10, 0x1E});                         // movsd xmm11, [rsi]
        flag(set, {0xD0, 0xE8}, 0x08);                                     // shr al, 1
        if (yTwice) flag(set, {0xD0, 0xE8}, 0x10);
        flag(set, {0xC0, 0xE8, 0x03}, 0x18);  // shr al, 3
        if (!noYScale) flag(set, {0xC0, 0xE8, 0x04}, 0x20);
        set.Bytes({0x0F, 0xB7, 0x86, 0xD4, 0x00, 0x00, 0x00});  // movzx eax, word [rsi+0xD4]
        set.Bytes({0x66, 0xC1, 0xE8, 0x0A, 0xA8, 0x01, 0x74, 0x05});  // shr ax, 10; test al, 1; je
        set.Bytes({0xF2, 0x0F, 0x10, 0x76, 0x48});                    // movsd xmm6, [rsi+0x48]
        const std::uint32_t setter = s.Function(set.Ret().out);
        code::Scope scope;
        scope.pendingAt = 0x100;
        scope.flagsAt = 0x1D4;
        scope.set = setter;
        f = {};
        return Find(s, [&](auto&, auto& an, auto& fail) { return code::FindDisplayFields(an, scope, f, fail); }, why);
    };
    CHECK(run(false, false) && f.xAt == 0 && f.yAt == 0x08 && f.xScaleAt == 0x18 && f.yScaleAt == 0x20);
    CHECK(!run(true, false) && why.find("flag 0x2 (y), found 2") != std::string::npos);
    CHECK(!run(false, true) && why.find("flag 0x10 (y scale), found 0") != std::string::npos);
}

// PlayerCamera keeps TESCamera's slot 2 and overrides 0 and 1. 1: it keeps
// slot 1 too. 2: it overrides all three.
void TestCameraUpdate() {
    std::string why;
    int slot = -1;
    const auto run = [&](int shape) {
        SynthImage s;
        const std::uint32_t base = s.Class("TESCamera"), own = s.Class("PlayerCamera");
        std::uint32_t fns[6];
        for (std::uint32_t& fn : fns) fn = s.Function(Asm{s.Next()}.Ret().out);
        for (int i = 0; i < 3; ++i) s.Slot(base, i, fns[i]);
        s.Slot(own, 0, fns[3]);
        s.Slot(own, 1, shape == 1 ? fns[1] : fns[4]);
        s.Slot(own, 2, shape == 2 ? fns[5] : fns[2]);
        slot = -1;
        return Find(s, [&](auto& img, auto&, auto& fail) { return code::FindCameraUpdate(img, "TESCamera", "PlayerCamera", slot, fail); }, why);
    };
    CHECK(run(0) && slot == 2);
    CHECK(!run(1) && why.find("found 2 (1, 2)") != std::string::npos);
    CHECK(!run(2) && why.find("found 0") != std::string::npos);
}

void TestCameraState() {
    std::string why, rootWhy;
    std::uint64_t at = 0, root = 0;
    bool rootFound = false;
    // TESCamera's destructor releasing its state (+0x28, count at +0x10) and
    // its root (+0x20, count at +8), and its node setter keeping the node it
    // is handed at +0x20. 0: so. 1: no setter, so both are left. 2: the
    // setter keeps its node at +0x28 too. 3: the destructor releases through
    // lock xadd. 4: the xadd adds 1, a reference
    // taken, so the state is never released. 5: the destructor releases them
    // in a function it hands the camera to in rcx. 6: it
    // hands that function a member of the camera instead.
    const auto run = [&](int shape) {
        SynthImage s;
        const std::uint32_t camera = s.Class("TESCamera");
        Asm d{s.Next()};
        d.Bytes({0x48, 0x8B, 0xD9});                    // mov rbx, rcx
        d.Bytes({0x48, 0x8B, 0x49, 0x28});              // mov rcx, [rcx+0x28]
        if (shape == 3 || shape == 4) {
            if (shape == 3) d.Bytes({0xB8, 0xFF, 0xFF, 0xFF, 0xFF});  // mov eax, -1
            if (shape == 4) d.Bytes({0xB8, 0x01, 0x00, 0x00, 0x00});  // mov eax, 1
            d.Bytes({0xF0, 0x0F, 0xC1, 0x41, 0x10});    // lock xadd [rcx+0x10], eax
        } else {
            d.Bytes({0xF0, 0xFF, 0x49, 0x10});          // lock dec dword [rcx+0x10]
        }
        d.Bytes({0x48, 0x8B, 0x4B, 0x20});              // mov rcx, [rbx+0x20]
        d.Bytes({0xF0, 0xFF, 0x49, 0x08});              // lock dec dword [rcx+8]
        const std::uint32_t release = s.Function(d.Ret().out);
        if (shape == 5 || shape == 6) {
            Asm dtor{s.Next()};
            if (shape == 6) dtor.Bytes({0x48, 0x83, 0xC1, 0x18});  // add rcx, 0x18
            s.Slot(camera, 0, s.Function(dtor.Call(release).Ret().out));
        } else {
            s.Slot(camera, 0, release);
        }
        if (shape != 1) {
            Asm set{s.Next()};
            set.Bytes({0x48, 0x8B, 0xC1});              // mov rax, rcx
            set.Bytes({0x48, 0x8B, 0x49, 0x20});        // mov rcx, [rcx+0x20]
            set.Bytes({0xF0, 0xFF, 0x42, 0x08});        // lock inc dword [rdx+8]
            set.Bytes({0x48, 0x89, 0x50, 0x20});        // mov [rax+0x20], rdx
            if (shape == 2) set.Bytes({0x48, 0x89, 0x50, 0x28});  // mov [rax+0x28], rdx
            set.Bytes({0xF0, 0xFF, 0x49, 0x08});        // lock dec dword [rcx+8]
            s.Slot(camera, 1, s.Function(set.Ret().out));
        }
        at = root = 0;
        rootFound = Find(s, [&](auto& img, auto& an, auto& fail) { return code::FindCameraRoot(img, an, "TESCamera", root, fail); }, rootWhy);
        return Find(s, [&](auto& img, auto& an, auto& fail) { return code::FindCameraState(img, an, "TESCamera", at, fail); }, why);
    };
    CHECK(run(0) && at == 0x28);
    CHECK(rootFound && root == 0x20);
    CHECK(!run(1) && why.find("found 2") != std::string::npos);
    CHECK(!rootFound && rootWhy.find("found 0") != std::string::npos);
    CHECK(!run(2) && why.find("found 0") != std::string::npos);
    CHECK(!rootFound && rootWhy.find("found 2 (set 0x20, 0x28") != std::string::npos);
    CHECK(run(3) && at == 0x28);
    CHECK(!run(4) && why.find("found 0") != std::string::npos);
    CHECK(run(5) && at == 0x28);
    CHECK(!run(6) && why.find("found 0") != std::string::npos);
}

void TestWorldBound() {
    std::string why;
    std::uint64_t at = 0;
    // NiNode's bound update merging a child's bound into its own: rdx a child
    // moved on to its bound, rcx the node's own. 0: so. 1: rdx the node's own
    // bound too. 2: the child's at another member. 3: a second virtual merging
    // at +0xC0. 4: rdx a local on the stack at the same offset.
    const auto run = [&](int shape) {
        SynthImage s;
        const std::uint32_t node = s.Class("NiNode");
        Asm merge{s.Next()};
        const std::uint32_t mergeFn = s.Function(merge.Ret().out);
        const auto update = [&](std::uint8_t own, std::uint8_t child, bool fromSelf) {
            Asm a{s.Next()};
            a.Bytes({0x48, 0x8B, 0xF9});  // mov rdi, rcx
            if (shape == 4) {
                a.Bytes({0x48, 0x8D, 0x94, 0x24, child, 0x00, 0x00, 0x00});  // lea rdx, [rsp+child]
            } else if (fromSelf) {
                a.Bytes({0x48, 0x8D, 0x97, child, 0x00, 0x00, 0x00});  // lea rdx, [rdi+child]
            } else {
                a.Bytes({0x48, 0x8B, 0x97, 0x28, 0x01, 0x00, 0x00});  // mov rdx, [rdi+0x128]
                a.Bytes({0x48, 0x81, 0xC2, child, 0x00, 0x00, 0x00});  // add rdx, child
            }
            a.Bytes({0x48, 0x8D, 0x8F, own, 0x00, 0x00, 0x00});  // lea rcx, [rdi+own]
            return s.Function(a.Call(mergeFn).Ret().out);
        };
        s.Slot(node, 0, update(0xB0, shape == 2 ? 0xC0 : 0xB0, shape == 1));
        if (shape == 3) s.Slot(node, 1, update(0xC0, 0xC0, false));
        at = 0;
        return Find(s, [&](auto& img, auto& an, auto& fail) { return code::FindWorldBound(img, an, "NiNode", at, fail); }, why);
    };
    CHECK(run(0) && at == 0xB0);
    CHECK(!run(1) && why.find("found 0") != std::string::npos);
    CHECK(!run(2) && why.find("found 0") != std::string::npos);
    CHECK(!run(3) && why.find("found 2") != std::string::npos);
    CHECK(!run(4) && why.find("found 0") != std::string::npos);
}

void TestGunState() {
    std::string why;
    code::GunState g;
    // `shapes`, each one virtual of FirstPersonState: 0 loads +0x134, shifts
    // the field down and compares it with 6; 1 masks +0x134 in place in eax
    // and compares it with 8 << 14; 2 compares another field (3) of +0x200; 3
    // loads +0x150 and loses it before the test; 4 tests +0x138 as 0 does;
    // 5 and 6 test both values at once, in the two forms FindGunState takes
    // (shifted, less 6, against ~2; masked, less 0x18000, against ~0x8000); 7
    // tests +0x150 the same way against another mask; 8 reads a field at bit
    // 10 of +0x134 and compares it with 8; 9 masks +0x134 to three bits, too
    // narrow to hold 8, and compares it with 6.
    // Another class's virtual testing +0x140 is never read.
    // `load`, then the loaded register shifted down by 14 and masked to the
    // field.
    const auto field = [](Asm& a, std::initializer_list<std::uint8_t> load, std::uint8_t shr, std::uint8_t mask) {
        a.Bytes(load);
        a.Bytes({0xC1, shr, 0x0E});   // shr r32, 14
        a.Bytes({0x83, mask, 0x0F});  // and r32, 0xF
    };
    const auto run = [&](std::initializer_list<int> shapes) {
        SynthImage s;
        const std::uint32_t fps = s.Class("FirstPersonState"), other = s.Class("ThirdPersonState");
        int slot = 0;
        for (const int shape : shapes) {
            Asm a{s.Next()};
            if (shape == 0) {
                field(a, {0x8B, 0x81, 0x34, 0x01, 0x00, 0x00}, 0xE8, 0xE0);  // mov eax, [rcx+0x134]
                a.Bytes({0x83, 0xF8, 0x06});                                 // cmp eax, 6
            }
            if (shape == 1) {
                a.Bytes({0x8B, 0x81, 0x34, 0x01, 0x00, 0x00});  // mov eax, [rcx+0x134]
                a.Bytes({0x25, 0x00, 0xC0, 0x03, 0x00});        // and eax, 0x3C000
                a.Bytes({0x3D, 0x00, 0x00, 0x02, 0x00});        // cmp eax, 8 << 14
            }
            if (shape == 2) {
                field(a, {0x8B, 0x81, 0x00, 0x02, 0x00, 0x00}, 0xE8, 0xE0);  // mov eax, [rcx+0x200]
                a.Bytes({0x83, 0xF8, 0x03});                                 // cmp eax, 3
            }
            if (shape == 3) {
                a.Bytes({0x8B, 0x81, 0x50, 0x01, 0x00, 0x00});  // mov eax, [rcx+0x150]
                a.Bytes({0x8B, 0xC1});                          // mov eax, ecx
                a.Bytes({0xC1, 0xE8, 0x0E});                    // shr eax, 14
                a.Bytes({0x83, 0xE0, 0x0F});                    // and eax, 0xF
                a.Bytes({0x83, 0xF8, 0x06});                    // cmp eax, 6
            }
            if (shape == 4) {
                field(a, {0x8B, 0x93, 0x38, 0x01, 0x00, 0x00}, 0xEA, 0xE2);  // mov edx, [rbx+0x138]
                a.Bytes({0x83, 0xFA, 0x06});                                 // cmp edx, 6
            }
            if (shape == 5) {
                field(a, {0x8B, 0x88, 0x34, 0x01, 0x00, 0x00}, 0xE9, 0xE1);  // mov ecx, [rax+0x134]
                a.Bytes({0x83, 0xE9, 0x06});                                 // sub ecx, 6
                a.Bytes({0xF7, 0xC1, 0xFD, 0xFF, 0xFF, 0xFF});               // test ecx, ~2
            }
            if (shape == 6) {
                a.Bytes({0x8B, 0x90, 0x34, 0x01, 0x00, 0x00});  // mov edx, [rax+0x134]
                a.Bytes({0x81, 0xE2, 0x00, 0xC0, 0x03, 0x00});  // and edx, 0x3C000
                a.Bytes({0x81, 0xEA, 0x00, 0x80, 0x01, 0x00});  // sub edx, 0x18000
                a.Bytes({0xF7, 0xC2, 0xFF, 0x7F, 0xFF, 0xFF});  // test edx, ~0x8000
            }
            if (shape == 7) {
                field(a, {0x8B, 0x88, 0x50, 0x01, 0x00, 0x00}, 0xE9, 0xE1);  // mov ecx, [rax+0x150]
                a.Bytes({0x83, 0xE9, 0x06});                                 // sub ecx, 6
                a.Bytes({0xF7, 0xC1, 0xFE, 0xFF, 0xFF, 0xFF});               // test ecx, ~1
            }
            if (shape == 8) {
                a.Bytes({0x8B, 0x81, 0x34, 0x01, 0x00, 0x00});  // mov eax, [rcx+0x134]
                a.Bytes({0xC1, 0xE8, 0x0A});                    // shr eax, 10
                a.Bytes({0x83, 0xE0, 0x0F});                    // and eax, 0xF
                a.Bytes({0x83, 0xF8, 0x08});                    // cmp eax, 8
            }
            if (shape == 9) {
                a.Bytes({0x8B, 0x81, 0x34, 0x01, 0x00, 0x00});  // mov eax, [rcx+0x134]
                a.Bytes({0xC1, 0xE8, 0x0E});                    // shr eax, 14
                a.Bytes({0x83, 0xE0, 0x07});                    // and eax, 7
                a.Bytes({0x83, 0xF8, 0x06});                    // cmp eax, 6
            }
            s.Slot(fps, slot++, s.Function(a.Ret().out));
        }
        Asm decoy{s.Next()};
        field(decoy, {0x8B, 0x81, 0x40, 0x01, 0x00, 0x00}, 0xE8, 0xE0);  // mov eax, [rcx+0x140]
        decoy.Bytes({0x83, 0xF8, 0x06});                                 // cmp eax, 6
        s.Slot(other, 0, s.Function(decoy.Ret().out));
        g = {};
        return Find(s, [&](auto& img, auto& an, auto& fail) { return code::FindGunState(img, an, "FirstPersonState", g, fail); }, why);
    };
    const auto bits14 = [&] { return g.at == 0x134 && g.shift == 14 && g.mask == 0xF; };
    CHECK(run({0}) && bits14());
    CHECK(run({1}) && bits14());
    CHECK(run({2, 0, 3}) && bits14());
    CHECK(run({0, 1}) && bits14());
    CHECK(!run({2, 3}) && why.find("found 0") != std::string::npos);
    CHECK(!run({0, 4}) && why.find("found 2") != std::string::npos);
    CHECK(run({5}) && bits14());
    CHECK(run({7, 6}) && bits14());
    CHECK(!run({7}) && why.find("found 0") != std::string::npos);
    CHECK(run({8}) && g.at == 0x134 && g.shift == 10 && g.mask == 0xF);
    CHECK(!run({0, 8}) && why.find("found 2") != std::string::npos);
    CHECK(!run({9}) && why.find("found 0") != std::string::npos);
}

void TestSightsChain() {
    std::string why;
    code::SightsChain chain;
    // `shapes`, each one virtual of HUDCrosshairDataModel. 0 is written by
    // hand from what FindSightsChain reads, with a nop of the test's own
    // after each hop: mov rax, [rip + player]; mov rax, [rax + 0x228];
    // mov rax, [rax + 8]; cmp dword [rax + 0x518], 0. 1 is the same chain
    // through other registers; 2 compares the dword with 1; 3 calls between
    // the hops; 4 reads another chain (+0x230); 5 takes one hop only; 6
    // overwrites rax between the hops; 7 puts 13 instructions between them.
    // Another class's virtual reading +0x240 is never read.
    const auto run = [&](std::initializer_list<int> shapes, std::uint32_t& global) {
        SynthImage s;
        global = s.Data();
        const std::uint32_t model = s.Class("HUDCrosshairDataModel"), other = s.Class("HUDMenu");
        const auto chainOf = [&](Asm& a, std::uint32_t first) {
            a.Bytes({0x48, 0x8B, 0x05}).Rel32(global);  // mov rax, [rip + player]
            a.Bytes({0x48, 0x8B, 0x80}).Bytes({static_cast<std::uint8_t>(first), static_cast<std::uint8_t>(first >> 8), 0, 0});  // mov rax, [rax + first]
            a.Bytes({0x90});                                      // nop
            a.Bytes({0x48, 0x8B, 0x40, 0x08});                    // mov rax, [rax + 8]
            a.Bytes({0x90});                                      // nop
            a.Bytes({0x83, 0xB8, 0x18, 0x05, 0x00, 0x00, 0x00});  // cmp dword [rax + 0x518], 0
        };
        int slot = 0;
        for (const int shape : shapes) {
            Asm a{s.Next()};
            if (shape == 0) chainOf(a, 0x228);
            if (shape == 1) {
                a.Bytes({0x48, 0x8B, 0x0D}).Rel32(global);            // mov rcx, [rip + player]
                a.Bytes({0x48, 0x8B, 0x91, 0x28, 0x02, 0x00, 0x00});  // mov rdx, [rcx + 0x228]
                a.Bytes({0x48, 0x8B, 0x52, 0x08});                    // mov rdx, [rdx + 8]
                a.Bytes({0x83, 0xBA, 0x18, 0x05, 0x00, 0x00, 0x00});  // cmp dword [rdx + 0x518], 0
            }
            if (shape == 2) {
                a.Bytes({0x48, 0x8B, 0x05}).Rel32(global);            // mov rax, [rip + player]
                a.Bytes({0x48, 0x8B, 0x80, 0x28, 0x02, 0x00, 0x00});  // mov rax, [rax + 0x228]
                a.Bytes({0x48, 0x8B, 0x40, 0x08});                    // mov rax, [rax + 8]
                a.Bytes({0x83, 0xB8, 0x18, 0x05, 0x00, 0x00, 0x01});  // cmp dword [rax + 0x518], 1
            }
            if (shape == 3) {
                a.Bytes({0x48, 0x8B, 0x05}).Rel32(global);                           // mov rax, [rip + player]
                a.Bytes({0x48, 0x8B, 0x80, 0x28, 0x02, 0x00, 0x00});                 // mov rax, [rax + 0x228]
                a.Call(s.Next());
                a.Bytes({0x48, 0x8B, 0x40, 0x08});                                   // mov rax, [rax + 8]
                a.Bytes({0x83, 0xB8, 0x18, 0x05, 0x00, 0x00, 0x00});                 // cmp dword [rax + 0x518], 0
            }
            if (shape == 4) chainOf(a, 0x230);
            if (shape == 5) {
                a.Bytes({0x48, 0x8B, 0x05}).Rel32(global);            // mov rax, [rip + player]
                a.Bytes({0x48, 0x8B, 0x80, 0x28, 0x02, 0x00, 0x00});  // mov rax, [rax + 0x228]
                a.Bytes({0x83, 0xB8, 0x18, 0x05, 0x00, 0x00, 0x00});  // cmp dword [rax + 0x518], 0
            }
            if (shape == 6 || shape == 7) {
                a.Bytes({0x48, 0x8B, 0x05}).Rel32(global);            // mov rax, [rip + player]
                a.Bytes({0x48, 0x8B, 0x80, 0x28, 0x02, 0x00, 0x00});  // mov rax, [rax + 0x228]
                if (shape == 6) a.Bytes({0x48, 0x8B, 0xC3});          // mov rax, rbx
                else
                    for (int i = 0; i < 13; ++i) a.Bytes({0x90});     // nop
                a.Bytes({0x48, 0x8B, 0x40, 0x08});                    // mov rax, [rax + 8]
                a.Bytes({0x83, 0xB8, 0x18, 0x05, 0x00, 0x00, 0x00});  // cmp dword [rax + 0x518], 0
            }
            s.Slot(model, slot++, s.Function(a.Ret().out));
        }
        Asm decoy{s.Next()};
        chainOf(decoy, 0x240);
        s.Slot(other, 0, s.Function(decoy.Ret().out));
        chain = {};
        return Find(s, [&](auto& img, auto& an, auto& fail) { return code::FindSightsChain(img, an, "HUDCrosshairDataModel", chain, fail); },
                    why);
    };
    std::uint32_t global = 0;
    const auto is = [&](std::uint64_t first) {
        return chain.global == global && chain.first == first && chain.second == 8 && chain.flag == 0x518;
    };
    CHECK(run({0}, global) && is(0x228));
    CHECK(run({1}, global) && is(0x228));
    CHECK(run({2, 0, 5}, global) && is(0x228));
    CHECK(run({0, 1}, global) && is(0x228));
    CHECK(!run({2, 3, 5}, global) && why.find("found 0") != std::string::npos);
    CHECK(!run({0, 4}, global) && why.find("found 2") != std::string::npos);
    CHECK(!run({}, global) && why.find("found 0") != std::string::npos);
    CHECK(!run({6}, global) && why.find("found 0") != std::string::npos);
    CHECK(!run({7}, global) && why.find("found 0") != std::string::npos);
    CHECK(run({6, 0, 7}, global) && is(0x228));
}

void TestMemberScan() {
    // A player whose members point at nodes; a node's bone is set in `bone`,
    // each search reads `cost` nodes of its budget.
    Process p;
    const std::uintptr_t player = kHeap + 0x100, a = kHeap + 0x1000, b = kHeap + 0x2000, c = kHeap + 0x3000;
    std::map<std::uintptr_t, std::uintptr_t> bone;
    int cost = 10, searches = 0;
    const auto isNode = [&](std::uintptr_t n) { return n == a || n == b || n == c; };
    const auto search = [&](std::uintptr_t n, int budget, int& visited) {
        ++searches;
        visited += std::min(cost, budget);
        return cost <= budget && bone.count(n) ? bone[n] : 0;
    };
    const auto scan = [&](int maxNodes) {
        searches = 0;
        return head::ScanMembers(p, player, 0x100, maxNodes, isNode, search);
    };
    p.Put<std::uint64_t>(player + 0x10, a);
    p.Put<std::uint64_t>(player + 0x18, kHeap + 0x4000);  // not a node
    p.Put<std::uint64_t>(player + 0x20, b);
    p.Put<std::uint64_t>(player + 0x28, a);  // looked below once
    CHECK(scan(1000).member == 0 && searches == 2);
    bone[b] = kHeap + 0x2100;
    head::MemberScan one = scan(1000);
    CHECK(one.member == 0x20 && one.bones.size() == 1 && one.visited == 20);
    // The same bone below two members is one bone, taken from the first.
    bone[a] = kHeap + 0x2100;
    CHECK(scan(1000).member == 0x10);
    // Two bones: neither is taken, both are named.
    p.Put<std::uint64_t>(player + 0xF8, c);
    bone[c] = kHeap + 0x3100;
    one = scan(1000);
    CHECK(one.member == 0 && one.bones.size() == 2 && one.bones[1].second == 0xF8);
    // The budget ends the scan: the third node is never looked below.
    one = scan(20);
    CHECK(one.member == 0x10 && searches == 2 && one.visited == 20);
    // A search the budget cuts short finds nothing.
    one = scan(15);
    CHECK(one.member == 0x10 && searches == 2 && one.visited == 15);
    cost = 30;
    CHECK(scan(25).member == 0);
}

void TestSightsRead() {
    // Starfield: the global holds the player, +0x228 its process, +8 the
    // process's high data, +0x518 the flag.
    Process p;
    const std::uintptr_t global = kData + 0x100, player = kHeap + 0x100, process = kHeap + 0x400, high = kHeap + 0x800;
    sights::Test t;
    t.global = global;
    t.first = 0x228;
    t.second = 8;
    t.flag = 0x518;
    CHECK(t.Known());
    CHECK(!sights::Up(p, t, 0));
    p.Put<std::uint64_t>(global, player);
    p.Put<std::uint64_t>(player + 0x228, process);
    CHECK(!sights::Up(p, t, 0));
    p.Put<std::uint64_t>(process + 8, high);
    CHECK(!sights::Up(p, t, 0));
    p.Put<std::uint32_t>(high + 0x518, 1);
    CHECK(sights::Up(p, t, 0));
    p.Put<std::uint64_t>(process + 8, 0);
    CHECK(!sights::Up(p, t, 0));
    p.Put<std::uint64_t>(process + 8, 0x10);
    CHECK(!sights::Up(p, t, 0));
    // Fallout 4: bits 14-17 of the player's dword at +0x134 read 6 or 8.
    sights::Test g;
    g.gunStateAt = 0x134;
    g.gunStateShift = 14;
    g.gunStateMask = 0xF;
    CHECK(g.Known() && !sights::Test{}.Known());
    CHECK(!sights::Up(p, g, 0));
    p.Put<std::uint32_t>(player + 0x134, 6u << 14);
    CHECK(sights::Up(p, g, player));
    p.Put<std::uint32_t>(player + 0x134, (8u << 14) | 0x3FFF);
    CHECK(sights::Up(p, g, player));
    p.Put<std::uint32_t>(player + 0x134, 7u << 14);
    CHECK(!sights::Up(p, g, player));
    CHECK(sights::GunStateSighted(6u << 14, 14, 0xF) && !sights::GunStateSighted(2u << 14, 14, 0xF) &&
          !sights::GunStateSighted(6u << 18, 14, 0xF) && sights::GunStateSighted(8u << 10, 10, 0xF));
}

void TestEventSink() {
    std::string why;
    code::EventSink sink;
    // `shape` 0 is written by hand from what FindEventSink reads, the shape
    // seen at the start of PlayerCharacter::ProcessEvent in Fallout 4:
    // the target's accessor, then `this` less the sink's offset compared with
    // the cause's; 1 compares the cause with another register; 2 lists the
    // sink at another offset in the hierarchy; 3 hands the cause call the
    // target's result in rcx, not the event.
    const auto run = [&](int shape, std::uint32_t& cause, std::uint32_t& process) {
        SynthImage s;
        const std::uint32_t classTd = s.Descriptor(".?AVPlayerCharacter@@");
        const std::uint32_t sinkTd = s.Descriptor(".?AV?$BSTEventSink@VTESHitEvent@@@@");
        const std::uint32_t otherTd = s.Descriptor(".?AV?$BSTEventSink@VTESDeathEvent@@@@");
        Asm target{s.Next()};
        const std::uint32_t targetFn = s.Function(target.Ret().out);
        Asm causeAsm{s.Next()};
        cause = s.Function(causeAsm.Ret().out);
        Asm p{s.Next()};
        p.Bytes({0x48, 0x8B, 0xFA});                 // mov rdi, rdx
        p.Bytes({0x48, 0x8B, 0xCA});                 // mov rcx, rdx
        p.Call(targetFn);
        p.Bytes({0x48, 0x8B, 0xF0});  // mov rsi,rax
        if (shape == 3) p.Bytes({0x48, 0x8B, 0xCE});  // mov rcx,rsi
        else p.Bytes({0x48, 0x8B, 0xCF});              // mov rcx,rdi
        p.Bytes({0x49, 0x81, 0xC6, 0x50, 0xFB, 0xFF, 0xFF});  // add r14,-0x4b0
        p.Call(cause);
        if (shape == 1) p.Bytes({0x48, 0x3B, 0xF0});  // cmp rsi, rax
        else p.Bytes({0x4C, 0x3B, 0xF0});              // cmp r14, rax
        process = s.Function(p.Ret().out);
        Asm other{s.Next()};
        const std::uint32_t otherFn = s.Function(other.Ret().out);
        s.Subobject(classTd, 0x4A8, otherTd, 0x4A8, otherFn);
        s.Subobject(classTd, 0x4B0, sinkTd, shape == 2 ? 0x4B8 : 0x4B0, process);
        return Find(s, [&](auto& img, auto& an, auto& fail) {
            return code::FindEventSink(img, an, "PlayerCharacter", "TESHitEvent", sink, fail);
        }, why);
    };
    std::uint32_t cause = 0, process = 0;
    CHECK(run(0, cause, process) && sink.offset == 0x4B0 && sink.process == process && sink.cause == cause);
    CHECK(!run(1, cause, process) && why.find("found 0") != std::string::npos);
    CHECK(!run(2, cause, process) && why.find("found 0") != std::string::npos);
    CHECK(!run(3, cause, process) && why.find("found 0") != std::string::npos);
}

void TestMenuStack() {
    std::string why;
    code::MenuStack stack;
    // Fallout 4's IMenu: one slot ors 0x40 into the menu's dword at +0x58 and
    // the next ands it back out. `clearMask` is the mask the second ands in.
    const auto run = [&](std::uint8_t clearMask) {
        SynthImage s;
        const std::uint32_t vt = s.Class("IMenu");
        s.Slot(vt, 0, s.Function(Asm{s.Next()}.Ret().out));
        s.Slot(vt, 1, s.Function(Asm{s.Next()}.Bytes({0x83, 0x49, 0x58, 0x40}).Ret().out));  // or dword [rcx+0x58], 0x40
        s.Slot(vt, 2, s.Function(Asm{s.Next()}.Bytes({0x83, 0x61, 0x58, clearMask}).Ret().out));  // and dword [rcx+0x58], mask
        return Find(s, [&](auto& img, auto& an, auto& fail) { return code::FindMenuStack(img, an, "IMenu", stack, fail); }, why);
    };
    CHECK(run(0xBF) && stack.opened == 1 && stack.closed == 2 && stack.flagAt == 0x58 && stack.flag == 0x40);
    CHECK(!run(0xDF) && why.find("found 0") != std::string::npos);
}

// A vtable of `slots` functions that each only return, with room made for it
// in .rdata.
std::uint32_t ClassOfRets(SynthImage& s, const std::string& cls, int slots) {
    const std::uint32_t vt = s.Class(cls);
    s.String(std::string(static_cast<std::size_t>(slots) * 8, 'x'));
    const std::uint32_t ret = s.Function(Asm{s.Next()}.Ret().out);
    for (int k = 0; k < slots; ++k) s.Slot(vt, k, ret);
    return vt;
}

// Starfield's UI frame: a function tests each menu's stack flag (+0xC0 bit
// 0x40), calls the menu's slot 11 with the time in xmm1, and hands the menu
// to a direct call with the time in xmm1, which calls the movie's Advance
// (slot 24, time in xmm1) and then its Capture (slot 25, dl = 1).
void TestMenuFrame() {
    std::string why;
    enum Shape { kRight, kTwoUpdates, kNoCapture, kSib, kCaptureOffVtable, kUpdatePastVtable };
    const auto run = [&](Shape shape, code::MenuFrame& out) {
        SynthImage s;
        const std::uint32_t menu = ClassOfRets(s, "IMenu", 20);
        ClassOfRets(s, "Movie", 30);
        // or dword [rcx+0xC0], 0x40 ; ret  /  and dword [rcx+0xC0], ~0x40 ; ret
        s.Slot(menu, 16, s.Function(Asm{s.Next()}.Bytes({0x81, 0x89, 0xC0, 0, 0, 0, 0x40, 0, 0, 0}).Ret().out));
        s.Slot(menu, 17, s.Function(Asm{s.Next()}.Bytes({0x81, 0xA1, 0xC0, 0, 0, 0, 0xBF, 0xFF, 0xFF, 0xFF}).Ret().out));
        Asm f{s.Next()};
        f.Bytes({0x48, 0x8B, 0x01});                    // mov rax, [rcx]
        f.Bytes({0x0F, 0x28, 0xCE});                    // movaps xmm1, xmm6
        f.Bytes({0xFF, 0x90, 0xC0, 0, 0, 0});           // call [rax+0xC0]
        if (shape == kCaptureOffVtable) f.Bytes({0x48, 0x8B, 0x03});  // mov rax, [rbx]
        else f.Bytes({0x48, 0x8B, 0x01});                              // mov rax, [rcx]
        if (shape != kNoCapture) f.Bytes({0xB2, 0x01});  // mov dl, 1
        f.Bytes({0xFF, 0x90, 0xC8, 0, 0, 0});           // call [rax+0xC8]
        const std::uint32_t advance = s.Function(f.Ret().out);
        Asm ui{s.Next()};
        if (shape == kSib) ui.Bytes({0x41, 0xF6, 0x84, 0x24, 0xC0, 0, 0, 0, 0x40, 0x48, 0x8B, 0x01});  // test byte [r12+0xC0], 0x40 ; mov rax, [rcx]
        else ui.Bytes({0xF6, 0x81, 0xC0, 0, 0, 0, 0x40, 0x48, 0x8B, 0x01});  // test byte [rcx+0xC0], 0x40 ; mov rax, [rcx]
        ui.Bytes({0xF3, 0x0F, 0x10, 0x0A});              // movss xmm1, [rdx]
        if (shape == kUpdatePastVtable) ui.Bytes({0xFF, 0x90, 0xC8, 0, 0, 0});  // call [rax+0xC8]
        else ui.Bytes({0xFF, 0x50, 0x58});                                      // call [rax+0x58]
        if (shape == kTwoUpdates) ui.Bytes({0x48, 0x8B, 0x01, 0xF3, 0x0F, 0x10, 0x0A, 0xFF, 0x50, 0x60});  // ... call [rax+0x60]
        ui.Bytes({0xF3, 0x0F, 0x10, 0x0A}).Call(advance);
        s.Function(ui.Ret().out);
        return Find(s, [&](auto& img, auto& an, auto& fail) {
            code::MenuStack stack;
            return code::FindMenuStack(img, an, "IMenu", stack, fail) && code::FindMenuFrame(img, an, stack, "Movie", out, fail);
        }, why);
    };
    code::MenuFrame frame;
    CHECK(run(kRight, frame) && frame.update == 11 && frame.capture == 25);
    frame = {};
    CHECK(run(kSib, frame) && frame.update == 11 && frame.capture == 25);
    CHECK(!run(kTwoUpdates, frame) && why.find("found 2 (0xB, 0xC)") != std::string::npos);
    CHECK(!run(kNoCapture, frame) && why.find("and 0 ()") != std::string::npos);
    CHECK(!run(kCaptureOffVtable, frame) && why.find("and 0 ()") != std::string::npos);
    CHECK(!run(kUpdatePastVtable, frame) && why.find("lies past IMenu's") != std::string::npos);
}

// Skyrim's IMenu: slot 4 reads the message's type at [rdx+8] and the movie at
// +0x10 before calling anything; slot 5 reads only the movie.
void TestMenuMessage() {
    std::string why;
    const auto run = [&](bool twice, int& slot) {
        SynthImage s;
        const std::uint32_t menu = ClassOfRets(s, "IMenu", 8);
        const std::vector<std::uint8_t> handler = {0x44, 0x8B, 0x42, 0x08,              // mov r8d, [rdx+8]
                                                   0x48, 0x8B, 0x49, 0x10,              // mov rcx, [rcx+0x10]
                                                   0x48, 0x8B, 0x01, 0xFF, 0x50, 0x10,  // mov rax, [rcx] ; call [rax+0x10]
                                                   0xC3};
        s.Slot(menu, 4, s.Function(handler));
        if (twice) s.Slot(menu, 6, s.Function(handler));
        // mov rcx, [rcx+0x10] ; mov rax, [rcx] ; call [rax+0x80] ; ret
        s.Slot(menu, 5, s.Function({0x48, 0x8B, 0x49, 0x10, 0x48, 0x8B, 0x01, 0xFF, 0x90, 0x80, 0, 0, 0, 0xC3}));
        return Find(s, [&](auto& img, auto& an, auto& fail) { return code::FindMenuMessage(img, an, "IMenu", 0x10, slot, fail); }, why);
    };
    int slot = -1;
    CHECK(run(false, slot) && slot == 4);
    CHECK(!run(true, slot) && why.find("found 2 (0x4, 0x6)") != std::string::npos);
}

// Scaleform's MovieImpl: slot 18 copies [rcx+0x100] into the rect in rdx,
// scaled, and hands it back; slot 13 copies more than a rect.
void TestVisibleRect() {
    std::string why;
    const auto run = [&](bool second, int& slot) {
        SynthImage s;
        const std::uint32_t movie = ClassOfRets(s, "Movie", 30);
        const std::vector<std::uint8_t> rect = {0x0F, 0x10, 0x81, 0x00, 0x01, 0, 0,  // movups xmm0, [rcx+0x100]
                                                0x48, 0x8B, 0xC2,                    // mov rax, rdx
                                                0x0F, 0x59, 0xC1,                    // mulps xmm0, xmm1
                                                0x0F, 0x11, 0x02,                    // movups [rdx], xmm0
                                                0xC3};
        s.Slot(movie, 18, s.Function(rect));
        if (second) s.Slot(movie, 20, s.Function(rect));
        // movups xmm0, [rcx+0xB0] ; movups [rdx], xmm0 ; mov eax, [rcx+0xE0] ; mov [rdx+0x30], eax ; ret
        s.Slot(movie, 13, s.Function({0x0F, 0x10, 0x81, 0xB0, 0, 0, 0, 0x0F, 0x11, 0x02, 0x8B, 0x81, 0xE0, 0, 0, 0, 0x89, 0x42, 0x30, 0xC3}));
        return Find(s, [&](auto& img, auto& an, auto& fail) { return code::FindVisibleRect(img, an, "Movie", slot, fail); }, why);
    };
    int slot = -1;
    CHECK(run(false, slot) && slot == 18);
    CHECK(!run(true, slot) && why.find("found 2 (0x12, 0x14)") != std::string::npos);
}

// Starfield's root: the game hands Movie::GetVariable a literal path in r8
// and a stack value in rdx, and that jumps to the root's slot 50; slot 49
// scans its path for a dot before its first call. The caller tests the
// value's type at +0x18 and loads its number at +0x20 after the call; a
// second caller may read only one of them.
void TestRootVariables() {
    std::string why;
    enum Shape { kRight, kTwoDots, kDotAfterCall, kNoPath, kNoReadBack, kTwoLayouts, kSplit, kMisfit, kBranch };
    const auto run = [&](Shape shape, code::RootVariables& out) {
        SynthImage s;
        const std::uint32_t root = ClassOfRets(s, "Root", 60);
        const std::uint32_t path = s.String(shape == kNoPath ? "FadeValue" : "root1.Menu_mc.FadeValue");
        // mov rcx, [rcx+0x18] ; mov rax, [rcx] ; jmp [rax+0x190]
        const std::uint32_t get = s.Function({0x48, 0x8B, 0x49, 0x18, 0x48, 0x8B, 0x01, 0xFF, 0xA0, 0x90, 0x01, 0, 0});
        const auto caller = [&](int typeAt, int numberAt) {
            Asm a{s.Next()};
            a.Bytes({0x4C, 0x8D, 0x05}).Rel32(path);  // lea r8, [rip+path]
            a.Bytes({0x48, 0x8D, 0x54, 0x24, 0x20});   // lea rdx, [rsp+0x20]
            a.Call(get);
            if (typeAt >= 0) a.Bytes({0xF6, 0x44, 0x24, static_cast<std::uint8_t>(0x20 + typeAt), 0x8F});  // test byte [rsp+0x20+typeAt], 0x8F
            if (numberAt >= 0) a.Bytes({0xF2, 0x0F, 0x10, 0x74, 0x24, static_cast<std::uint8_t>(0x20 + numberAt)});  // movsd xmm6, [rsp+0x20+numberAt]
            s.Function(a.Ret().out);
        };
        if (shape == kNoReadBack) caller(-1, -1);
        else if (shape == kSplit) {
            caller(0x18, -1);
            caller(-1, 0x20);
        } else if (shape == kMisfit) {
            caller(0x18, 0x38);
        } else if (shape == kBranch) {
            // A number read back where the type test branches to, after a
            // jump.
            Asm a{s.Next()};
            a.Bytes({0x4C, 0x8D, 0x05}).Rel32(path);              // lea r8, [rip+path]
            a.Bytes({0x48, 0x8D, 0x54, 0x24, 0x20});               // lea rdx, [rsp+0x20]
            a.Call(get);
            a.Bytes({0xF6, 0x44, 0x24, 0x38, 0x8F});               // test byte [rsp+0x38], 0x8F
            a.Bytes({0x75, 0x05});                                 // jne load
            a.Bytes({0x0F, 0x57, 0xF6});                           // xorps xmm6, xmm6
            a.Bytes({0xEB, 0x06});                                 // jmp past the load
            a.Bytes({0xF2, 0x0F, 0x10, 0x74, 0x24, 0x40});         // load: movsd xmm6, [rsp+0x40]
            s.Function(a.Ret().out);
        } else {
            caller(0x18, 0x20);
        }
        if (shape == kTwoLayouts) caller(0x08, 0x10);
        const std::uint32_t helper = s.Function(Asm{s.Next()}.Ret().out);
        // cmp byte [rdx], '.' ; ret
        const std::vector<std::uint8_t> splits = {0x80, 0x3A, 0x2E, 0xC3};
        if (shape == kDotAfterCall) s.Slot(root, 49, s.Function(Asm{s.Next()}.Call(helper).Bytes({0x80, 0x3A, 0x2E, 0xC3}).out));
        else s.Slot(root, 49, s.Function(splits));
        if (shape == kTwoDots) s.Slot(root, 51, s.Function(splits));
        return Find(s, [&](auto& img, auto& an, auto& fail) { return code::FindRootVariables(img, an, "Root", out, fail); }, why);
    };
    code::RootVariables vars;
    CHECK(run(kRight, vars) && vars.getSlot == 50 && vars.setSlot == 49 && vars.typeAt == 0x18 && vars.numberAt == 0x20);
    CHECK(!run(kTwoDots, vars) && why.find("found 2 (0x31, 0x33)") != std::string::npos);
    CHECK(!run(kDotAfterCall, vars) && why.find("found 0") != std::string::npos);
    CHECK(!run(kNoPath, vars) && why.find("found 0") != std::string::npos);
    CHECK(!run(kNoReadBack, vars) && why.find("types at 0 offsets") != std::string::npos);
    CHECK(!run(kTwoLayouts, vars) && why.find("types at 2 offsets") != std::string::npos);
    CHECK(run(kSplit, vars) && vars.typeAt == 0x18 && vars.numberAt == 0x20);
    CHECK(!run(kMisfit, vars) && why.find("is not a GFx::Value's layout") != std::string::npos);
    CHECK(run(kBranch, vars) && vars.typeAt == 0x18 && vars.numberAt == 0x20);
}

void TestCameraFloats() {
    std::string why;
    // Fallout 4's NiCamera: a virtual reads the frustum's six floats at +0x160,
    // and another reads them and stores the world to camera matrix's sixteen at
    // +0x120. `strayRead` also reads the matrix's last float in the first.
    const auto movss = [](Asm& a, std::uint32_t at) {
        a.Bytes({0xF3, 0x0F, 0x10, 0x81, static_cast<std::uint8_t>(at), static_cast<std::uint8_t>(at >> 8), 0, 0});  // movss xmm0, [rcx+at]
    };
    std::uint64_t frustum = 0, worldToCam = 0;
    const auto run = [&](bool strayRead, bool matrix) {
        SynthImage s;
        const std::uint32_t vt = s.Class("NiCamera");
        Asm reads{s.Next()};
        if (strayRead) movss(reads, 0x15C);
        for (std::uint32_t at = 0x160; at < 0x178; at += 4) movss(reads, at);
        s.Slot(vt, 0, s.Function(reads.Ret().out));
        Asm update{s.Next()};
        for (std::uint32_t at = 0x160; at < 0x178; at += 4) movss(update, at);
        if (matrix)
            for (std::uint32_t at = 0x120; at < 0x160; at += 0x10)
                update.Bytes({0x0F, 0x11, 0x81, static_cast<std::uint8_t>(at), static_cast<std::uint8_t>(at >> 8), 0, 0});  // movups [rcx+at], xmm0
        s.Slot(vt, 1, s.Function(update.Ret().out));
        return Find(s, [&](auto& img, auto& an, auto& fail) {
            return code::FindFrustum(img, an, "NiCamera", frustum, fail) &&
                   code::FindWorldToCam(img, an, "NiCamera", frustum, worldToCam, fail);
        }, why);
    };
    CHECK(run(false, true) && frustum == 0x160 && worldToCam == 0x120);
    // A run of seven is some other member next to the frustum; the exact six still decide.
    CHECK(run(true, true) && frustum == 0x160 && worldToCam == 0x120);
    CHECK(!run(false, false) && frustum == 0x160 && why.find("world to camera") != std::string::npos);
}

// FindFrustumPlanes: a NiCamera virtual loading the frustum's six floats at
// +0x160 (left, right, top, bottom, near, far into xmm0 to xmm5), adding left
// to right and top to bottom, and taking right less left, top less bottom and
// far less near. 0: so. 1: near also added to far. 2: far multiplied before
// the subtraction, so it is no longer the frustum's. 3: far less near as AVX
// writes it, vsubss xmm6, xmm5, xmm4. 4: far overwritten by an FMA first. 5:
// far overwritten by a register-to-register movaps store first. 6: the
// projection in a function the virtual tail-jumps to with the camera in rcx.
// 7: the projection in a function the virtual calls with the frustum in r8.
// 8: top less bottom never taken.
void TestFrustumPlanes() {
    std::string why;
    code::FrustumPlanes at;
    const auto run = [&](int shape) {
        SynthImage s;
        const std::uint32_t vt = s.Class("NiCamera");
        Asm p{s.Next()};
        for (std::uint8_t k = 0; k < 6; ++k) {
            if (shape == 7)
                p.Bytes({0xF3, 0x41, 0x0F, 0x10, static_cast<std::uint8_t>(0x40 | (k << 3)), static_cast<std::uint8_t>(4 * k)});  // movss xmmk, [r8+4k]
            else
                p.Bytes({0xF3, 0x0F, 0x10, static_cast<std::uint8_t>(0x81 | (k << 3)), static_cast<std::uint8_t>(0x60 + 4 * k), 0x01, 0, 0});
        }
        p.Bytes({0x0F, 0x28, 0xF0, 0xF3, 0x0F, 0x58, 0xF1});  // movaps xmm6, xmm0; addss xmm6, xmm1
        p.Bytes({0xF3, 0x0F, 0x5C, 0xC8});                    // subss xmm1, xmm0
        p.Bytes({0x0F, 0x28, 0xFA, 0xF3, 0x0F, 0x58, 0xFB});  // movaps xmm7, xmm2; addss xmm7, xmm3
        if (shape != 8) p.Bytes({0xF3, 0x0F, 0x5C, 0xD3});    // subss xmm2, xmm3
        if (shape == 1) p.Bytes({0x44, 0x0F, 0x28, 0xC4, 0xF3, 0x44, 0x0F, 0x58, 0xC5});  // movaps xmm8, xmm4; addss xmm8, xmm5
        if (shape == 2) p.Bytes({0xF3, 0x0F, 0x59, 0xED});  // mulss xmm5, xmm5
        if (shape == 4) p.Bytes({0xC4, 0xE2, 0x79, 0xA9, 0xE8});  // vfmadd213ss xmm5, xmm0, xmm0
        if (shape == 5) p.Bytes({0x0F, 0x29, 0xF5});  // movaps xmm5, xmm6
        if (shape == 3) p.Bytes({0xC5, 0xD2, 0x5C, 0xF4});  // vsubss xmm6, xmm5, xmm4
        else p.Bytes({0xF3, 0x0F, 0x5C, 0xEC});              // subss xmm5, xmm4
        if (shape == 6) {
            const std::uint32_t projection = s.Function(p.Ret().out);
            s.Slot(vt, 0, s.Function(Asm{s.Next()}.Bytes({0xE9}).Rel32(projection).out));  // jmp projection
        } else if (shape == 7) {
            const std::uint32_t projection = s.Function(p.Ret().out);
            Asm v{s.Next()};
            v.Bytes({0x4C, 0x8D, 0x81, 0x60, 0x01, 0x00, 0x00});  // lea r8, [rcx+0x160]
            s.Slot(vt, 0, s.Function(v.Call(projection).Ret().out));
        } else {
            s.Slot(vt, 0, s.Function(p.Ret().out));
        }
        at = {};
        return Find(s, [&](auto& img, auto& an, auto& fail) { return code::FindFrustumPlanes(img, an, "NiCamera", 0x160, at, fail); },
                    why);
    };
    const auto planes = [&] { return at.nearAt == 0x170 && at.rightAt == 0x164 && at.topAt == 0x168; };
    CHECK(run(0) && planes());
    CHECK(!run(1) && why.find("found 0") != std::string::npos);
    CHECK(!run(2) && why.find("found 0") != std::string::npos);
    CHECK(run(3) && planes());
    CHECK(!run(4) && why.find("found 0") != std::string::npos);
    CHECK(!run(5) && why.find("found 0") != std::string::npos);
    CHECK(run(6) && planes());
    CHECK(run(7) && planes());
    CHECK(!run(8) && why.find("found 1 (0x164)") != std::string::npos);
}

// A menu loading its movie the way Fallout 4 does: LoadMovie(manager, menu,
// &menu->movie, "HUDMenu", path, scale mode, alpha, fit).
std::vector<std::uint8_t> MovieLoad(std::uint32_t at, std::uint32_t name, std::uint32_t load, int fit) {
    Asm a{at};
    a.Bytes({0xC7, 0x44, 0x24, 0x28, 0x02, 0x00, 0x00, 0x00});  // mov dword [rsp+0x28], 2
    if (fit >= 0) a.Bytes({0xC6, 0x44, 0x24, 0x38, static_cast<std::uint8_t>(fit)});  // mov byte [rsp+0x38], fit
    a.Bytes({0x4D, 0x8D, 0x46, 0x40});  // lea r8, [r14+0x40]
    a.Bytes({0x4C, 0x8D, 0x0D}).Rel32(name);  // lea r9, [rip+name]
    a.Bytes({0x49, 0x8B, 0xD6});  // mov rdx, r14
    return a.Call(load).Ret().out;
}

void TestMovieLoad() {
    std::string why;
    code::MovieLoad found;
    const auto run = [&](int fit, int other) {
        SynthImage s;
        const std::uint32_t name = s.String("HUDMenu");
        Asm loader{s.Next()};
        const std::uint32_t load = s.Function(loader.Ret().out);
        s.Function(MovieLoad(s.Next(), name, load, fit));
        if (other >= 0) s.Function(MovieLoad(s.Next(), name, load, other));
        return Find(s, [&](auto& img, auto& an, auto& fail) { return code::FindMovieLoad(img, an, "HUDMenu", found, fail); }, why);
    };
    CHECK(run(1, -2) && found.movieAt == 0x40 && !found.stretched);
    CHECK(run(0, -2) && found.movieAt == 0x40 && found.stretched);
    CHECK(run(-1, -2) && found.movieAt == 0x40 && found.stretched);
    // A fit flag that is neither 0 nor 1, or two loads that disagree, is refused.
    CHECK(!run(2, -2) && why.find("fit flag") != std::string::npos);
    CHECK(!run(1, 0) && why.find("found 2") != std::string::npos);
    CHECK(run(1, 1) && !found.stretched);
}

// The image an exe file on disk maps to: the PE file laid out at its section
// RVAs.
struct Mapped {
    std::vector<std::uint8_t> bytes;
    std::uint64_t pointerBase = 0;
};

bool MapImage(const std::string& path, Mapped& out) {
    std::ifstream f(path, std::ios::binary);
    const std::string file((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    const auto u16 = [&](std::size_t o) { std::uint16_t v; std::memcpy(&v, file.data() + o, 2); return v; };
    const auto u32 = [&](std::size_t o) { std::uint32_t v; std::memcpy(&v, file.data() + o, 4); return v; };
    if (file.size() < 0x400 || u16(0) != 0x5A4D) return false;
    const std::uint32_t nt = u32(0x3C), opt = nt + 0x18;
    const std::uint32_t sizeOfImage = u32(opt + 0x38), headers = u32(opt + 0x3C);
    std::memcpy(&out.pointerBase, file.data() + opt + 0x18, 8);
    out.bytes.assign(sizeOfImage, 0);
    std::memcpy(out.bytes.data(), file.data(), headers);
    const std::uint16_t nsec = u16(nt + 6), optSize = u16(nt + 0x14);
    for (std::uint16_t i = 0; i < nsec; ++i) {
        const std::uint32_t sec = opt + optSize + i * 40u;
        const std::uint32_t vsize = u32(sec + 8), rva = u32(sec + 12), rawSize = u32(sec + 16), raw = u32(sec + 20);
        const std::uint32_t n = rawSize < vsize ? rawSize : vsize;
        if (raw + n > file.size() || rva + n > sizeOfImage) return false;
        std::memcpy(out.bytes.data() + rva, file.data() + raw, n);
    }
    return true;
}

// Where a camera stored as `cam` draws world point `p`, through a frustum
// whose right and top are `right` and `top`: x right and y up, -1 to 1 at its
// edges. False behind the eye.
bool CameraNdc(const Transform& cam, Orientation o, double right, double top, const double p[3], double& x, double& y) {
    double f[3], u[3], r[3], d[3];
    Axis(cam.rot, o, 0, f);
    Axis(cam.rot, o, 1, u);
    Axis(cam.rot, o, 2, r);
    for (int i = 0; i < 3; ++i) d[i] = p[i] - cam.t[i];
    const double z = d[0] * f[0] + d[1] * f[1] + d[2] * f[2];
    if (!(z > 0)) return false;
    x = (d[0] * r[0] + d[1] * r[1] + d[2] * r[2]) / z / right;
    y = (d[0] * u[0] + d[1] * u[1] + d[2] * u[2]) / z / top;
    return true;
}

// Fallout 4's first-person pass (first_person_pass.h): drawn from the clean
// eye through a frustum of its own, with its camera turned by PassRotation,
// a point on the clean aim lands where the world's frustum draws the clean
// aim from the drawn view, wider or narrower, at 16:9, 21:9 and 32:9; with no
// head turn the pass is the drawn view; a point of the weapon off the aim
// stays within a hundredth of the screen's width of the world point it covered
// before the turn, and closer than unturned; an aim behind the view turns
// nothing.
void TestFirstPersonPassMath() {
    constexpr double kPi = 3.14159265358979323846;
    for (const Orientation o : {Orientation::AxesInRows, Orientation::AxesInColumns}) {
        const double east[3] = {1, 0, 0}, up[3] = {0, 0, 1};
        Transform clean = CameraFacing(east, up, o), view = clean;
        FromShared({1000, -2000, 170}, {-5, 40, 0}, o, 1.0, clean);
        FromShared({1000, -2000, 170}, {5, 65, 4}, o, 1.0, view);
        double same[3][3];
        CHECK(first_person::PassRotation(clean.rot, clean.rot, o, 1.2, same));
        for (int r = 0; r < 3; ++r)
            for (int c = 0; c < 3; ++c) CHECK_NEAR(same[r][c], clean.rot[r][c], 1e-12);
        double f[3], u[3], rt[3];
        Axis(clean.rot, o, 0, f);
        Axis(clean.rot, o, 1, u);
        Axis(clean.rot, o, 2, rt);
        double aim[3], gun[3];
        for (int i = 0; i < 3; ++i) {
            aim[i] = clean.t[i] + 5000.0 * f[i];
            gun[i] = clean.t[i] + 40.0 * f[i] + 6.0 * rt[i] - 5.0 * u[i];
        }
        // Made-up ratios: the game has not been seen drawing the two at different FOVs. The first is an adjust of -2.061
        // degrees on the arms alone; where fallout-4-headtracking's notes record that adjust, the world took it too.
        for (const double ratio : {std::tan(38.9695 * kPi / 180) / std::tan(40 * kPi / 180), 1.2, 0.7}) {
            // The world point the clean view draws on the gun's pixel.
            double behind[3];
            for (int i = 0; i < 3; ++i) behind[i] = clean.t[i] + 5000.0 * f[i] + (750.0 * rt[i] - 625.0 * u[i]) / ratio;
            for (const double aspect : {16.0 / 9.0, 21.0 / 9.0, 32.0 / 9.0}) {
                const double top = std::tan(40 * kPi / 180) / (16.0 / 9.0), right = top * aspect;
                Transform pass = view;
                CHECK(first_person::PassRotation(clean.rot, view.rot, o, ratio, pass.rot));
                pass.t[0] = clean.t[0], pass.t[1] = clean.t[1], pass.t[2] = clean.t[2];
                double px = 0, py = 0, wx = 0, wy = 0, sx = 0, sy = 0;
                CHECK(CameraNdc(pass, o, right * ratio, top * ratio, aim, px, py) && CameraNdc(view, o, right, top, aim, wx, wy));
                CHECK_NEAR(px, wx, 1e-9);
                CHECK_NEAR(py, wy, 1e-9);
                // Unturned, the pass would put the aim elsewhere: the turn is doing the work.
                CHECK(CameraNdc(view, o, right * ratio, top * ratio, aim, sx, sy) && std::abs(sx - wx) > 0.005);
                CHECK(CameraNdc(pass, o, right * ratio, top * ratio, gun, px, py) && CameraNdc(view, o, right, top, behind, wx, wy));
                CHECK(CameraNdc(view, o, right * ratio, top * ratio, gun, sx, sy));
                CHECK(std::abs(px - wx) < 0.02 && std::abs(py - wy) < 0.02);
                CHECK(std::hypot(px - wx, py - wy) < 0.15 * std::hypot(sx - wx, sy - wy));
            }
        }
        Transform backward = clean;
        FromShared({1000, -2000, 170}, {-5, 220, 0}, o, 1.0, backward);
        double out[3][3] = {};
        CHECK(!first_person::PassRotation(clean.rot, backward.rot, o, 1.2, out));
    }
}

// FindFirstPersonPass on Fallout 4's shape: the caller calls the setup, then
// while a byte is set hands the pass camera the world camera's frustum
// (cmp byte [same], 0; je; mov rdx, [world]; mov rcx, [pass]; add rdx,
// 0x160; call setter). The setup reads the world camera, loads its three
// rotation rows at +0x70 and hands the pass camera to the setter. 0: so. 1:
// rcx and rdx loaded the other way round. 2: no byte test. 3: the setup
// loads two rows. 4: a second function the caller calls also fits. 5: the
// setup stores the rotation back to the world camera.
void TestFirstPersonPassFinder() {
    std::string why;
    code::FirstPersonPass found;
    const auto run = [&](int shape, std::uint32_t& world, std::uint32_t& pass, std::uint32_t& same, std::uint32_t& setup) {
        SynthImage s;
        world = s.Data();
        pass = s.Data();
        same = s.Data();
        const std::uint32_t setter = s.Function(Asm{s.Next()}.Ret().out);
        const auto setupBody = [&](int rowsLoaded) {
            Asm a{s.Next()};
            a.Bytes({0x48, 0x8B, 0x1D}).Rel32(world);  // mov rbx, [rip + world]
            for (int k = 0; k < rowsLoaded; ++k)
                a.Bytes({0x0F, 0x10, static_cast<std::uint8_t>(0x93 + 8 * k), static_cast<std::uint8_t>(0x70 + 0x10 * k), 0, 0, 0});  // movups xmm2+k, [rbx+0x70+0x10k]
            a.Bytes({0x48, 0x8B, 0x05}).Rel32(shape == 5 ? world : pass);  // mov rax, [rip + pass]
            a.Bytes({0xF3, 0x0F, 0x11, 0x50, 0x70});                       // movss [rax+0x70], xmm2
            a.LoadRcx(pass);
            return s.Function(a.Call(setter).Ret().out);
        };
        setup = setupBody(shape == 3 ? 2 : 3);
        const std::uint32_t other = shape == 4 ? setupBody(3) : 0;
        Asm f{s.Next()};
        f.Call(setup);
        if (other) f.Call(other);
        if (shape != 2) f.Bytes({0x80, 0x3D}).Rel32(same - 1).Bytes({0x00});  // cmp byte [rip + same], 0 (rel32 counts the imm8)
        f.Bytes({0x74, 0x1A});  // je past the call
        if (shape == 1) {
            f.LoadRcx(pass);
            f.Bytes({0x48, 0x8B, 0x15}).Rel32(world);  // mov rdx, [rip + world]
        } else {
            f.Bytes({0x48, 0x8B, 0x15}).Rel32(world);  // mov rdx, [rip + world]
            f.LoadRcx(pass);
        }
        f.Bytes({0x48, 0x81, 0xC2, 0x60, 0x01, 0x00, 0x00});  // add rdx, 0x160
        f.Call(setter);
        s.Function(f.Ret().out);
        found = {};
        return Find(s, [&](auto& img, auto& an, auto& fail) { return code::FindFirstPersonPass(img, an, 0x160, 0x70, found, fail); }, why);
    };
    std::uint32_t world = 0, pass = 0, same = 0, setup = 0;
    const auto right = [&] { return found.setup == setup && found.world == world && found.pass == pass && found.sameFrustum == same; };
    CHECK(run(0, world, pass, same, setup) && right());
    CHECK(run(1, world, pass, same, setup) && right());
    CHECK(!run(2, world, pass, same, setup) && why.find("expected one place") != std::string::npos);
    CHECK(!run(3, world, pass, same, setup) && why.find("expected one function") != std::string::npos);
    CHECK(!run(5, world, pass, same, setup) && why.find("expected one function") != std::string::npos);
    CHECK(!run(4, world, pass, same, setup) && why.find("found 2") != std::string::npos);
}

// FindEyePasses on Skyrim's shape. 0: so. 1: a second function queues "Clear Lists". 2: the view has two callers. 3: the
// eye's third float is not beside the others. 4: nothing the view calls sets the arms' camera's frustum. 5: the view
// hands another camera to the function that keeps the views.
void TestEyePasses() {
    std::string why;
    code::EyePasses found, want;
    const auto run = [&](int shape) {
        SynthImage s;
        want = {};
        want.armsEye = s.Data();
        want.armsCamera = s.Data();
        want.viewState = s.Data();
        want.viewsAt = 0xB8;
        want.viewBytes = 0x290;
        const std::uint32_t world = s.Data(), text = s.String("Clear Lists");
        want.update = s.Function(Asm{s.Next()}.Ret().out);
        Asm frustum{s.Next()};
        frustum.Bytes({0x0F, 0x11, 0x81, 0x50, 0x01, 0x00, 0x00});  // movups [rcx + 0x150], xmm0
        want.setFrustum = s.Function(frustum.Call(want.update).Ret().out);
        Asm arms{s.Next()};
        const std::uint32_t setsArms = s.Function(arms.LoadRcx(shape == 4 ? world : want.armsCamera).Call(want.setFrustum).Ret().out);
        Asm eye{s.Next()};
        for (std::uint32_t k = 0; k < 3; ++k) {
            eye.LoadFloat(want.armsEye + (shape == 3 && k == 2 ? 12 : k * 4));
            eye.Bytes({0x48, 0x8B, 0x05}).Rel32(want.armsCamera);                               // mov rax, [rip + armsCamera]
            eye.Bytes({0xF3, 0x0F, 0x11, 0x80, static_cast<std::uint8_t>(0xA0 + k * 4), 0, 0, 0});  // movss [rax + 0xA0 + 4k], xmm0
        }
        const std::uint32_t putsEye = s.Function(eye.Ret().out);
        Asm keep{s.Next()};
        keep.Bytes({0x48, 0x8D, 0x81, 0xB8, 0x00, 0x00, 0x00});  // lea rax, [rcx + 0xB8]
        keep.Bytes({0x48, 0x69, 0xC2, 0x90, 0x02, 0x00, 0x00});  // imul rax, rdx, 0x290
        const std::uint32_t keeps = s.Function(keep.Ret().out);
        Asm view{s.Next()};
        view.LeaRcx(text).Call(setsArms).LeaRcx(want.viewState);
        view.Bytes({0x48, 0x8B, 0x15}).Rel32(shape == 5 ? world : want.armsCamera);  // mov rdx, [rip + camera]
        want.view = s.Function(view.Call(keeps).Ret().out);
        Asm draw{s.Next()};
        want.draw = s.Function(draw.Call(putsEye).Call(want.view).Ret().out);
        if (shape == 1) {
            Asm other{s.Next()};
            s.Function(other.LeaRcx(text).Ret().out);
        }
        if (shape == 2) {
            Asm other{s.Next()};
            s.Function(other.Call(want.view).Ret().out);
        }
        found = {};
        return Find(s, [&](auto& img, auto& an, auto& fail) { return code::FindEyePasses(img, an, 0x150, 0xA0, found, fail); }, why);
    };
    CHECK(run(0));
    CHECK(found.draw == want.draw && found.view == want.view && found.armsEye == want.armsEye && found.armsCamera == want.armsCamera);
    CHECK(found.frame == want.draw && !found.begin);
    CHECK(found.setFrustum == want.setFrustum && found.update == want.update);
    CHECK(found.viewState == want.viewState && found.viewsAt == want.viewsAt && found.viewBytes == want.viewBytes);
    CHECK(!run(1) && why.find("queues") != std::string::npos);
    CHECK(!run(2) && why.find("one caller") != std::string::npos);
    CHECK(!run(3) && why.find("static eye") != std::string::npos);
    CHECK(!run(4) && why.find("frustum for the arms' camera") != std::string::npos);
    CHECK(!run(5) && why.find("keeps the arms' camera's view") != std::string::npos);
}

// FindEyePasses on Fallout 4's shape, whose view is begun and drawn by two functions of a frame that queues
// "CopyMainToMenuBG". 0: so. 1: nothing in the frame sets the world's camera. 2: the function before the copy draws no
// arms. 3: the arms' eye is not three floats in a row. 4: a second place queues the copy. 5: what follows the drawing uses no image
// effects. 6: two functions that do follow it.
void TestEyePassesInTwo() {
    std::string why;
    code::EyePasses found, want;
    const auto run = [&](int shape) {
        SynthImage s;
        want = {};
        code::FirstPersonPass arms;
        arms.world = s.Data(), arms.pass = want.armsCamera = s.Data();
        want.armsEye = s.Data(), want.viewState = s.Data();
        want.viewsAt = 0x140, want.viewBytes = 0x250;
        const std::uint32_t text = s.String("CopyMainToMenuBG");
        const std::uint32_t other = s.Function(Asm{s.Next()}.Ret().out);
        want.update = s.Function(Asm{s.Next()}.Ret().out);
        want.setFrustum = s.Function(Asm{s.Next()}.Call(want.update).Ret().out);
        Asm setup{s.Next()};
        setup.Call(other);
        for (std::uint32_t k = 0; k < 3; ++k) {
            setup.LoadFloat(want.armsEye + (shape == 3 && k == 2 ? 12 : k * 4));
            setup.Bytes({0xF3, 0x0F, 0x11, 0x80, static_cast<std::uint8_t>(0xA0 + k * 4), 0, 0, 0});  // movss [rax + 0xA0 + 4k], xmm0
        }
        arms.setup = s.Function(setup.LoadRcx(arms.world).Call(want.setFrustum).Ret().out);
        Asm keep{s.Next()};
        keep.Bytes({0x48, 0x8D, 0xB1, 0x40, 0x01, 0x00, 0x00});  // lea rsi, [rcx + 0x140]
        keep.Bytes({0x48, 0x69, 0xC8, 0x50, 0x02, 0x00, 0x00});  // imul rcx, rax, 0x250
        const std::uint32_t keeps = s.Function(keep.Ret().out);
        Asm passes{s.Next()};
        passes.Call(shape == 2 ? other : arms.setup).Bytes({0x48, 0x8B, 0x15}).Rel32(arms.pass);  // mov rdx, [rip + pass]
        const std::uint32_t prepares = s.Function(passes.LeaRcx(want.viewState).Call(keeps).Ret().out);
        want.begin = s.Function(Asm{s.Next()}.LoadRcx(shape == 1 ? arms.pass : arms.world).Call(want.setFrustum).Ret().out);
        want.draw = want.view = s.Function(Asm{s.Next()}.Call(prepares).Ret().out);
        const std::uint32_t effects = s.Data();
        const auto uses = [&](std::uint32_t global) { return s.Function(Asm{s.Next()}.Bytes({0x33, 0xD2}).LoadRcx(global).Ret().out); };
        const std::uint32_t effect = s.Function(Asm{s.Next()}.LoadRcx(effects).Ret().out), menus = uses(effects);
        want.finish = uses(shape == 5 ? want.viewState : effects);
        const std::uint32_t second = shape == 6 ? uses(effects) : other;
        const std::uint32_t menuOnly = s.Function(Asm{s.Next()}.Call(want.begin).Call(effect).Call(want.finish).Call(second).Ret().out);
        want.frame = s.Function(Asm{s.Next()}.Call(menuOnly).Call(want.begin).Call(want.draw).LeaRcx(text).Call(other).Call(effect).Call(effect)
                                    .Call(want.finish).Call(second).Call(menus).Call(menuOnly).Ret().out);
        if (shape == 4) s.Function(Asm{s.Next()}.LeaRcx(text).Ret().out);
        found = {};
        return Find(s, [&](auto& img, auto& an, auto& fail) { return code::FindEyePasses(img, an, arms, 0xA0, found, fail); }, why);
    };
    CHECK(run(0));
    CHECK(found.frame == want.frame && found.begin == want.begin && found.draw == want.draw && found.view == want.view);
    CHECK(found.armsEye == want.armsEye && found.armsCamera == want.armsCamera && found.setFrustum == want.setFrustum && found.update == want.update);
    CHECK(found.viewState == want.viewState && found.viewsAt == want.viewsAt && found.viewBytes == want.viewBytes);
    CHECK(!run(1) && why.find("set the world's camera") != std::string::npos);
    CHECK(!run(2) && why.find("does not set the arms' camera up") != std::string::npos);
    CHECK(!run(3) && why.find("arms' eye") != std::string::npos);
    CHECK(!run(4) && why.find("one place that queues") != std::string::npos);
    CHECK(!run(5) && why.find("to the back buffer, found 0") != std::string::npos);
    CHECK(!run(6) && why.find("to the back buffer, found 2") != std::string::npos);
    CHECK(run(0) && found.finish == want.finish);
}

// FindKeptPictures on Fallout 4's shape. 0: so. 1: the pictures it reads are no pair. 2: it looks up no target. 3: nor the place
// of one.
void TestKeptPictures() {
    std::string why;
    code::History found;
    std::uint32_t targets = 0, renderer = 0;
    const auto run = [&](int shape) {
        SynthImage s;
        targets = s.Data(), renderer = s.Data();
        const std::uint32_t vtable = s.Class("ImageSpaceEffectTemporalAA");
        s.String("room for the fourth slot");
        const std::uint32_t takes = s.Function(Asm{s.Next()}.Bytes({0x89, 0x51, 0x10}).Ret().out);  // mov [rcx + 0x10], edx
        const std::uint32_t none = s.Function(Asm{s.Next()}.Ret().out);
        Asm setup{s.Next()};
        for (const int id : {0x3A, shape == 1 ? 0x40 : 0x3B, 0x1E}) setup.Bytes({0xBA, static_cast<std::uint8_t>(id), 0, 0, 0}).Call(takes);  // mov edx, id
        setup.Bytes({0xBA, 0x1F, 0, 0, 0}).Call(none);
        const std::uint32_t sets = s.Function(setup.Ret().out);
        const std::uint32_t place = s.Function(Asm{s.Next()}.Bytes({0x48, 0x63, 0xC2, 0x8B, 0x84, 0x81, 0xF4, 0x0D, 0, 0}).Ret().out);  // movsxd rax, edx; mov eax, [rcx + rax*4 + 0xDF4]
        Asm draws{s.Next()};
        draws.LeaRcx(renderer).Call(shape == 3 ? none : place).LeaRcx(targets);
        if (shape != 2) draws.Bytes({0x48, 0x8B, 0x0C, 0xC1});  // mov rcx, [rcx + rax*8]
        const std::uint32_t effect = s.Function(draws.Ret().out);
        for (const int slot : {0, 1, 2}) s.Slot(vtable, slot, slot == 1 ? effect : none);
        s.Slot(vtable, 3, sets);
        const std::uint32_t view = s.Function(Asm{s.Next()}.Call(none).Ret().out);
        found = {};
        return Find(s, [&](auto& img, auto& an, auto& fail) { return code::FindKeptPictures(img, an, view, found, fail); }, why);
    };
    CHECK(run(0));
    CHECK((found.targets == std::set<std::uint32_t>{0x3A, 0x3B}) && found.flips.empty() && !found.draw);
    CHECK(found.table == targets && found.readAt == 8 && !found.depthBytes && found.places == renderer + 0xDF4);
    CHECK(!run(1) && why.find("one pair of targets") != std::string::npos);
    CHECK(!run(2) && why.find("look one target up") != std::string::npos);
    CHECK(!run(3) && why.find("look one target's place up") != std::string::npos);
}

// FindHistory on Skyrim's shape: what swaps two pairs, by the dword at 0x34 or 0x38. 0: so. 1: nothing turns. 2: two
// functions do. 3: it is out of the view's reach.
void TestHistory() {
    std::string why;
    code::History found;
    std::uint32_t draw = 0, table = 0;
    const auto run = [&](int shape) {
        SynthImage s;
        table = s.Data();
        const auto swaps = [&] {
            Asm a{s.Next()};
            a.Bytes({0xB8, 0x38, 0, 0, 0, 0xBE, 0x34, 0, 0, 0});  // mov eax, 0x38; mov esi, 0x34
            a.Bytes({0x0F, 0x44, 0xF0, 0x48, 0x01, 0xCE});        // cmove esi, eax; add rsi, rcx
            a.Bytes({0xB8, static_cast<std::uint8_t>(shape == 1 ? 9 : 1), 0, 0, 0, 0x2B, 0x06, 0x89, 0x06});  // mov eax, 1; sub eax, [rsi]; mov [rsi], eax
            a.Bytes({0xB9, 0x52, 0, 0, 0, 0x2B, 0x0E});           // mov ecx, 0x52; sub ecx, [rsi]
            a.Bytes({0xBA, 0x54, 0, 0, 0, 0x2B, 0x16});           // mov edx, 0x54; sub edx, [rsi]
            a.Bytes({0x48, 0x8D, 0x3D}).Rel32(table);             // lea rdi, [rip + table]
            a.Bytes({0x48, 0x8B, 0x84, 0xCF, 0x70, 0x0A, 0, 0});  // mov rax, [rdi + rcx*8 + 0xA70]
            a.Bytes({0x48, 0x69, 0xC8, 0x98, 0, 0, 0});           // imul rcx, rax, 0x98
            a.Bytes({0x48, 0x8B, 0x84, 0x39, 0xA0, 0x20, 0, 0});  // mov rax, [rcx + rdi + 0x20A0]
            return s.Function(a.Ret().out);
        };
        draw = swaps();
        const std::uint32_t second = shape == 2 ? swaps() : draw;
        std::uint32_t effects = s.Function(Asm{s.Next()}.Call(draw).Call(second).Ret().out);
        for (int deeper = 0; shape == 3 && deeper < 4; ++deeper) effects = s.Function(Asm{s.Next()}.Call(effects).Ret().out);
        const std::uint32_t view = s.Function(Asm{s.Next()}.Call(effects).Ret().out);
        found = {};
        return Find(s, [&](auto& img, auto& an, auto& fail) { return code::FindHistory(img, an, view, found, fail); }, why);
    };
    CHECK(run(0));
    CHECK(found.draw == draw && found.table == table && found.readAt == 0xA70 && found.depthAt == 0x20A0 && found.depthBytes == 0x98);
    CHECK((found.flips == std::set<std::uint32_t>{0x34, 0x38}));
    CHECK((found.targets == std::set<std::uint32_t>{0x51, 0x52, 0x53, 0x54}));
    CHECK(!run(1) && why.find("found 0") != std::string::npos);
    CHECK(!run(2) && why.find("found 2") != std::string::npos);
    CHECK(!run(3) && why.find("found 0") != std::string::npos);
}

// FindLightTiles on Fallout 4's shape. 0: so. 1: another function sets tiled lighting up too. 2: its tiles are larger. 3: one buffer is
// not kept. 4: the two are let go of by two functions.
void TestLightTiles() {
    std::string why;
    code::LightTiles found, want;
    const auto run = [&](int shape) {
        SynthImage s;
        want = {};
        want.renderer = s.Data(), want.buffers = {{s.Data(), 0x200}, {s.Data(), 8}};
        const std::uint32_t lights = s.Data(), name = s.String("DFTiledLighting");
        want.make = s.Function(Asm{s.Next()}.Ret().out), want.release = s.Function(Asm{s.Next()}.Ret().out);
        const std::uint32_t other = s.Function(Asm{s.Next()}.Ret().out);
        Asm a{s.Next()};
        const std::uint8_t shift = shape == 2 ? 4 : 3;
        a.Bytes({0xC1, 0xE8, shift, 0xC1, 0xE8, shift});         // shr eax, 3, twice
        a.Bytes({0x48, 0x8D, 0x15}).Rel32(name).Call(other);     // lea rdx, [rip + name]
        // The lights themselves are as many whatever the size.
        a.LeaRcx(want.renderer).Bytes({0x41, 0xB8, 0x71, 2, 0, 0, 0xBA, 0x30, 0, 0, 0}).Call(want.make);  // mov r8d, 0x271; mov edx, 0x30
        a.Bytes({0x48, 0x89, 0x05}).Rel32(lights);               // mov [rip + lights], rax
        for (const code::LightTiles::Buffer& b : want.buffers) {
            a.LeaRcx(want.renderer).Bytes({0x44, 0x8B, 0xC3, 0xBA, static_cast<std::uint8_t>(b.bytes), static_cast<std::uint8_t>(b.bytes >> 8), 0, 0}).Call(want.make);  // mov r8d, ebx; mov edx, bytes
            if (shape != 3 || b.bytes != 8) a.Bytes({0x48, 0x89, 0x05}).Rel32(b.at);
        }
        s.Function(a.Ret().out);
        Asm frees{s.Next()};
        for (const code::LightTiles::Buffer& b : want.buffers)
            frees.Bytes({0x48, 0x8B, 0x15}).Rel32(b.at).LeaRcx(want.renderer).Call(shape == 4 && b.bytes == 8 ? other : want.release);  // mov rdx, [rip + b]
        s.Function(frees.Ret().out);
        if (shape == 1) s.Function(Asm{s.Next()}.Bytes({0x48, 0x8D, 0x15}).Rel32(name).Ret().out);
        return Find(s, [&](auto& img, auto& an, auto& fail) { return code::FindLightTiles(img, an, found, fail); }, why);
    };
    CHECK(run(0));
    CHECK(found.renderer == want.renderer && found.make == want.make && found.release == want.release && found.buffers == want.buffers);
    CHECK(!run(1) && why.find("found 2") != std::string::npos);
    CHECK(!run(2) && why.find("8 pixels") != std::string::npos);
    CHECK(!run(3) && why.find("found 1") != std::string::npos);
    CHECK(!run(4) && why.find("found 2") != std::string::npos);
}

// FindLightGrids on Skyrim's shape: what makes both hands a third function the renderer and a number. 0: so. 1: the second
// grid is made nowhere. 2: the first one is made in two places. 3: they would be outside the game's data.
void TestLightGrids() {
    std::string why;
    std::array<std::uint32_t, 2> found{};
    std::uint32_t renderer = 0;
    const auto run = [&](int shape) {
        SynthImage s;
        renderer = s.Data();
        const std::uint32_t first = s.String("VOLUMETRIC_LIGHTING_ACCUMULATION"), second = s.String("VOLUMETRIC_LIGHTING_ACCUMULATION_COPY");
        Asm entry{s.Next()};
        entry.Bytes({0x89, 0xD7, 0x48, 0xC1, 0xE7, 0x05, 0x48, 0x01, 0xCF});  // mov edi, edx; shl rdi, 5; add rdi, rcx
        const std::uint8_t high = shape == 3 ? 0x27 : 0x07;
        entry.Bytes({0x4C, 0x8D, 0x8F, 0x78, high, 0, 0});  // lea r9, [rdi + 0x778]
        entry.Bytes({0x4C, 0x8D, 0x8F, 0x88, high, 0, 0});  // lea r9, [rdi + 0x788]
        const std::uint32_t makes = s.Function(entry.Ret().out);
        const auto make = [&](bool copy) {
            Asm a{s.Next()};
            a.Bytes({0x4C, 0x8D, 0x05}).Rel32(first).Bytes({0x33, 0xD2}).LeaRcx(renderer).Call(makes);  // lea r8, [rip + first]; xor edx, edx
            if (copy) a.Bytes({0x4C, 0x8D, 0x05}).Rel32(second).LeaRcx(renderer).Bytes({0xBA, 1, 0, 0, 0}).Call(makes);  // ...; mov edx, 1
            s.Function(a.Ret().out);
        };
        make(shape != 1);
        if (shape == 2) {
            renderer += 0x100;
            make(false);
        }
        return Find(s, [&](auto& img, auto& an, auto& fail) { return code::FindLightGrids(img, an, found, fail); }, why);
    };
    CHECK(run(0));
    CHECK(found[0] == renderer + 0x778 && found[1] == renderer + 0x798);
    CHECK(!run(1) && why.find("COPY, found 0") != std::string::npos);
    CHECK(!run(2) && why.find("found 2") != std::string::npos);
    CHECK(!run(3) && why.find("outside") != std::string::npos);
}

// FindScreenSize on Skyrim's shape. 0: so. 1: what resizes the back buffers has Direct3D let go of nothing. 2: the
// window's size is not two dwords beside each other. 3: the resize hands its targets on, and the frame calls something else
// after it has put the size, both as in Fallout 4. 5: the frame puts no size anywhere.
void TestScreenSize() {
    std::string why;
    code::ScreenSize found, want;
    const auto run = [&](int shape) {
        SynthImage s;
        want = {};
        want.size = s.Data();
        want.swapAt = 0x70, want.windowAt = 0x68;
        const std::uint32_t puts = s.Function(Asm{s.Next()}.Ret().out), draw = s.Function(Asm{s.Next()}.Ret().out);
        Asm resize{s.Next()};
        resize.Bytes({0x4A, 0x83, 0xBC, 0xF1, 0x70, 0, 0, 0, 0});                                   // cmp qword [rcx + r14*8 + 0x70], 0
        resize.Bytes({0x42, 0x3B, 0x44, 0xF7, 0x68});                                               // cmp eax, [rdi + r14*8 + 0x68]
        resize.Bytes({0x42, 0x3B, 0x44, 0xF7, static_cast<std::uint8_t>(shape == 2 ? 0x74 : 0x6C)});  // cmp eax, [rdi + r14*8 + 0x6C]
        if (shape != 1) resize.Bytes({0xFF, 0x90, 0x70, 0x03, 0, 0, 0xFF, 0x90, 0x78, 0x03, 0, 0});  // call [rax + 0x370]; call [rax + 0x378]
        if (shape != 3) {
            want.targetsAt = 0xA70, want.targets = 0x74;
            resize.Bytes({0xBE, 0x74, 0, 0, 0}).Bytes({0x48, 0x8D, 0x9F, 0x70, 0x0A, 0, 0});  // mov esi, 0x74; lea rbx, [rdi + 0xA70]
            resize.Bytes({0x48, 0x83, 0xC3, 0x30, 0x48, 0x83, 0xEE, 0x01, 0x75, 0xF6});       // add rbx, 0x30; sub rsi, 1; jne
            want.keptAt = 0x2018, want.kept = 12 * 0x98 / 8 + (shape == 4 ? 0 : 8);
            resize.Bytes({0x48, 0x39, 0xAF, 0x18, 0x20, 0, 0, 0x74, 0x14});             // cmp [rdi + 0x2018], rbp; je
            resize.Bytes({0x83, 0xFD, 0x0C, 0x73, 0x0F});                               // cmp ebp, 12; jae
            resize.Bytes({0x8B, 0xC5, 0x48, 0x69, 0xD8, 0x98, 0, 0, 0});                // mov eax, ebp; imul rbx, rax, 0x98
            resize.Bytes({0xBE, 8, 0, 0, 0, 0x48, 0x83, 0xC3, 0x08, 0x48, 0x83, 0xEE, 0x01});  // the same by 8, which is no target's
        }
        want.resize = s.Function(resize.Bytes({0xFF, 0x50, 0x68}).Ret().out);                       // call [rax + 0x68]
        // shl r15, 6; add r15, r14; lea r9, [r15 + 0x2738], and for shape 4 without the shift.
        Asm cube{s.Next()};
        if (shape != 4) cube.Bytes({0x49, 0xC1, 0xE7, 0x06});
        s.Function(cube.Bytes({0x4D, 0x03, 0xFE, 0x4D, 0x8D, 0x8F, 0x38, 0x27, 0, 0}).Ret().out);
        Asm frame{s.Next()};
        frame.Call(want.resize);
        if (shape != 5) frame.LeaRcx(want.size);
        frame.Call(puts);
        if (shape == 3) frame.Bytes({0x48, 0x8B, 0xCD}).Call(puts);  // mov rcx, rbp
        want.frame = s.Function(frame.Ret().out);
        s.Function(Asm{s.Next()}.Call(want.frame).Call(draw).Ret().out);
        found = {};
        return Find(s, [&](auto& img, auto& an, auto& fail) { return code::FindScreenSize(img, an, draw, found, fail); }, why);
    };
    CHECK(run(0));
    CHECK(found.frame == want.frame && found.resize == want.resize && found.size == want.size);
    CHECK(found.swapAt == want.swapAt && found.windowAt == want.windowAt);
    CHECK(found.targetsAt == want.targetsAt && found.targets == want.targets);
    CHECK(found.keptAt == want.keptAt && found.kept == want.kept);
    CHECK(run(4) && found.kept == 12 * 0x98 / 8);
    CHECK(!run(1) && why.find("found 0") != std::string::npos);
    CHECK(!run(2) && why.find("keeps its window's size") != std::string::npos);
    CHECK(run(3) && found.size == want.size && found.targets == 0 && found.kept == 0);
    CHECK(!run(5) && why.find("the size that is drawn at") != std::string::npos);
}

// FindDrawSignals on Skyrim's shape. 0: so. 1: nothing marks the thread, as in Fallout 4. 2: the drawing sets no event. 3: two
// functions do. 4: the one that would looks its event up by another number.
void TestDrawSignals() {
    std::string why;
    code::DrawSignals found, want;
    const auto run = [&](int shape) {
        SynthImage s;
        want = {};
        const std::uint32_t imported = s.Data(), mask = s.Data();
        const auto sets = [&](std::uint8_t pad) {
            Asm a{s.Next()};
            a.Bytes({0x44, 0x8B, 0xC9, 0x8B, 0xD0});                                                       // mov r9d, ecx; mov edx, eax
            a.Bytes({0x48, 0x8B, 0x0C, static_cast<std::uint8_t>(0xD2), 0x48, 0x8B, 0x49, pad});            // mov rcx, [rdx + rdx * 8]; mov rcx, [rcx + pad]
            if (shape == 4) a.Bytes({0x48, 0x8B, 0x0C, 0xD1});                                             // mov rcx, [rcx + rdx * 8]
            else a.Bytes({0x4A, 0x8B, 0x0C, 0xC9});                                                        // mov rcx, [rcx + r9 * 8]
            return s.Function(a.Bytes({0x48, 0xFF, 0x25}).Rel32(imported).Ret().out);                      // jmp [rip + imported]
        };
        want.signal = sets(8);
        const std::uint32_t second = shape == 3 ? sets(0x10) : want.signal;
        Asm marks{s.Next()};
        marks.Bytes({0x84, 0xC9});                                                                         // test cl, cl
        if (shape != 1) marks.Bytes({0xF0, 0x0F, 0xB1, 0x0D}).Rel32(mask);                                 // lock cmpxchg [rip + mask], ecx
        const std::uint32_t marker = s.Function(marks.Ret().out);
        want.safe = shape == 1 ? 0 : marker;
        Asm world{s.Next()};
        if (shape != 2) world.Bytes({0xB9, 7, 0, 0, 0}).Call(want.signal).Call(second);
        const std::uint32_t inner = s.Function(world.Bytes({0x33, 0xC9}).Call(marker).Ret().out);
        const std::uint32_t draw = s.Function(Asm{s.Next()}.Call(inner).Ret().out);
        found = {};
        return Find(s, [&](auto& img, auto& an, auto& fail) { return code::FindDrawSignals(img, an, draw, found, fail); }, why);
    };
    for (const int shape : {0, 1}) CHECK(run(shape) && found.signal == want.signal && found.safe == want.safe);
    CHECK(!run(2) && why.find("found 0") != std::string::npos);
    CHECK(!run(3) && why.find("found 2") != std::string::npos);
    CHECK(!run(4) && why.find("found 0") != std::string::npos);
}

// FindSightLists, FindSearch and FindHudCalls on Fallout 4's shape. 0: so. 1: the lists are only handed out. 2: nothing else reads
// the camera as the search does. 3: the HUD is called by two places only. 4: what reads the camera leaves its far plane out.
void TestOneSearchForBothEyes() {
    std::string why;
    code::SightLists lists, wantLists;
    code::HudCalls hud, wantHud;
    std::uint32_t search = 0, wantSearch = 0;
    enum Of { kLists, kSearch, kHud };
    const auto run = [&](Of of, int shape) {
        SynthImage s;
        std::array<std::uint32_t, 3> list, count;
        for (int i = 0; i < 3; ++i) list[i] = s.Data(), count[i] = s.Data();
        const std::uint32_t other = s.Function(Asm{s.Next()}.Ret().out);
        Asm makes{s.Next()}, frees{s.Next()};
        for (const std::uint32_t g : list) makes.Bytes({0x48, 0x89, 0x3D}).Rel32(g);  // mov [rip + g], rdi
        const std::uint32_t made = s.Function(makes.Ret().out);
        frees.at = s.Next();
        for (int i = 0; i < 3; ++i) {
            frees.Bytes({0x89, 0x05}).Rel32(count[i]);                                 // mov [rip + count], eax
            if (shape != 1) frees.Call(other);
            frees.Bytes({0x48, 0x89, 0x1D}).Rel32(list[i]);                            // mov [rip + g], rbx
        }
        wantLists = {s.Function(frees.Ret().out), {list.begin(), list.end()}, {count.begin(), count.end()}};
        const std::uint32_t begin = s.Function(Asm{s.Next()}.Call(other).Call(made).Ret().out);
        Asm reads{s.Next()};
        for (const int at : {0x170, 0x174, 0xA0, 0xA4, 0xA8}) reads.Bytes({0xF3, 0x0F, 0x10, 0x89, static_cast<std::uint8_t>(at), static_cast<std::uint8_t>(at >> 8), 0, 0});  // movss xmm1, [rcx + at]
        if (shape == 4) reads.out[4] = 0x78;
        const std::uint32_t reader = s.Function(reads.Bytes({0x0F, 0x10, 0x81, 0x60, 1, 0, 0}).Ret().out);  // movups xmm0, [rcx + 0x160]
        const std::uint32_t searches = s.Function(Asm{s.Next()}.Call(reader).Ret().out);
        const std::uint32_t draw = s.Function(Asm{s.Next()}.Call(searches).Ret().out);
        wantSearch = s.Function(Asm{s.Next()}.Call(shape == 2 ? other : reader).Ret().out);
        Asm finish{s.Next()};
        wantHud = {{s.Data(), s.Data(), s.Data()}, s.Data()};
        const auto calls = [&](std::uint32_t at) { finish.Bytes({0xFF, 0x15}).Rel32(at); };  // call [rip + at]
        finish.Call(other);
        calls(wantHud.at[0]);
        finish.Bytes({0xB9, 1, 0, 0, 0});  // mov ecx, 1
        calls(wantHud.at[1]);
        finish.Bytes({0x8B, 0x0D}).Rel32(wantHud.target);  // mov ecx, [rip + target]
        calls(wantHud.at[shape == 3 ? 0 : 2]);
        finish.Bytes({0xB9, 1, 0, 0, 0});
        calls(wantHud.at[1]);
        const std::uint32_t finishes = s.Function(finish.Ret().out);
        return Find(s, [&](auto& img, auto& an, auto& fail) {
            return of == kLists    ? code::FindSightLists(img, an, begin, lists, fail)
                   : of == kSearch ? code::FindSearch(img, an, draw, 0x160, 0xA0, search, fail)
                                   : code::FindHudCalls(img, an, finishes, hud, fail);
        }, why);
    };
    CHECK(run(kLists, 0) && lists.release == wantLists.release && lists.lists == wantLists.lists && lists.counts == wantLists.counts);
    CHECK(!run(kLists, 1) && why.find("found 0") != std::string::npos);
    CHECK(run(kSearch, 0) && search == wantSearch);
    CHECK(!run(kSearch, 2) && why.find("found 0") != std::string::npos);
    CHECK(!run(kSearch, 4) && why.find("found 0") != std::string::npos);
    CHECK(run(kHud, 0) && hud.at == wantHud.at && hud.target == wantHud.target);
    CHECK(!run(kHud, 3) && why.find("found 2") != std::string::npos);
}

// FindSightTeller on Fallout 4's shape. 0: so, jumped to. 1: called. 2: it answers one kind of asker only. 3: what goes through the
// lists does not reach it. 4: another function answers through a second kind of asker too.
void TestSightTeller() {
    std::string why;
    std::uint32_t found = 0, want = 0;
    const auto run = [&](int shape) {
        SynthImage s;
        code::SightLists lists;
        lists.lists = {s.Data()}, lists.counts = {s.Data()};
        const std::uint32_t other = s.Function(Asm{s.Next()}.Ret().out);
        const auto teller = [&](int kinds) {
            Asm a{s.Next()};
            for (int i = 0; i < kinds; ++i) {
                a.Call(other).Bytes({0x4D, 0x85, 0xC0, 0x49, 0x8B, 0xCF});  // test r8, r8; mov rcx, r15
                a.Bytes({0x0F, 0x95, 0xC2, 0x41, 0xFF, 0xD6});              // setne dl; call r14
            }
            return s.Function(a.Ret().out);
        };
        want = teller(shape == 2 ? 1 : 2);
        Asm goes{s.Next()};
        goes.Bytes({0x8B, 0x05}).Rel32(*lists.counts.begin()).Call(other);  // mov eax, [rip + count]
        if (shape == 1) goes.Call(want).Ret();
        else if (shape != 3) goes.Bytes({0xE9}).Rel32(want);
        else goes.Ret();
        s.Function(goes.out);
        if (shape == 4) {
            const std::uint32_t second = teller(2);
            s.Function(Asm{s.Next()}.LoadRcx(*lists.lists.begin()).Call(second).Ret().out);
        }
        return Find(s, [&](auto& img, auto& an, auto& fail) { return code::FindSightTeller(img, an, lists, found, fail); }, why);
    };
    CHECK(run(0) && found == want);
    CHECK(run(1) && found == want);
    CHECK(!run(2) && why.find("found 0") != std::string::npos);
    CHECK(!run(3) && why.find("found 0") != std::string::npos);
    CHECK(!run(4) && why.find("found 2") != std::string::npos);
}

// FindMovieViews on Skyrim's shape, and on Fallout 4's menu for shape 1. 2: no virtual copies the viewport out. 3: a menu calls
// two of the movie's virtuals by themselves. 4: nothing refers to the movie's vtable. 5: two places take the pointer's bounds. 6: Fallout 4's pointer, of
// whole numbers. 7: the same, with two that are told of it.
void TestMovieViews() {
    std::string why;
    code::MovieViews found, want;
    const auto run = [&](int shape) {
        SynthImage s;
        want = {};
        const std::uint32_t menu = ClassOfRets(s, "IMenu", 8), movie = ClassOfRets(s, "Movie", 48), cursor = ClassOfRets(s, "CursorMenu", 8);
        want.cursor = s.Data(), want.cursorAt = shape == 5 ? 0 : 4;
        Asm copies{s.Next()};
        copies.Bytes({0x0F, 0x10, 0x41, 0x78, 0x0F, 0x11, 0x02});                                      // movups xmm0, [rcx + 0x78]; movups [rdx], xmm0
        copies.Bytes({0x0F, 0x10, 0x89, 0x88, 0, 0, 0, 0x0F, 0x11, 0x4A, 0x10});                       // ... 0x88, 0x10
        copies.Bytes({0x0F, 0x10, 0x81, static_cast<std::uint8_t>(shape == 2 ? 0xA8 : 0x98), 0, 0, 0, 0x0F, 0x11, 0x42, 0x20});  // ... 0x98, 0x20
        copies.Bytes({0x8B, 0x81, 0xA8, 0, 0, 0, 0x89, 0x42, 0x30});                                   // mov eax, [rcx + 0xA8]; mov [rdx + 0x30], eax
        want.get = s.Function(copies.Ret().out);
        want.set = s.Function(Asm{s.Next()}.Bytes({0x33, 0xC0}).Ret().out);
        want.shown = s.Function(Asm{s.Next()}.Bytes({0x33, 0xC9}).Ret().out);
        s.Slot(movie, 25, want.set), s.Slot(movie, 26, want.get), s.Slot(movie, shape == 1 ? 24 : 38, want.shown);
        if (shape != 4) s.Function(Asm{s.Next()}.Bytes({0x48, 0x8D, 0x05}).Rel32(movie).Ret().out);     // lea rax, [rip + movie]
        const auto shows = [&](std::uint8_t slot) {
            Asm a{s.Next()};
            a.Bytes({0x48, 0x8B, 0x49, 0x10, 0x48, 0x85, 0xC9, 0x74, 0x09});                            // mov rcx, [rcx + 0x10]; test rcx, rcx; je
            return s.Function(a.Bytes({0x48, 0x8B, 0x01, 0x48, 0xFF, 0xA0, slot, 0x01, 0, 0}).Ret().out);  // mov rax, [rcx]; jmp [rax + 0x100 + slot]
        };
        std::uint32_t shown1 = 0;
        if (shape == 1) {
            Asm a{s.Next()};
            a.Bytes({0x48, 0x8B, 0xD9, 0x48, 0x8B, 0x49, 0x40, 0x41, 0xB1, 0x01, 0x41, 0xB8, 2, 0, 0, 0});  // mov rbx, rcx; mov rcx, [rcx + 0x40]; mov r9b, 1; mov r8d, 2
            s.Slot(menu, 4, shown1 = s.Function(a.Bytes({0x48, 0x8B, 0x01, 0xFF, 0x90, 0xC0, 0, 0, 0, 0xC6, 0x43, 0x63, 0x01}).Ret().out));  // ...; call [rax + 0xC0]
        } else {
            s.Slot(menu, 6, shows(0x30));
        }
        // The shade's menu shows its movie as the others do, or by a virtual of its own.
        if (shape == 1 || shape == 6) {
            want.shade = ClassOfRets(s, "VignetteMenu", 8);
            s.Slot(want.shade, shape == 1 ? 4 : 6, want.shadeShown = shape == 1 ? shown1 : shows(0x30));
        }
        if (shape == 3) s.Slot(menu, 7, shows(0x38));
        // A message handed on to the movie is no sign of it being shown.
        s.Slot(menu, 5, s.Function(Asm{s.Next()}.Bytes({0x48, 0x8B, 0x49, 0x10, 0x48, 0x8B, 0x52, 0x10, 0x48, 0x8B, 0x01, 0xFF, 0x90, 0x68, 0x01, 0, 0}).Ret().out));
        s.Slot(cursor, 4, s.Function(Asm{s.Next()}.Bytes({0x48, 0x8B, 0x05}).Rel32(want.cursor).Ret().out));
        if (shape < 6) for (int at = 0x0C; at <= (shape == 5 ? 0x2C : 0x0C); at += 0x20) {
            Asm a{s.Next()};
            a.Bytes({0x48, 0x8B, 0x35}).Rel32(want.cursor);                                             // mov rsi, [rip + cursor]
            for (int k = 0; k < 4; ++k) a.Bytes({0xF3, 0x0F, 0x11, 0x46, static_cast<std::uint8_t>(at + 4 * k)});  // movss [rsi + at], xmm0
            s.Function(a.Ret().out);
        }
        if (shape >= 6) {
            want.tells = s.Function(Asm{s.Next()}.Bytes({0x33, 0xC0}).Ret().out), want.ray = s.Function(Asm{s.Next()}.Bytes({0x33, 0xD2}).Ret().out);
            const std::uint32_t other = s.Function(Asm{s.Next()}.Bytes({0x33, 0xDB}).Ret().out);
            const auto tells = [&](std::uint32_t to) {
                Asm a{s.Next()};
                a.Bytes({0x48, 0x8B, 0x05}).Rel32(want.cursor);                                         // mov rax, [rip + cursor]
                a.Bytes({0x8B, 0x48, 0x28, 0x44, 0x8B, 0x48, 0x24, 0x89, 0x4C, 0x24, 0x20});            // mov ecx, [rax + 0x28]; mov r9d, [rax + 0x24]; mov [rsp + 0x20], ecx
                s.Function(a.Call(to).Ret().out);
            };
            tells(want.tells), tells(shape == 7 ? other : want.tells);
            Asm looks{s.Next()};
            looks.Bytes({0x48, 0x8B, 0x05}).Rel32(want.cursor);
            s.Function(looks.Bytes({0x44, 0x8B, 0x40, 0x28, 0x8B, 0x50, 0x24}).Call(want.ray).Ret().out);  // mov r8d, [rax + 0x28]; mov edx, [rax + 0x24]
            want.pointer = want.cursor, want.pointerAt = 0x24;
            // Two numbers that are not side by side are none of the pointer's.
            Asm apart{s.Next()};
            apart.Bytes({0x48, 0x8B, 0x05}).Rel32(want.cursor);
            s.Function(apart.Bytes({0x44, 0x8B, 0x40, 0x34, 0x8B, 0x50, 0x24}).Call(other).Ret().out);
            if (shape == 7) want.tells = 0;
            want.cursorAt = 0;
        }
        if (shape >= 5) want.cursor = 0;
        found = {};
        return Find(s, [&](auto& img, auto& an, auto& fail) { return code::FindMovieViews(img, an, found, fail); }, why);
    };
    for (const int shape : {0, 1, 5, 6, 7}) {
        CHECK(run(shape));
        CHECK(found.shown == want.shown && found.get == want.get && found.set == want.set);
        CHECK(found.cursor == want.cursor && found.cursorAt == want.cursorAt && found.tells == want.tells && found.ray == want.ray);
        CHECK(found.pointer == want.pointer && found.pointerAt == want.pointerAt);
        CHECK(found.shade == want.shade && found.shadeShown == want.shadeShown);
    }
    CHECK(!run(2) && why.find("copies a movie's viewport out, found 0") != std::string::npos);
    CHECK(!run(3) && why.find("by itself, found 2") != std::string::npos);
    CHECK(!run(4) && why.find("begins was not found") != std::string::npos);
}

// FindMenuCameras on Fallout 4's shape. 1: a third function that is called there draws with one of the two cameras. 2: the two that draw are called by
// a function each. 3: the far camera has no name. 4: the two that draw hand on another place each.
void TestMenuCameras() {
    std::string why;
    code::MenuCameras found;
    std::array<std::uint32_t, 2> want{};
    const auto run = [&](int shape) {
        SynthImage s;
        const std::uint32_t named = s.String("UI Camera (Native)"), namedFar = s.String(shape == 3 ? "UI Camera" : "UI Camera (Native/Far)");
        Asm makes{s.Next()};
        makes.Bytes({0x48, 0x8B, 0x9D, 0xB0, 1, 0, 0, 0x48, 0x8D, 0x15}).Rel32(named);             // mov rbx, [rbp + 0x1B0]; lea rdx, [rip + near]
        makes.Bytes({0x48, 0x8B, 0x9D, 0xB8, 1, 0, 0, 0x48, 0x8D, 0x15}).Rel32(namedFar);              // mov rbx, [rbp + 0x1B8]; lea rdx, [rip + far]
        s.Function(makes.Ret().out);
        const std::uint32_t ray = s.Function(Asm{s.Next()}.Bytes({0x33, 0xD2}).Ret().out);
        int picked = 0;
        const auto picks = [&](bool looks) {
            Asm a{s.Next()};
            a.Bytes({0xB9, 0xB0, 1, 0, 0, 0xB8, 0xB8, 1, 0, 0, 0x0F, 0x44, 0xC1});                // mov ecx, 0x1B0; mov eax, 0x1B8; cmove eax, ecx
            if (looks) a.Call(ray);
            // lea rdx, [rcx + 0x208], beside lea rdx, [rsp + 0x40]
            else a.Bytes({0x48, 0x8D, 0x91, static_cast<std::uint8_t>(shape == 4 && ++picked == 2 ? 0x18 : 0x08), 2, 0, 0, 0x48, 0x8D, 0x54, 0x24, 0x40});
            return s.Function(a.Ret().out);
        };
        picks(true);
        want = {picks(false), picks(false)};
        const std::uint32_t third = picks(false);  // which nobody calls
        // Another that has but one of the numbers.
        const std::uint32_t one = s.Function(Asm{s.Next()}.Bytes({0xB9, 0xB0, 1, 0, 0}).Ret().out);
        if (shape == 2) {
            for (const std::uint32_t fn : want) s.Function(Asm{s.Next()}.Call(fn).Ret().out);
        } else {
            Asm both{s.Next()};
            both.Call(want[0]).Call(shape == 1 ? third : one);
            s.Function(both.Call(want[1]).Ret().out);
        }
        found = {};
        return Find(s, [&](auto& img, auto& an, auto& fail) { return code::FindMenuCameras(img, an, ray, found, fail); }, why);
    };
    CHECK(run(0));
    CHECK((found.at == std::array<std::uint64_t, 2>{0x1B0, 0x1B8}) && found.draws == want && found.name == 0x208);
    CHECK(!run(1) && why.find("that draw with them, found 0") != std::string::npos);
    CHECK(!run(2) && why.find("that draw with them, found 0") != std::string::npos);
    CHECK(!run(3) && why.find("(Native/Far)\" is kept, found 0") != std::string::npos);
    CHECK(!run(4) && why.find("keeps its name, found 2") != std::string::npos);
}

// Starfield's render passes: a SceneSetupRenderPass virtual reads the
// renderer's registry global and calls the pass builder, which another function
// calls for the world, weapon and overlay passes (mov byte [rsp + 0x30], pass);
// one NiCamera virtual, the submission, reads the registry too.
void TestWeaponPassFinder() {
    std::string why;
    code::WeaponPass found;
    enum Shape { kRight, kTwoPasses, kTwoBuilders, kTwoReaders, kNoReader, kNoEye, kThreeRows, kReadsPast, kHandsOn, kJumpsOut, kTestsAccumulator,
                 kMovsFromCamera, kLodsBesideCamera, kStosIntoCamera };
    const auto run = [&](Shape shape, std::uint32_t& build, std::uint32_t& submit) {
        SynthImage s;
        const std::uint32_t registry = s.Data(), other = s.Data();
        const std::uint32_t scene = s.Class("CreationRendererPrivate::SceneSetupRenderPass"), camera = s.Class("NiCamera");
        // mov rax, [rip + global]
        const auto load = [](Asm& a, std::uint32_t global) -> Asm& { return a.Bytes({0x48, 0x8B, 0x05}).Rel32(global); };
        const auto passes = [&](std::uint32_t target, std::initializer_list<std::uint8_t> each) {
            Asm a{s.Next()};
            for (const std::uint8_t p : each) {
                a.Bytes({0xC6, 0x44, 0x24, 0x30, p});  // mov byte [rsp+0x30], p
                a.Call(target);
            }
            s.Function(a.Ret().out);
        };
        // The builder keeps the camera in r14 and reads its eye (movsd, then a
        // dword) and its view's four rows (movups).
        Asm b{s.Next()};
        b.Bytes({0x4D, 0x8B, 0xF0});              // mov r14, r8
        // A copy of the camera in rsi across test al, 1, test ax, 1 and test
        // eax, 1 (A8, 66 A9, A9), which read nothing through it; or across a
        // movsb, which does.
        if (shape == kTestsAccumulator || shape == kMovsFromCamera) b.Bytes({0x49, 0x8B, 0xF0});  // mov rsi, r8
        if (shape == kTestsAccumulator) b.Bytes({0xA8, 0x01, 0x66, 0xA9, 0x01, 0x00, 0xA9, 0x01, 0x00, 0x00, 0x00});
        if (shape == kMovsFromCamera) b.Bytes({0xA4});  // movsb
        // A copy in rdi: lods reads rsi only, stos writes through rdi.
        if (shape == kLodsBesideCamera || shape == kStosIntoCamera) b.Bytes({0x49, 0x8B, 0xF8});  // mov rdi, r8
        if (shape == kLodsBesideCamera) b.Bytes({0xAC});  // lodsb
        if (shape == kStosIntoCamera) b.Bytes({0xAA});    // stosb
        b.Bytes({0xF2, 0x41, 0x0F, 0x10, 0x16});  // movsd xmm2, [r14]
        if (shape != kNoEye) b.Bytes({0x41, 0x8B, 0x46, 0x08});  // mov eax, [r14 + 8]
        b.Bytes({0x41, 0x0F, 0x10, 0x76, 0x20});  // movups xmm6, [r14 + 0x20]
        b.Bytes({0x41, 0x0F, 0x10, 0x7E, 0x30});  // movups xmm7, [r14 + 0x30]
        b.Bytes({0x41, 0x0F, 0x10, 0x46, 0x40});  // movups xmm0, [r14 + 0x40]
        if (shape != kThreeRows) b.Bytes({0x41, 0x0F, 0x10, 0x4E, 0x50});  // movups xmm1, [r14 + 0x50]
        if (shape == kReadsPast) b.Bytes({0x41, 0x8B, 0x4E, 0x60});  // mov ecx, [r14 + 0x60]
        if (shape == kHandsOn) b.Bytes({0x49, 0x8B, 0xCE}).Call(s.Next() + 0x100);  // mov rcx, r14; call
        if (shape == kJumpsOut) b.Bytes({0x49, 0x8B, 0xD6, 0xE9}).Rel32(s.Next() + 0x100);  // mov rdx, r14; jmp out
        build = s.Function(b.Ret().out);
        Asm b2{s.Next()};
        b2.Bytes({0x90});  // nop
        const std::uint32_t second = s.Function(b2.Ret().out);
        Asm setup{s.Next()};
        load(setup, registry).Call(build);
        if (shape == kTwoBuilders) setup.Call(second);
        s.Slot(scene, 0, s.Function(setup.Ret().out));
        if (shape == kTwoPasses) passes(build, {0, 1});
        else passes(build, {0, 1, 2});
        if (shape == kTwoBuilders) passes(second, {0, 1, 2});
        Asm v0{s.Next()};
        s.Slot(camera, 0, s.Function(load(v0, other).Ret().out));
        Asm v1{s.Next()};
        submit = s.Function(load(v1, shape == kNoReader ? other : registry).Ret().out);
        s.Slot(camera, 1, submit);
        Asm v2{s.Next()};
        s.Slot(camera, 2, s.Function(load(v2, shape == kTwoReaders ? registry : other).Ret().out));
        return Find(s, [&](auto& img, auto& an, auto& fail) {
            return code::FindWeaponPass(img, an, "CreationRendererPrivate::SceneSetupRenderPass", "NiCamera", found, fail);
        }, why);
    };
    std::uint32_t build = 0, submit = 0;
    CHECK(run(kRight, build, submit) && found.build == build && found.submit == submit && found.submitSlot == 1);
    CHECK(found.eyeAt == 0 && found.viewAt == 0x20 && found.extent == 0x60);
    CHECK(run(kTestsAccumulator, build, submit) && found.build == build && found.eyeAt == 0 && found.viewAt == 0x20 && found.extent == 0x60);
    CHECK(!run(kMovsFromCamera, build, submit) && why.find("with the string instruction") != std::string::npos);
    CHECK(run(kLodsBesideCamera, build, submit) && found.build == build && found.extent == 0x60);
    CHECK(!run(kStosIntoCamera, build, submit) && why.find("with the string instruction") != std::string::npos);
    CHECK(!run(kNoEye, build, submit) && why.find("eye as one qword and the dword after it, found 0") != std::string::npos);
    CHECK(!run(kThreeRows, build, submit) && why.find("rows at (0x20, 0x30, 0x40)") != std::string::npos);
    CHECK(!run(kReadsPast, build, submit) && why.find("also reads (0x0, 0x8, 0x60)") != std::string::npos);
    CHECK(!run(kHandsOn, build, submit) && why.find("hands the camera to the call") != std::string::npos);
    CHECK(!run(kJumpsOut, build, submit) && why.find("hands the camera to the call or jump") != std::string::npos);
    CHECK(!run(kTwoPasses, build, submit) && why.find("found 0") != std::string::npos);
    CHECK(!run(kTwoBuilders, build, submit) && why.find("found 2") != std::string::npos);
    CHECK(!run(kTwoReaders, build, submit) && why.find("found 2 (1, 2)") != std::string::npos);
    CHECK(!run(kNoReader, build, submit) && why.find("found 0") != std::string::npos);
}

// How both Starfield builds' pass builders read the camera (TestWeaponPassFinder
// and the installed games): the eye in floats 0-2, the view in 8-23.
constexpr weapon::RenderLayout kRender{0, 8, 24};

// The camera the renderer draws a pass through, built for `t`.
void RenderCamera(const Transform& t, Orientation o, float out[weapon::kRenderFloatsMax]) {
    std::memset(out, 0, sizeof(float) * weapon::kRenderFloatsMax);
    const weapon::Basis b = weapon::BasisOf(t, o);
    for (int i = 0; i < 3; ++i) {
        out[kRender.eye + i] = b.e[i];
        out[kRender.view + 4 * i] = b.r[i];
        out[kRender.view + 4 * i + 1] = b.u[i];
        out[kRender.view + 4 * i + 2] = b.f[i];
    }
    out[kRender.view + 15] = 1.0f;
}

// Where `p` lands on a pass drawn through `camera` with the frustum's half
// angle tangents `right` and `top`.
bool PassNdc(const float* camera, double right, double top, const double p[3], double& x, double& y) {
    const float* eye = camera + kRender.eye;
    const double v[3] = {p[0] - eye[0], p[1] - eye[1], p[2] - eye[2]};
    double c[3] = {};
    for (int j = 0; j < 3; ++j)
        for (int i = 0; i < 3; ++i) c[j] += v[i] * camera[kRender.view + 4 * i + j];
    if (c[2] <= 0) return false;
    x = c[0] / c[2] / right;
    y = c[1] / c[2] / top;
    return true;
}

// Starfield's laser beam update: tests its entry's first-person byte, moves
// a stack point through a call handed the PlayerCamera singleton and that
// point in rdx and r8, then updates the beam node through a virtual handed a
// struct with flags from a global.
void TestLaserBeamFinder() {
    std::string why;
    code::LaserBeam found;
    enum Shape { kRight, kRegisterCompare, kNoCompare, kNoBranch, kTwoPoints, kTwoUpdates, kTwoSlots, kOtherConvert, kNoUpdate, kNoModule };
    const auto run = [&](std::initializer_list<Shape> shapes, std::uint32_t& update, std::uint32_t& flags) {
        SynthImage s;
        const std::uint32_t cameraGlobal = s.Data();
        flags = s.Data();
        const std::uint32_t cameraVtable = s.Class("PlayerCamera");
        Asm c{s.Next()};
        s.Function(c.Construct(cameraVtable, cameraGlobal).Ret().out);
        Asm cv{s.Next()};
        const std::uint32_t convert = s.Function(cv.Ret().out);
        Asm ov{s.Next()};
        ov.Bytes({0x90});  // nop
        const std::uint32_t other = s.Function(ov.Ret().out);
        update = 0;
        for (const Shape shape : shapes) {
            Asm a{s.Next()};
            a.Bytes({0x48, 0x8B, 0xF9});  // mov rdi, rcx
            if (shape != kNoModule) {
                a.Bytes({0x48, 0x8B, 0x57, 0x10});                          // mov rdx, [rdi+0x10]
                a.Bytes({0xC5, 0xF8, 0x10, 0x8A, 0xB0, 0x00, 0x00, 0x00});  // vmovups xmm1, [rdx+0xB0]
                a.Bytes({0xC5, 0xF8, 0x11, 0x4D, 0x60});                    // vmovups [rbp+0x60], xmm1
            }
            if (shape == kRegisterCompare) a.Bytes({0x44, 0x38, 0x67, 0x39});      // cmp [rdi+0x39], r12b
            else if (shape != kNoCompare) a.Bytes({0x80, 0x7F, 0x39, 0x00});      // cmp byte [rdi+0x39], 0
            if (shape != kNoCompare && shape != kNoBranch) a.Bytes({0x74, 0x14});  // je past the call
            a.Bytes({0x4C, 0x8D, 0x45, static_cast<std::uint8_t>(shape == kTwoPoints ? 0x68 : 0x60)});  // lea r8, [rbp+0x60]
            a.Bytes({0x48, 0x8D, 0x55, 0x60});                                                   // lea rdx, [rbp+0x60]
            a.LoadRcx(cameraGlobal).Call(shape == kOtherConvert ? other : convert);
            a.Bytes({0xC5, 0xFB, 0x10, 0x45, 0x60});  // vmovsd xmm0, [rbp+0x60]
            a.Bytes({0x48, 0x8B, 0x0F});              // mov rcx, [rdi]
            a.Bytes({0xC5, 0xFB, 0x11, 0x41, 0x70});  // vmovsd [rcx+0x70], xmm0
            const int updates = shape == kTwoUpdates || shape == kTwoSlots ? 2 : shape == kNoUpdate ? 0 : 1;
            for (int u = 0; u < updates; ++u) {
                a.Bytes({0x8B, 0x05}).Rel32(flags);                        // mov eax, [rip+flags]
                a.Bytes({0x89, 0x45, 0x64});                               // mov [rbp+0x64], eax
                a.Bytes({0x48, 0x8B, 0x0F});                               // mov rcx, [rdi]
                a.Bytes({0x48, 0x8B, 0x01});                               // mov rax, [rcx]
                a.Bytes({0x48, 0x8D, 0x55, 0x20});                         // lea rdx, [rbp+0x20]
                a.Bytes({0xFF, 0x90, static_cast<std::uint8_t>(u && shape == kTwoSlots ? 0x50 : 0x48), 0x02, 0x00, 0x00});  // call [rax+0x248]
            }
            const std::uint32_t fn = s.Function(a.Ret().out);
            if ((shape == kRight || shape == kRegisterCompare || shape == kTwoUpdates) && !update) update = fn;
        }
        return Find(s, [&](auto& img, auto& an, auto& fail) { return code::FindLaserBeam(img, an, "PlayerCamera", 0xB0, 0x70, found, fail); },
                    why);
    };
    std::uint32_t update = 0, flags = 0;
    CHECK(run({kRight}, update, flags) && found.update == update && found.firstPersonAt == 0x39 && found.nodeUpdateSlot == 0x49 &&
          found.updateFlags == flags && found.flagsAt == 0x44 && found.beamAt == 0 && found.moduleAt == 0x10);
    CHECK(!run({kNoModule}, update, flags) && why.find("found 0 () and 1 (0x0)") != std::string::npos);
    CHECK(run({kNoUpdate, kRight, kNoCompare}, update, flags) && found.update == update);
    CHECK(run({kRegisterCompare}, update, flags) && found.update == update && found.firstPersonAt == 0x39);
    CHECK(!run({kNoCompare}, update, flags) && why.find("found 0") != std::string::npos);
    CHECK(!run({kNoBranch}, update, flags) && why.find("found 0") != std::string::npos);
    CHECK(!run({kTwoPoints}, update, flags) && why.find("expected one function called with") != std::string::npos);
    CHECK(run({kTwoUpdates}, update, flags) && found.update == update && found.nodeUpdateSlot == 0x49);
    CHECK(!run({kTwoSlots}, update, flags) && why.find("found 0") != std::string::npos);
    CHECK(!run({kRight, kRight}, update, flags) && why.find("found 2") != std::string::npos);
    CHECK(!run({kRight, kOtherConvert}, update, flags) && why.find("found 2") != std::string::npos);
}

void TestWeaponPassMath() {
    const Orientation o = Orientation::AxesInRows;
    const double east[3] = {1, 0, 0}, up[3] = {0, 0, 1};
    Transform clean = CameraFacing(east, up, o), view = clean;
    FromShared({1000, -2000, 170}, {-5, 40, 0}, o, 1.0, clean);
    // The head turned 25 right, 10 up, rolled 4, and leant 3 right and 2 up.
    FromShared({1003, -1998, 172}, {5, 65, 4}, o, 1.0, view);
    // The fleet mod's frusta on a 32:9 screen (starfield-headtracking
    // notes of 2026-09-07): world 1.83266 by .515436, weapon 1.25181 by .352071.
    const double worldRight = 1.83266, worldTop = 0.515436, weaponRight = 1.25181, weaponTop = 0.352071;
    const float sx = static_cast<float>(worldRight / weaponRight), sy = static_cast<float>(worldTop / weaponTop);
    const weapon::Basis c = weapon::BasisOf(clean, o), d = weapon::BasisOf(view, o);
    const weapon::Frame frame{c, d};
    // A point of the weapon: ahead of the clean eye, right and down.
    double gun[3];
    for (int i = 0; i < 3; ++i) gun[i] = c.e[i] + 40.0 * c.f[i] + 12.0 * c.r[i] - 9.0 * c.u[i];

    // No head pose: the weapon is drawn as the game draws it.
    float stock[weapon::kRenderFloatsMax], neutral[weapon::kRenderFloatsMax];
    RenderCamera(clean, o, stock);
    std::memcpy(neutral, stock, sizeof(stock));
    weapon::Compensate(weapon::Frame{c, c}, sx, sy, 1.0f, kRender, neutral);
    double x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    CHECK(PassNdc(stock, weaponRight, weaponTop, gun, x0, y0) && PassNdc(neutral, weaponRight, weaponTop, gun, x1, y1));
    CHECK_NEAR(x1, x0, 1e-5);
    CHECK_NEAR(y1, y0, 1e-5);

    // With the head's pose, anything along the clean aim from the clean eye
    // lands where the clean aim lands on the drawn view, which is where the
    // crosshair is moved (AimOnView, through the world's frustum).
    float turned[weapon::kRenderFloatsMax];
    RenderCamera(view, o, turned);
    weapon::Compensate(frame, sx, sy, 1.0f, kRender, turned);
    double aimX = 0, aimY = 0;
    CHECK(AimOnView(clean, view, o, worldRight, worldTop, aimX, aimY));
    for (const double along : {30.0, 300.0, 30000.0}) {
        double p[3];
        for (int i = 0; i < 3; ++i) p[i] = c.e[i] + along * c.f[i];
        double x = 0, y = 0;
        CHECK(PassNdc(turned, weaponRight, weaponTop, p, x, y));
        CHECK_NEAR(x, aimX, 1e-4);
        CHECK_NEAR(y, aimY, 1e-4);
    }
    // In sights locked the weapon is drawn from the clean eye; in free look
    // from the drawn one.
    for (int i = 0; i < 3; ++i) CHECK_NEAR(turned[i], c.e[i], 1e-3);
    float free[weapon::kRenderFloatsMax];
    RenderCamera(view, o, free);
    weapon::Compensate(frame, sx, sy, 0.0f, kRender, free);
    for (int i = 0; i < 3; ++i) CHECK_NEAR(free[i], d.e[i], 1e-3);

    // The point the world pass shows where the weapon pass draws a point of
    // the weapon (a laser's module) lands on the same pixel.
    const float gunF[3] = {static_cast<float>(gun[0]), static_cast<float>(gun[1]), static_cast<float>(gun[2])};
    float onWorld[3];
    weapon::PointInWorldPass(frame, sx, sy, 1.0f, gunF, onWorld);
    float drawnWorld[weapon::kRenderFloatsMax];
    RenderCamera(view, o, drawnWorld);
    const double w[3] = {onWorld[0], onWorld[1], onWorld[2]};
    CHECK(PassNdc(turned, weaponRight, weaponTop, gun, x0, y0) && PassNdc(drawnWorld, worldRight, worldTop, w, x1, y1));
    CHECK_NEAR(x1, x0, 1e-4);
    CHECK_NEAR(y1, y0, 1e-4);
    // And so in free look and halfway there, where the weapon pass draws from
    // the head's eye or between the two.
    for (const float share : {0.0f, 0.5f}) {
        float pass[weapon::kRenderFloatsMax];
        RenderCamera(view, o, pass);
        weapon::Compensate(frame, sx, sy, share, kRender, pass);
        weapon::PointInWorldPass(frame, sx, sy, share, gunF, onWorld);
        const double ws[3] = {onWorld[0], onWorld[1], onWorld[2]};
        CHECK(PassNdc(pass, weaponRight, weaponTop, gun, x0, y0) && PassNdc(drawnWorld, worldRight, worldTop, ws, x1, y1));
        CHECK_NEAR(x1, x0, 1e-4);
        CHECK_NEAR(y1, y0, 1e-4);
    }

    // A beam moved to a new start keeps its far end, and its side rows stay
    // square to its run.
    float rows[3][3] = {{0.8f, 0.6f, 0}, {-0.6f * 3, 0.8f * 3, 0}, {0, 0, 1}};
    float at[3] = {10, 20, 30};
    float farEnd[3];
    for (int i = 0; i < 3; ++i) farEnd[i] = at[i] + weapon::kBeamLength * rows[1][i];
    const float start[3] = {12, 19, 31.5f};
    weapon::BeamFromStart(rows, at, start);
    for (int i = 0; i < 3; ++i) {
        CHECK_NEAR(at[i], start[i], 1e-6);
        CHECK_NEAR(at[i] + weapon::kBeamLength * rows[1][i], farEnd[i], 1e-4);
    }
    CHECK_NEAR(weapon::Dot(rows[0], rows[1]), 0.0, 1e-4);
    CHECK_NEAR(weapon::Dot(rows[2], rows[1]), 0.0, 1e-4);
    CHECK_NEAR(weapon::Dot(rows[0], rows[2]), 0.0, 1e-5);
    CHECK_NEAR(weapon::Dot(rows[0], rows[0]), 1.0, 1e-5);


    // A frame carried under a parent that moved takes the clean camera and
    // the lean with it.
    Transform parent = clean;
    FromShared({50, 70, -20}, {7, -30, 12}, o, 1.0, parent);
    const weapon::Frame moved = weapon::Rebase(frame, weapon::BasisOf(Compose(parent, view, o), o));
    const weapon::Basis want = weapon::BasisOf(Compose(parent, clean, o), o);
    for (int i = 0; i < 3; ++i) {
        CHECK_NEAR(moved.clean.f[i], want.f[i], 1e-5);
        CHECK_NEAR(moved.clean.u[i], want.u[i], 1e-5);
        CHECK_NEAR(moved.clean.r[i], want.r[i], 1e-5);
        CHECK_NEAR(moved.clean.e[i], want.e[i], 1e-2);
    }
}

void TestTimerFloor() {
    std::string why;
    code::TimerFloor tf;
    // The update is written by hand from what FindTimerFloor reads: the
    // clamp's load, a ceiling no cmovb takes, and the floor. `floorShape` 0
    // holds the floor in a register that needs a REX prefix (mov r9d, 8;
    // cmovb rax, r9), 1 in one that does not (mov ebx, 8; cmovb rax, rbx),
    // the two forms FindTimerFloor takes; 2 has
    // none, 3 a cmova in place of the cmovb, 4 two floors each taken by a
    // cmovb. `clampAt` is where the update reads its clamp; `called` whether
    // anything hands it the timer.
    const auto run = [&](int floorShape, std::int8_t clampAt, bool called, std::uint32_t& timer, std::uint32_t& floorAt) {
        SynthImage s;
        const std::uint32_t setting = s.Setting("iFPSClamp:General");
        timer = s.Data();
        Asm reader{s.Next()};
        reader.Bytes({0x8B, 0x0D}).Rel32(setting + 8);  // mov ecx, [rip + value]
        reader.Bytes({0xF3, 0x48, 0x0F, 0x2A, 0xC1});    // cvtsi2ss xmm0, rcx
        s.Function(reader.StoreFloat(timer + 8).Ret().out);
        Asm u{s.Next()};
        u.Bytes({0xF3, 0x0F, 0x10, 0x51, static_cast<std::uint8_t>(clampAt)});  // movss xmm2, [rcx + clampAt]
        u.Bytes({0xB8, 0xA6, 0x00, 0x00, 0x00});                                // mov eax, 166: the ceiling, taken by no cmovb
        if (floorShape == 0) {
            floorAt = u.at + static_cast<std::uint32_t>(u.out.size()) + 2;
            u.Bytes({0x41, 0xB9, 0x08, 0x00, 0x00, 0x00});  // mov r9d, 8
            u.Bytes({0x49, 0x0F, 0x42, 0xC1});              // cmovb rax, r9
        } else if (floorShape == 1) {
            floorAt = u.at + static_cast<std::uint32_t>(u.out.size()) + 1;
            u.Bytes({0xBB, 0x08, 0x00, 0x00, 0x00});  // mov ebx, 8
            u.Bytes({0x48, 0x0F, 0x42, 0xC3});        // cmovb rax, rbx
        } else if (floorShape == 3) {
            u.Bytes({0xBB, 0x08, 0x00, 0x00, 0x00});  // mov ebx, 8
            u.Bytes({0x48, 0x0F, 0x47, 0xC3});        // cmova rax, rbx
        } else if (floorShape == 4) {
            u.Bytes({0xBB, 0x08, 0x00, 0x00, 0x00});        // mov ebx, 8
            u.Bytes({0x48, 0x0F, 0x42, 0xC3});              // cmovb rax, rbx
            u.Bytes({0x41, 0xB9, 0x04, 0x00, 0x00, 0x00});  // mov r9d, 4
            u.Bytes({0x49, 0x0F, 0x42, 0xC1});              // cmovb rax, r9
        }
        const std::uint32_t update = s.Function(u.Ret().out);
        if (called) {
            Asm caller{s.Next()};
            s.Function(caller.LeaRcx(timer).Call(update).Ret().out);
        }
        tf = {};
        return Find(s, [&](auto& img, auto& an, auto& fail) { return code::FindTimerFloor(img, an, "iFPSClamp:General", tf, fail); },
                    why);
    };
    std::uint32_t timer = 0, floorAt = 0;
    CHECK(run(0, 8, true, timer, floorAt) && tf.timer == timer && tf.floorAt == floorAt && tf.floorMs == 8);
    CHECK(run(1, 8, true, timer, floorAt) && tf.timer == timer && tf.floorAt == floorAt && tf.floorMs == 8);
    CHECK(!run(2, 8, true, timer, floorAt) && why.find("0 floors") != std::string::npos);
    CHECK(!run(3, 8, true, timer, floorAt) && why.find("0 floors") != std::string::npos);
    CHECK(!run(4, 8, true, timer, floorAt) && why.find("2 floors") != std::string::npos);
    CHECK(!run(0, 0xC, true, timer, floorAt) && why.find("found 0") != std::string::npos);
    CHECK(!run(0, 8, false, timer, floorAt) && why.find("found 0") != std::string::npos);
}

// What the fleet mods pinned, or the profiles held, for the builds they ran
// on: what discovery has to find on the same builds. Fallout 4's HUD movie
// view offset was never pinned (its crosshair moves through DisplayInfo, not
// the movie); 0x40 is the menu member its load hands the movie on both builds.
struct Expected {
    std::uint32_t timeDateStamp;
    const char* build;
    std::uint32_t pick, activate;
    code::Fire fire;
    code::Scope scope;
    std::uint64_t clipAt;
    bool stretched;
    std::uint64_t movieAt;
    std::uint64_t playerLight;
    std::uint32_t projection;
    std::uint32_t skyCamera;
    code::MovieVariables movieVariables;
    // The Actor dword holding the gun state (fallout-4-headtracking
    // src/hooks/ads_lean.cpp kActorStateWord, both builds), whose bits 14 to
    // 17 the fleet mod reads as the field (IsAiming).
    std::uint64_t gunStateAt;
    // PlayerCharacter's TESHitEvent sink: offset, ProcessEvent and the
    // event's cause accessor (fallout-4-headtracking
    // src/hooks/hit_marker_hook.cpp reads the 0x4B0 sink; the others read off
    // each exe's code).
    code::EventSink hitSink;
    // Starfield's ship camera conversion and free-aim ray builder
    // (starfield-headtracking shipCameraConvertRva and shipAimRva).
    std::uint32_t shipConvert;
    std::uint32_t shipAim;
    // Scaleform's value release (starfield-headtracking gfxReleaseValueRva).
    std::uint32_t valueRelease;
    // The ship's pilot and the player's global (starfield-headtracking
    // ShipPilot and PlayerSingleton), and how far the free-aim ray reads its
    // camera (each read counted 32 bytes wide), under the 0x220 the fleet mod
    // copies.
    std::uint32_t shipPilot;
    std::uint32_t player;
    std::size_t shipCameraSpan;
    // The world pick (fallout-4-headtracking src/lean_trace.cpp found its
    // pick by bytes: GOG 0x3B4AA0, Steam next-gen 0x4CAB60; the init that
    // takes a direction and length is the console command's own), the player
    // global it reads the cell from, and the cell's member; then the buffer's
    // layout, the offsets src/lean_trace.cpp reads in both builds (filter
    // 0xC, length 0x3C, normal 0x70, hit distance 0x80, hit filter 0xAC, hit
    // 0xBC, budget 0xDC, skipped 0xDE, world 0xC0 released through its word
    // at +0xA, count +8 and slot 3), and how far the pick's code reaches into the buffer (0xDF).
    code::CellPick cellPick;
    // PlayerCharacter's first-person skeleton root (fallout-4-headtracking
    // src/hooks/ads_lean.cpp kFirstPerson3D, both builds).
    std::uint64_t firstPersonRoot;
    // The frame timer, its update and the floor's imm32 and value, read off
    // each exe's code (the floor of 8 ms beside the ceiling of 166).
    code::TimerFloor timerFloor;
};

const Expected kExpected[] = {
    // Fallout 4 GOG 1.10.163.0: the profile's [[build]] row and [fire] and
    // [reticle_display] offsets, from fallout-4-headtracking; player_light read
    // in game 2026-11-03.
    {0x5DDC40FA, "Fallout 4 GOG 1.10.163.0", 0, 0x9DE450, {0xFCADA0, 0xEFD420, 0x1BACE50, 0x20, 0x4C, 0x50},
     {0x210DBE0, 0x210DD70, 0x10, 0xF0, 0x1C4}, 0xF8, true, 0x40, 0xC38, 0, 0, {}, 0x134, {0x4B0, 0xEBC170, 0x434560}, 0, 0, 0, 0, 0, 0,
     {0x426080, 0x3B4AA0, 0x5AA4388, 0xB8, 0xC0, 0xC, 0x3C, 0x70, 0x80, 0xAC, 0xBC, 0xDC, 0xDE, 0xDF, 0xA, 8, 3}, 0xB78,
     {0x5B5B6C0, 0x1B138D0, 0x1B1393B, 8}},
    // Fallout 4 Steam next-gen, read in the running game's memory: the
    // profile's row for TimeDateStamp 0x6A727FCC. The profile had no
    // player_light for it; 0xC38 is what discovery reads there too.
    {0x6A727FCC, "Fallout 4 Steam next-gen (TimeDateStamp 0x6A727FCC)", 0, 0x994B80, {0xE42EA0, 0xDA2DD0, 0x16D1610, 0x20, 0x4C, 0x50},
     {0x1B18470, 0x1B184C0, 0x10, 0xF0, 0x1C4}, 0xF8, false, 0x40, 0xC38, 0, 0, {}, 0x134, {0x4B0, 0xD79A70, 0x52B3E0}, 0, 0, 0, 0, 0, 0,
     {0x521CF0, 0x4CAB60, 0x32DD370, 0xB8, 0xC0, 0xC, 0x3C, 0x70, 0x80, 0xAC, 0xBC, 0xDC, 0xDE, 0xDF, 0xA, 8, 3}, 0xB78,
     {0x339F420, 0x165BA10, 0x165BA71, 8}},
    // Skyrim SE 1.7.104.0 (Steam): the profile's pick row and [reticle] movie_at.
    // Its GFxMovieView SetVariable and GetVariable slots, 16 and 17, are what the
    // profile held before discovery (skyrim-special-edition-headtracking
    // src/hooks/hud_menu_hook.cpp). Its value release, 0xCF6890, read in the
    // exe: it takes the value's type off rdx and, for an object, decrements the
    // count at r8 and frees at zero, where 0xCF6830 beside it increments; the
    // exe calls it under the managed bit 1526 times, the add 230.
    {0x6A8C7046, "Skyrim SE 1.7.104.0", 0x409FD0, 0, {}, {}, 0, false, 0x10, 0, 0, 0, {16, 17, 8, 0x10, {0xCF6890, 0, 0x10}}},
    // Starfield 1.16.244.0 (Steam): starfield-headtracking's screenProjectRva
    // and skyCameraUpdateRva.
    {0x6A1E0C18, "Starfield Steam 1.16.244.0", 0, 0, {}, {}, 0, false, 0, 0, 0x2BE3AC0, 0xD75040, {}, 0, {}, 0x12F59D0, 0x210F9A0, 0x1350800,
     0x21159B0, 0x5F43230, 0x210},
};

void InstalledGame(std::string entry) {
    std::string exe;
    if (const std::size_t eq = entry.find('='); eq != std::string::npos) {
        exe = entry.substr(0, eq);
        entry = entry.substr(eq + 1);
    } else {
        exe = std::filesystem::path(entry).filename().string();
    }
    std::printf("%s as %s\n", entry.c_str(), exe.c_str());
    Mapped m;
    if (!MapImage(entry, m)) {
        CHECK(!"the image maps");
        return;
    }
    std::optional<creation::profile::Profile> prof;
    for (const auto& e : ShippedProfiles(UHT_PROFILES_DIR)) {
        if (e.path().extension() != ".toml") continue;
        creation::profile::Profile p = creation::profile::Parse(ReadText(e.path()), e.path().string());
        for (const std::string& x : p.exes)
            if (_stricmp(x.c_str(), exe.c_str()) == 0) prof = std::move(p);
    }
    if (!prof) {
        CHECK(!"a shipped profile names the exe");
        return;
    }
    std::string why;
    code::Fail fail(why);
    const auto t0 = std::chrono::steady_clock::now();
    const code::Image img(m.bytes.data(), m.bytes.size(), m.pointerBase);
    const code::Analysis an(img);
    const Expected* want = nullptr;
    for (const Expected& e : kExpected)
        if (e.timeDateStamp == img.TimeDateStamp()) want = &e;
    std::printf("  TimeDateStamp 0x%08X: %s\n", img.TimeDateStamp(), want ? want->build : "no expectations for this build");
    const auto step = [&](const char* what, const std::function<bool()>& f) {
        why.clear();
        const bool ok = f();
        if (!ok) std::printf("  %s not found: %s\n", what, why.c_str());
        return ok;
    };
    const auto same = [&](const char* what, std::uint64_t found, std::uint64_t expected) {
        std::printf("  %s 0x%llX%s\n", what, static_cast<unsigned long long>(found), !want ? "" : found == expected ? " (as pinned)" : " (NOT as pinned)");
        if (want) CHECK(found == expected);
    };
    // What was pinned before discovery: Fallout 4's loaded data and 3D
    // (the layout's, read in game on GOG 1.10.163, 2026-11-02), its flat bone
    // table and world bound (the layout's, from fallout-4-headtracking
    // src/hooks/ads_lean.cpp and CommonLibF4, the bound at +0xB0),
    // its camera state (the layout's +0x28, fallout4_types.h TESCamera),
    // Skyrim's loaded data and 3D (+0x68, +0x68, read in game on 1.7.104,
    // 2026-11-02) and camera state (the layout's +0x28), Starfield's camera
    // state (+0x10, starfield-headtracking src/hooks/camera_hook.cpp
    // kCameraStateOffset), every layout's transform storage (Skyrim's rows of
    // three floats, the others' of four, with the scale after the translation
    // and the transform ending after it: TranslateAt + 12 and + 16), every
    // layout's children and u16 child count
    // (the Starfield fleet mod's NodeChildCount +0x142) with 8 bytes a child, the
    // profiles' menu slots (fallout-4-headtracking src/game/game_state.cpp hooks IMenu's 0xB and 0xC)
    // and HUD component slot 4 (src/hooks/crosshair_hook.cpp,
    // src/hooks/hit_marker_hook.cpp vfuncs[4]), and the layouts' NiCamera
    // frustum (its right at +0x154, +0x164 and +0x1C4) and world to camera
    // matrix (skyrim_types.h and fallout4_types.h: 0x110, 0x120); Skyrim's
    // HUDMenu message handler (skyrim-special-edition-headtracking
    // src/hooks/hud_menu_hook.cpp kHUDMenuAdvanceVtableIndex) and Starfield's
    // menu update, capture, visible frame, GetVariable and SetVariable slots
    // (starfield-headtracking src/ui/stock_reticle.cpp, the profile's
    // update_slot, capture_slot, rect_slot, get_slot and set_slot).
    struct Pinned {
        std::uint32_t timeDateStamp;
        int opened, closed, componentSlot;
        std::uint64_t frustum, worldToCam;
        int message;
        code::ScaleformSlots clips;
        code::Loaded3D loaded3D;
        code::FlatBones flatBones;
        std::uint64_t cameraState;
        code::ChildList children;
        code::TransformShape transform;
        std::uint64_t cameraRoot;
        int updateSlot;
        std::uint64_t nameText;
    };
    static const Pinned kPinned[] = {
        {0x5DDC40FA, 0xB, 0xC, 4, 0x160, 0x120, -1, {}, {0xF0, 0x08}, {0x140, 0x148, 0xA0, 0x40}, 0x28, {0x128, 0x132, 8}, {true, 0x3C, 0x40, 0x28, 0x70, 0x30}, 0x20, 3, 0x18},
        {0x6A727FCC, 0xB, 0xC, 4, 0x160, 0x120, -1, {}, {0xF0, 0x08}, {0x140, 0x148, 0xA0, 0x40}, 0x28, {0x128, 0x132, 8}, {true, 0x3C, 0x40, 0x28, 0x70, 0x30}, 0x20, 3, 0x18},
        {0x6A8C7046, -1, -1, -1, 0x150, 0x110, 4, {}, {0x68, 0x68}, {}, 0x28, {0x118, 0x122, 8}, {false, 0x30, 0x34, 0x30, 0x7C, 0x48}, 0x20, 2, 0},
        {0x6A1E0C18, -1, -1, -1, 0x1C0, 0, -1, {11, 25, 18, 50, 49}, {}, {}, 0x10, {0x138, 0x142, 8}, {true, 0x3C, 0x40, 0x38, 0x80, 0x40}, 0x8, 3, 0x18},
    };
    const Pinned* pin = nullptr;
    for (const Pinned& p : kPinned)
        if (p.timeDateStamp == img.TimeDateStamp()) pin = &p;
    if (pin && pin->cameraState) {
        std::uint64_t state = 0;
        CHECK(step("the camera's state", [&] { return code::FindCameraState(img, an, "TESCamera", state, fail); }));
        same("camera state at", state, pin->cameraState);
    }
    if (pin) {
        std::uint64_t root = 0;
        CHECK(step("the camera's root", [&] { return code::FindCameraRoot(img, an, "TESCamera", root, fail); }));
        same("camera root at", root, pin->cameraRoot);
        int update = -1;
        CHECK(step("the camera's update slot", [&] { return code::FindCameraUpdate(img, "TESCamera", "PlayerCamera", update, fail); }));
        same("camera update slot", static_cast<std::uint64_t>(update), static_cast<std::uint64_t>(pin->updateSlot));
        code::ChildList children;
        CHECK(step("how a node keeps its children", [&] { return code::FindChildList(img, an, "NiNode", "NiAVObject", children, fail); }));
        same("NiNode children at", children.childrenAt, pin->children.childrenAt);
        same("NiNode child count at", children.countAt, pin->children.countAt);
        same("bytes a child", children.stride, pin->children.stride);
        code::TransformShape transform;
        CHECK(step("how a node keeps its transforms", [&] { return code::FindTransform(img, an, "NiAVObject", transform, fail); }));
        same("transform rows of four floats", transform.padded, pin->transform.padded);
        same("transform scale at", transform.scaleAt, pin->transform.scaleAt);
        same("transform bytes", transform.size, pin->transform.size);
        same("NiAVObject parent at", transform.parentAt, pin->transform.parentAt);
        same("NiAVObject world at", transform.worldAt, pin->transform.worldAt);
        same("NiAVObject local at", transform.localAt, pin->transform.localAt);
        // NiObjectNET's name, +0x10 in every generation (the Starfield fleet mod's NodeName).
        std::uint64_t name = 0;
        CHECK(step("where a node keeps its name", [&] { return code::FindNodeName(img, an, "NiAVObject", name, fail); }));
        same("NiObjectNET name at", name, 0x10);
        std::uint64_t nameText = 0;
        CHECK(step("where a node's name keeps its characters",
                   [&] { return code::FindNameText(img, an, "NiObjectNET", name, nameText, fail); }));
        same("name characters at", nameText, pin->nameText);
    }
    std::uint64_t frustum = 0;
    CHECK(step("the NiCamera frustum", [&] { return code::FindFrustum(img, an, "NiCamera", frustum, fail); }));
    same("NiCamera frustum at", frustum, pin ? pin->frustum : 0);
    // NiFrustum's right, top and near plane, its second, third and fifth
    // floats (left, right, top, bottom, near, far), as the view and the lean
    // read them before discovery.
    code::FrustumPlanes planes;
    CHECK(step("the NiCamera frustum planes", [&] { return code::FindFrustumPlanes(img, an, "NiCamera", frustum, planes, fail); }));
    same("NiCamera near plane at", planes.nearAt, pin ? pin->frustum + 0x10 : 0);
    same("NiCamera frustum right at", planes.rightAt, pin ? pin->frustum + 4 : 0);
    same("NiCamera frustum top at", planes.topAt, pin ? pin->frustum + 8 : 0);
    // Fallout 4's first-person pass, as read off the Steam next-gen exe by hand
    // (the profile's weapon note: setup RVA 0x21F2BD0, its cameras' globals
    // 0x3E62210 and 0x3E622D0, the byte at 0x3E62250 the caller tests).
    if (prof->weapon.rfind("backend:", 0) == 0) {
        code::TransformShape shape;
        code::FirstPersonPass fp;
        CHECK(step("how a node keeps its transforms", [&] { return code::FindTransform(img, an, "NiAVObject", shape, fail); }));
        CHECK(step("the first-person pass", [&] { return code::FindFirstPersonPass(img, an, frustum, shape.worldAt, fp, fail); }));
        const bool nextGen = img.TimeDateStamp() == 0x6A727FCC;
        const auto read = [&](const char* what, std::uint64_t found, std::uint64_t expected) {
            std::printf("  %s 0x%llX%s\n", what, static_cast<unsigned long long>(found), !nextGen ? "" : found == expected ? " (as read)" : " (NOT as read)");
            if (nextGen) CHECK(found == expected);
        };
        read("first-person pass setup at", fp.setup, 0x21F2BD0);
        read("world camera global at", fp.world, 0x3E62210);
        read("first-person camera global at", fp.pass, 0x3E622D0);
        read("same frustum byte at", fp.sameFrustum, 0x3E62250);
        if (nextGen) {
            code::EyePasses eyes;
            CHECK(step("what draws the world's view", [&] { return code::FindEyePasses(img, an, fp, 0xA0, eyes, fail); }));
            read("a frame's world and menus drawn at", eyes.frame, 0xC38240);
            read("the world's view begun at", eyes.begin, 0x21F0AC0);
            read("the world's view drawn at", eyes.draw, 0x21F9C90);
            read("the picture brought to the back buffer at", eyes.finish, 0x21FA200);
            read("the arms' eye at", eyes.armsEye, 0x3E622B8);
            read("a camera's frustum set at", eyes.setFrustum, 0x21C8EE0);
            read("a node's update at", eyes.update, 0x16C8570);
            read("the view state at", eyes.viewState, 0x3D871A0);
            read("its views at", eyes.viewsAt, 0x140);
            read("bytes a view", eyes.viewBytes, 0x250);
            code::SightLists lists;
            CHECK(step("the lists of what is in sight", [&] { return code::FindSightLists(img, an, eyes.begin, lists, fail); }));
            read("the lists let go of by", lists.release, 0x21AE190);
            std::uint32_t teller = 0;
            CHECK(step("what tells lamps whether they are in sight", [&] { return code::FindSightTeller(img, an, lists, teller, fail); }));
            read("lamps told by", teller, 0x21AF1B0);
            CHECK((lists.lists == std::set<std::uint32_t>{0x3E5E658, 0x3E5E660, 0x3E5E668}) && (lists.counts == std::set<std::uint32_t>{0x3E5E688, 0x3E5E6A0, 0x3E5E6B8}));
            std::uint32_t search = 0;
            CHECK(step("what sets the search for it going", [&] { return code::FindSearch(img, an, eyes.draw, frustum, 0xA0, search, fail); }));
            read("the search set going by", search, 0x21B1C00);
            code::HudCalls hud;
            CHECK(step("what draws the HUD", [&] { return code::FindHudCalls(img, an, eyes.finish, hud, fail); }));
            CHECK((hud.at == std::vector<std::uint32_t>{0x3E62280, 0x3E62270, 0x3E62278}));
            read("the number of the target the HUD goes on at", hud.target, 0x3E62240);
            code::LightShafts shafts;
            CHECK(step("the library that draws volumetric light", [&] { return code::FindLightShafts(img, an, shafts, fail); }));
            read("its context at", shafts.context, 0x3E71388);
            read("its version", shafts.version, 0x10002);
            read("its function that opens one at", shafts.open, 0x2440118);
            code::LightTiles tiles;
            CHECK(step("the buffers of tiled lighting", [&] { return code::FindLightTiles(img, an, tiles, fail); }));
            read("a buffer made by", tiles.make, 0x181AF90);
            read("a buffer let go of by", tiles.release, 0x181B830);
            read("the renderer they are made by", tiles.renderer, 0x3A25D00);
            CHECK((tiles.buffers == std::vector<code::LightTiles::Buffer>{{0x3E62620, 0x200}, {0x3E62628, 8}}));
            code::ScreenSize screen;
            CHECK(step("how the window's size is taken on", [&] { return code::FindScreenSize(img, an, eyes.frame, screen, fail); }));
            read("a frame started at", screen.frame, 0x1818300);
            read("the back buffers resized at", screen.resize, 0x18179C0);
            read("the size drawn at", screen.size, 0x2F4D750);
            read("the first window's swap chain at", screen.swapAt, 0x80);
            read("the size its pictures are for at", screen.windowAt, 0x78);
            read("the targets the resize lets go of", screen.targets, 0);
            code::DrawSignals signals;
            CHECK(step("what the drawing tells other threads by", [&] { return code::FindDrawSignals(img, an, eyes.draw, signals, fail); }));
            read("events set by", signals.signal, 0x1698250);
            read("a thread marked by", signals.safe, 0);
            code::MovieViews movies;
            CHECK(step("how a movie is told its part of the picture", [&] { return code::FindMovieViews(img, an, movies, fail); }));
            read("a movie shown by", movies.shown, 0x1B09FA0);
            read("its viewport copied out by", movies.get, 0x1B0DD80);
            read("its viewport set by", movies.set, 0x1B14C30);
            CHECK(movies.cursor == 0);
            read("the menus told of the pointer by", movies.tells, 0x1B1E1E0);
            read("what it is over looked along by", movies.ray, 0x16D11C0);
            read("the pointer there at", movies.pointer, 0x327A568);
            read("its place at", movies.pointerAt, 0x24);
            read("the shade's vtable", movies.shade, 0x2542228);
            read("the shade shown by", movies.shadeShown, 0x1B19490);
            code::MenuCameras cameras;
            CHECK(step("the cameras of the menus with something solid in them", [&] { return code::FindMenuCameras(img, an, movies.ray, cameras, fail); }));
            CHECK((cameras.at == std::array<std::uint64_t, 2>{0x1B0, 0x1B8}) && (cameras.draws == std::array<std::uint32_t, 2>{0xA3CE30, 0xA3D450}) && cameras.name == 0x208);
            code::History kept;
            CHECK(step("the pictures kept from frame to frame", [&] { return code::FindKeptPictures(img, an, eyes.draw, kept, fail); }));
            CHECK((kept.targets == std::set<std::uint32_t>{0x3A, 0x3B}) && kept.flips.empty() && !kept.draw);
            read("the renderer's targets at", kept.table, 0x3A26778);
            read("the first target to read at", kept.readAt, 8);
            read("the targets' places at", kept.places, 0x2F4E544);
            read("the depth buffers to read at", kept.table + kept.depthAt, 0x3A27AE0);
            read("bytes a depth buffer", kept.depthBytes, 0x98);
        }
    }
    // Skyrim's world view, as read off its exe by hand.
    if (img.TimeDateStamp() == 0x6A8C7046) {
        code::EyePasses eyes;
        CHECK(step("what draws the world's view", [&] { return code::FindEyePasses(img, an, frustum, 0xA0, eyes, fail); }));
        same("the world's view drawn at", eyes.draw, 0x656D10);
        same("the arms' eye at", eyes.armsEye, 0x34362C0);
        same("the arms' camera global at", eyes.armsCamera, 0x3436220);
        same("a camera's frustum set at", eyes.setFrustum, 0xEF17A0);
        same("a node's update at", eyes.update, 0xEE0930);
        same("the view state at", eyes.viewState, 0x33363A0);
        same("its views at", eyes.viewsAt, 0xB8);
        same("bytes a view", eyes.viewBytes, 0x290);
        code::ScreenSize screen;
        CHECK(step("how the window's size is taken on", [&] { return code::FindScreenSize(img, an, eyes.draw, screen, fail); }));
        same("a frame started at", screen.frame, 0x1009D30);
        same("the back buffers resized at", screen.resize, 0x1009360);
        same("the size drawn at", screen.size, 0x3335600);
        same("the first window's swap chain at", screen.swapAt, 0x70);
        same("the size its pictures are for at", screen.windowAt, 0x68);
        same("the first target's view to read at", screen.targetsAt, 0xA70);
        same("the targets the resize lets go of", screen.targets, 0x74);
        same("its depth buffers and cube maps at", screen.keptAt, 0x2018);
        same("the pictures and views of them", screen.kept, 12 * 0x98 / 8 + 8);
        code::DrawSignals signals;
        CHECK(step("what the drawing tells other threads by", [&] { return code::FindDrawSignals(img, an, eyes.draw, signals, fail); }));
        same("events set by", signals.signal, 0xEC1D30);
        same("a thread marked by", signals.safe, 0x6E4A90);
        code::MovieViews movies;
        CHECK(step("how a movie is told its part of the picture", [&] { return code::FindMovieViews(img, an, movies, fail); }));
        same("a movie shown by", movies.shown, 0xD45C50);
        same("its viewport copied out by", movies.get, 0xD49870);
        same("its viewport set by", movies.set, 0xD53280);
        same("the menus' pointer kept at", movies.cursor, 0x3210E38);
        same("with its place at", movies.cursorAt, 4);
        CHECK(movies.shade == 0);
        std::uint32_t lock = 0;
        CHECK(step("the frame lock", [&] { return code::FindFrameLock(img, an, lock, fail); }));
        same("the frame lock's byte at", lock, 0x20D0200);
        std::array<std::uint32_t, 2> grids{};
        CHECK(step("the grids volumetric light adds up in", [&] { return code::FindLightGrids(img, an, grids, fail); }));
        same("volumetric light adds up at", grids[0], 0x33346B8);
        same("and at", grids[1], 0x33346D8);
        code::History history;
        CHECK(step("the pictures kept from frame to frame", [&] { return code::FindHistory(img, an, eyes.view, history, fail); }));
        same("temporal anti-aliasing drawn at", history.draw, 0x1544DA0);
        CHECK((history.flips == std::set<std::uint32_t>{0x34, 0x38}));
        CHECK((history.targets == std::set<std::uint32_t>{0x51, 0x52, 0x53, 0x54, 0x56, 0x57}));
        same("the renderer's targets at", history.table, 0x3331F40);
        same("the first target to read at", history.readAt, 0xA70);
        CHECK(code::SameTargets(screen, history));
        code::ScreenSize off = screen;
        off.targetsAt -= 8;
        CHECK(!code::SameTargets(off, history));
        off = screen, off.targets += 4;
        CHECK(!code::SameTargets(off, history));
        off = screen, off.keptAt += 0x98;
        CHECK(!code::SameTargets(off, history));
        same("the depth buffers to read at", history.depthAt, 0x20A0);
        same("bytes a depth buffer", history.depthBytes, 0x98);
    }
    if (prof->fire) {
        std::uint64_t worldToCam = 0;
        CHECK(step("the NiCamera world to camera matrix", [&] { return code::FindWorldToCam(img, an, "NiCamera", frustum, worldToCam, fail); }));
        same("NiCamera world to camera at", worldToCam, pin ? pin->worldToCam : 0);
    } else {
        // Looked for only under [fire]; read here to show what it finds.
        std::uint64_t worldToCam = 0;
        if (step("the NiCamera world to camera matrix (not used by this profile)",
                 [&] { return code::FindWorldToCam(img, an, "NiCamera", frustum, worldToCam, fail); }))
            std::printf("  NiCamera world to camera at 0x%llX (not used by this profile)\n", static_cast<unsigned long long>(worldToCam));
    }
    if (const creation::profile::ShipReticle* clip = prof->shipReticle ? &*prof->shipReticle : prof->hudReticle ? &*prof->hudReticle : nullptr) {
        code::MenuStack stack;
        code::MenuFrame frame;
        code::RootVariables vars;
        int rect = -1;
        CHECK(step("the menu stack virtuals", [&] { return code::FindMenuStack(img, an, "IMenu", stack, fail); }));
        CHECK(step("the menus' per-frame update and the movie's capture",
                   [&] { return code::FindMenuFrame(img, an, stack, clip->movieClass, frame, fail); }));
        CHECK(step("the movie's visible frame", [&] { return code::FindVisibleRect(img, an, clip->movieClass, rect, fail); }));
        CHECK(step("the movie root's variables", [&] { return code::FindRootVariables(img, an, clip->rootClass, vars, fail); }));
        const code::ScaleformSlots w = pin ? pin->clips : code::ScaleformSlots{};
        same("menu update slot", static_cast<std::uint64_t>(frame.update), static_cast<std::uint64_t>(w.update));
        same("movie capture slot", static_cast<std::uint64_t>(frame.capture), static_cast<std::uint64_t>(w.capture));
        same("movie visible frame slot", static_cast<std::uint64_t>(rect), static_cast<std::uint64_t>(w.rect));
        same("root GetVariable slot", static_cast<std::uint64_t>(vars.getSlot), static_cast<std::uint64_t>(w.get));
        same("root SetVariable slot", static_cast<std::uint64_t>(vars.setSlot), static_cast<std::uint64_t>(w.set));
        same("Scaleform value type at", static_cast<std::uint64_t>(vars.typeAt), pin ? 0x18 : 0);
        same("Scaleform value number at", static_cast<std::uint64_t>(vars.numberAt), pin ? 0x20 : 0);
        std::uint32_t release = 0;
        CHECK(step("the Scaleform value release",
                   [&] { return code::FindValueRelease(img, an, clip->rootClass, vars.getSlot, release, fail); }));
        same("Scaleform value release", release, want ? want->valueRelease : 0);
    }
    if (!prof->menus.empty()) {
        code::MenuStack stack;
        CHECK(step("the menu stack virtuals", [&] { return code::FindMenuStack(img, an, "IMenu", stack, fail); }));
        same("menu opened slot", static_cast<std::uint64_t>(stack.opened), pin ? static_cast<std::uint64_t>(pin->opened) : 0);
        same("menu closed slot", static_cast<std::uint64_t>(stack.closed), pin ? static_cast<std::uint64_t>(pin->closed) : 0);
    }
    if (prof->head && !prof->head->className.empty()) {
        code::Loaded3D loaded;
        CHECK(step("the player's loaded 3D",
                   [&] { return code::FindLoaded3D(img, an, prof->head->className, prof->head->baseClass, loaded, fail); }));
        same("loaded data at", loaded.loadedAt, pin ? pin->loaded3D.loadedAt : 0);
        same("its 3D at", loaded.data3DAt, pin ? pin->loaded3D.data3DAt : 0);
    }
    if (prof->reticleDisplay) {
        code::Scope sc;
        code::ComponentUpdate update;
        CHECK(step("the crosshair's per-frame virtual", [&] {
            return code::FindScope(img, an, prof->reticleDisplay->className, sc, fail) &&
                   code::FindComponentUpdate(img, an, prof->reticleDisplay->className, sc, update, fail);
        }));
        same("crosshair update slot", static_cast<std::uint64_t>(update.slot), pin ? static_cast<std::uint64_t>(pin->componentSlot) : 0);
        std::printf("  crosshair component base %s\n", update.base.c_str());
        if (prof->hitMarker)
            CHECK(step("the hit marker's per-frame virtual",
                       [&] { return code::UpdatesLike(img, an, prof->hitMarker->className, update, fail); }));
    }
    if (!prof->pickReads.empty()) {
        std::uint32_t pick = 0;
        CHECK(step("the crosshair pick", [&] { return code::SettingReader(img, an, prof->pickReads, pick, fail); }));
        same("crosshair pick", pick, want ? want->pick : 0);
    }
    if (!prof->activateReads.empty()) {
        std::uint32_t activate = 0;
        CHECK(step("the activation caster", [&] { return code::SettingReader(img, an, prof->activateReads, activate, fail); }));
        same("activation caster", activate, want ? want->activate : 0);
    }
    if (prof->fire) {
        code::Fire f;
        CHECK(step("the projectile launch", [&] { return code::FindFire(img, an, prof->fire->autoAimReads, f, fail); }));
        const code::Fire w = want ? want->fire : code::Fire{};
        same("launch", f.launch, w.launch);
        same("auto-aim solver", f.autoAim, w.autoAim);
        same("auto-aim projection", f.boundToScreen, w.boundToScreen);
        same("launch shooter at", f.shooterAt, w.shooterAt);
        same("launch yaw at", f.yawAt, w.yawAt);
        same("launch pitch at", f.pitchAt, w.pitchAt);
    }
    if (prof->reticleDisplay) {
        code::Scope sc;
        std::uint64_t clip = 0;
        code::MovieLoad movie;
        CHECK(step("the DisplayInfo scope", [&] { return code::FindScope(img, an, prof->reticleDisplay->className, sc, fail); }));
        CHECK(step("the crosshair clip", [&] {
            return code::FindMember(img, an, prof->reticleDisplay->className, prof->reticleDisplay->clipClass, clip, fail);
        }));
        CHECK(step("the HUD movie load", [&] { return code::FindMovieLoad(img, an, prof->reticleDisplay->movie, movie, fail); }));
        const code::Scope w = want ? want->scope : code::Scope{};
        same("scope init", sc.init, w.init);
        same("scope apply", sc.apply, w.apply);
        same("scope current at", sc.currentAt, w.currentAt);
        same("scope pending at", sc.pendingAt, w.pendingAt);
        same("scope flags at", sc.flagsAt, w.flagsAt);
        code::DisplayFields fields;
        CHECK(step("the DisplayInfo fields", [&] { return code::FindDisplayFields(an, sc, fields, fail); }));
        // The display info's doubles: x, y, rotation, x scale, y scale.
        same("DisplayInfo x at", fields.xAt, 0);
        same("DisplayInfo y at", fields.yAt, 0x08);
        same("DisplayInfo x scale at", fields.xScaleAt, 0x18);
        same("DisplayInfo y scale at", fields.yScaleAt, 0x20);
        same("crosshair clip at", clip, want ? want->clipAt : 0);
        same("HUD movie stretched", movie.stretched, want ? want->stretched : false);
        same("HUD movie view at", movie.movieAt, want ? want->movieAt : 0);
    }
    if (prof->reticle) {
        code::MovieLoad movie;
        CHECK(step("the HUD movie load", [&] { return code::FindMovieLoad(img, an, prof->reticle->movie, movie, fail); }));
        same("HUD movie view at", movie.movieAt, want ? want->movieAt : 0);
        code::MovieVariables vars;
        CHECK(step("the movie's variables", [&] { return code::FindMovieVariables(img, an, movie.movieAt, vars, fail); }));
        same("SetVariable slot", static_cast<std::uint64_t>(vars.setSlot), want ? want->movieVariables.setSlot : 0);
        same("GetVariable slot", static_cast<std::uint64_t>(vars.getSlot), want ? want->movieVariables.getSlot : 0);
        same("GFx value type at", static_cast<std::uint64_t>(vars.typeAt), want ? 8 : 0);
        same("GFx value number at", static_cast<std::uint64_t>(vars.numberAt), want ? 0x10 : 0);
        same("GFx value release", vars.release.fn, want ? want->movieVariables.release.fn : 0);
        same("its interface at", static_cast<std::uint64_t>(vars.release.interfaceAt), want ? want->movieVariables.release.interfaceAt : 0);
        same("its object at", static_cast<std::uint64_t>(vars.release.objectAt), want ? want->movieVariables.release.objectAt : 0);
        int message = -1;
        CHECK(step("the menu's message handler", [&] { return code::FindMenuMessage(img, an, "IMenu", movie.movieAt, message, fail); }));
        same("menu message slot", static_cast<std::uint64_t>(message), pin ? static_cast<std::uint64_t>(pin->message) : 0);
    }
    if (!prof->projectionReads.empty()) {
        std::uint32_t projection = 0;
        CHECK(step("the auto-aim projection", [&] { return code::FindAimProjection(img, an, prof->projectionReads, projection, fail); }));
        same("auto-aim projection", projection, want ? want->projection : 0);
    }
    if (prof->skyCamera) {
        std::uint32_t sky = 0;
        CHECK(step("the sky camera", [&] {
            return code::FindSkyCamera(img, an, prof->skyCamera->skyClass, prof->skyCamera->cameraClass, sky, fail);
        }));
        same("sky camera", sky, want ? want->skyCamera : 0);
    }
    if (prof->shipAim) {
        std::uint32_t convert = 0, aim = 0;
        CHECK(step("the ship camera's conversion",
                   [&] { return code::FindCameraConvert(img, an, prof->shipAim->cameraClass, convert, fail); }));
        same("ship camera conversion", convert, want ? want->shipConvert : 0);
        CHECK(step("the ship's free-aim ray", [&] { return code::SettingReader(img, an, prof->shipAim->aimReads, aim, fail); }));
        same("ship free-aim ray", aim, want ? want->shipAim : 0);
        std::size_t span = 0;
        CHECK(step("what the ship's free-aim ray reads of its camera", [&] { return code::CameraReadSpan(an, aim, 2, span, fail); }));
        same("ship camera read span", span, want ? want->shipCameraSpan : 0);
        code::ShipPilot pilot;
        CHECK(step("the ship's pilot", [&] { return code::FindShipPilot(img, an, prof->shipAim->pilotText, pilot, fail); }));
        same("ship pilot", pilot.pilot, want ? want->shipPilot : 0);
        same("player global", pilot.player, want ? want->player : 0);
    }
    if (prof->shipLock) {
        // The fleet mod's lock-on finds (starfield-headtracking
        // src/game/build_selection.cpp), read off the Steam exe (the picker
        // is the call before "UI_Ship_Targeting_Mode_FocusGeneric" is used,
        // its scorers the calls handed its copies, at slots 1 and 3, and 0
        // and 1).
        struct Lock {
            std::uint32_t timeDateStamp, pick, global;
            std::uint64_t member;
            std::uint32_t scoreShip, scoreSpace, angle, camera, cameraReturn;
        };
        static const Lock kLocks[] = {
            {0x6A1E0C18, 0x1547D30, 0x5FB08E8, 0xA8, 0x1548A70, 0x1549490, 0x2122BF0, 0x12F0CB0, 0x2122C5C},
        };
        const Lock* lw = nullptr;
        for (const Lock& l : kLocks)
            if (l.timeDateStamp == img.TimeDateStamp()) lw = &l;
        const auto sameLock = [&](const char* what, std::uint64_t found, std::uint64_t expected) {
            std::printf("  %s 0x%llX%s\n", what, static_cast<unsigned long long>(found),
                        !lw ? "" : found == expected ? " (as the fleet mod)" : " (NOT as the fleet mod)");
            if (lw) CHECK(found == expected);
        };
        const std::int64_t forwardAt = 0x80, eyeAt = 0xB0;  // the starfield layout's world transform
        code::TargetPicker picker;
        CHECK(step("the ship's target picker", [&] {
            return code::FindTargetPicker(img, an, prof->shipLock->targetingText, forwardAt, eyeAt, picker, fail);
        }));
        sameLock("target picker", picker.pick, lw ? lw->pick : 0);
        sameLock("picker camera global", picker.global, lw ? lw->global : 0);
        sameLock("picker camera member", picker.member, lw ? lw->member : 0);
        CHECK(picker.scorers.size() == 2);
        for (const auto& s : picker.scorers) {
            std::printf("  scorer 0x%X: eye slot %d, forward slot %d\n", s.fn, s.eyeSlot, s.forwardSlot);
            if (lw) CHECK((s.fn == lw->scoreShip && s.eyeSlot == 1 && s.forwardSlot == 3) ||
                          (s.fn == lw->scoreSpace && s.eyeSlot == 0 && s.forwardSlot == 1));
        }
        code::ShipPilot pilot;
        code::LockAngle angle;
        CHECK(step("the ship's lock angle", [&] {
            return code::FindShipPilot(img, an, prof->shipAim->pilotText, pilot, fail) &&
                   code::FindLockAngle(img, an, prof->shipAim->cameraClass, pilot.pilot, forwardAt, eyeAt, angle, fail);
        }));
        sameLock("lock angle", angle.angle, lw ? lw->angle : 0);
        sameLock("lock angle's camera", angle.camera, lw ? lw->camera : 0);
        sameLock("lock angle's camera return", angle.cameraReturn, lw ? lw->cameraReturn : 0);
        std::printf("  lock angle reads 0x%zX bytes of its camera\n", angle.cameraSpan);
        CHECK(angle.cameraSpan >= 0xB0 + 0x10 && angle.cameraSpan <= 0x400);
        for (const auto& c : picker.callers) std::printf("  picker called back to 0x%X, kept at 0x%X\n", c.ret, c.global);
        for (const auto& st : picker.stores) std::printf("  picker writes 0x%X (%u bytes)\n", st.global, st.bytes);
        CHECK(!picker.callers.empty() && picker.stores.size() <= 8);
    }
    if (prof->laserSight) {
        // Read off the Steam exe: the beam update at 0xFBDD00 tests [rdi+0x39],
        // converts through 0x1E93980 with the PlayerCamera singleton and
        // updates the beam node through vtable+0x248 with flags from the
        // global at 0x5E7A420 at +0x44 of what it hands it.
        struct Beam {
            std::uint32_t timeDateStamp, update;
            std::int64_t firstPersonAt;
            int slot;
            std::uint32_t flags;
        };
        static const Beam kBeams[] = {{0x6A1E0C18, 0xFBDD00, 0x39, 0x49, 0x5E7A420}};
        const Beam* bw = nullptr;
        for (const Beam& b : kBeams)
            if (b.timeDateStamp == img.TimeDateStamp()) bw = &b;
        code::LaserBeam lb;
        code::TransformShape nodes;
        CHECK(step("how a node keeps its transforms", [&] { return code::FindTransform(img, an, "NiAVObject", nodes, fail); }));
        const auto translate = static_cast<std::int64_t>(TranslateAt(nodes.padded ? Storage::Padded : Storage::Packed));
        CHECK(step("the laser beam", [&] {
            return code::FindLaserBeam(img, an, prof->laserSight->cameraClass, static_cast<std::int64_t>(nodes.worldAt) + translate,
                                       static_cast<std::int64_t>(nodes.localAt) + translate, lb, fail);
        }));
        // starfield-headtracking src/game/laser_beam.cpp kEntryBeam 0 and kEntryModule 2, qwords of the entry.
        same("beam entry's beam node at", static_cast<std::uint64_t>(lb.beamAt), 0);
        same("beam entry's laser module at", static_cast<std::uint64_t>(lb.moduleAt), 0x10);
        const bool as = bw && lb.update == bw->update && lb.firstPersonAt == bw->firstPersonAt && lb.nodeUpdateSlot == bw->slot &&
                        lb.updateFlags == bw->flags && lb.flagsAt == 0x44;
        std::printf("  beam update 0x%X, first person +0x%llX, node update slot %d, flags 0x%X at +0x%llX%s\n", lb.update,
                    static_cast<unsigned long long>(lb.firstPersonAt), lb.nodeUpdateSlot, lb.updateFlags,
                    static_cast<unsigned long long>(lb.flagsAt), !bw ? "" : as ? " (as read off the exe)" : " (NOT as read off the exe)");
        if (bw) CHECK(as);
    }
    if (prof->weaponPass) {
        // Read off the Steam exe: the pass builder SceneSetupRenderPass's
        // slot 6 calls and the function at 0x29FCD40 calls for passes 0, 1 and
        // 2, and NiCamera's slot 79 (starfield-headtracking notes of
        // 2026-09-08 have the submission at slot 79 on an older build).
        struct Pass {
            std::uint32_t timeDateStamp, build, submit;
            int slot;
        };
        static const Pass kPasses[] = {{0x6A1E0C18, 0x29FBD40, 0x2BE4750, 79}};
        const Pass* pw = nullptr;
        for (const Pass& p : kPasses)
            if (p.timeDateStamp == img.TimeDateStamp()) pw = &p;
        code::WeaponPass wp;
        CHECK(step("the weapon pass", [&] {
            return code::FindWeaponPass(img, an, prof->weaponPass->sceneClass, prof->weaponPass->cameraClass, wp, fail);
        }));
        const bool as = pw && wp.build == pw->build && wp.submit == pw->submit && wp.submitSlot == pw->slot;
        std::printf("  pass builder 0x%X, NiCamera submission 0x%X (slot %d)%s\n", wp.build, wp.submit, wp.submitSlot,
                    !pw ? "" : as ? " (as read off the exe)" : " (NOT as read off the exe)");
        if (pw) CHECK(as);
        // The Steam builder (0x29FBD40) keeps the camera in r14 and reads
        // only [r14], [r14 + 8] and the rows at [r14 + 0x20] to [r14 + 0x50].
        const bool readAs = wp.eyeAt == 0 && wp.viewAt == 0x20 && wp.extent == 0x60;
        std::printf("  the builder reads the camera's eye at +0x%llX and its view at +0x%llX, 0x%llX bytes%s\n",
                    static_cast<unsigned long long>(wp.eyeAt), static_cast<unsigned long long>(wp.viewAt),
                    static_cast<unsigned long long>(wp.extent), readAs ? " (as read off the exe)" : " (NOT as read off the exe)");
        CHECK(readAs);
    }
    if (prof->hitMarker) {
        code::EventSink sink;
        CHECK(step("the hit event's sink",
                   [&] { return code::FindEventSink(img, an, prof->hitMarker->sink, prof->hitMarker->event, sink, fail); }));
        same("hit sink offset", sink.offset, want ? want->hitSink.offset : 0);
        same("hit sink ProcessEvent", sink.process, want ? want->hitSink.process : 0);
        same("hit cause accessor", sink.cause, want ? want->hitSink.cause : 0);
    }
    if (prof->gunState) {
        code::GunState gun;
        CHECK(step("the gun state", [&] { return code::FindGunState(img, an, prof->gunState->readBy, gun, fail); }));
        same("gun state at", gun.at, want ? want->gunStateAt : 0);
        same("gun state field at bit", static_cast<std::uint64_t>(gun.shift), want ? 14 : 0);
        same("gun state field mask", gun.mask, want ? 0xF : 0);
    }
    if (prof->ironSights) {
        // Read off the Steam 1.16.244 exe: HUDCrosshairDataModel's slot 1
        // (RVA 0x1486EA0) loads the global at 0x5F43230, then +0x228, +8, and
        // compares +0x518 with 0 for bIronSights, the chain the fleet mod reads
        // (starfield-headtracking src/game/steam_offsets.cpp).
        struct Iron {
            std::uint32_t timeDateStamp, global;
        };
        static const Iron kIrons[] = {{0x6A1E0C18, 0x5F43230}};
        const Iron* iw = nullptr;
        for (const Iron& i : kIrons)
            if (i.timeDateStamp == img.TimeDateStamp()) iw = &i;
        code::SightsChain sc;
        CHECK(step("the iron sights flag", [&] { return code::FindSightsChain(img, an, prof->ironSights->readBy, sc, fail); }));
        const bool as = iw && sc.global == iw->global && sc.first == 0x228 && sc.second == 8 && sc.flag == 0x518;
        std::printf("  iron sights: global 0x%X, +0x%llX, +0x%llX, dword +0x%llX%s\n", sc.global, static_cast<unsigned long long>(sc.first),
                    static_cast<unsigned long long>(sc.second), static_cast<unsigned long long>(sc.flag),
                    !iw ? "" : as ? " (as read off the exe)" : " (NOT as read off the exe)");
        if (iw) CHECK(as);
    }
    if (prof->collision) {
        code::CellPick cp;
        CHECK(step("the world pick", [&] { return code::FindCellPick(img, an, prof->collision->placeText, cp, fail); }));
        same("world pick init", cp.init, want ? want->cellPick.init : 0);
        same("world pick", cp.pick, want ? want->cellPick.pick : 0);
        same("world pick player global", cp.player, want ? want->cellPick.player : 0);
        same("world pick cell member", cp.cellAt, want ? want->cellPick.cellAt : 0);
        same("world pick world member", cp.worldAt, want ? want->cellPick.worldAt : 0);
        same("world pick filter", cp.filterAt, want ? want->cellPick.filterAt : 0);
        same("world pick length", cp.lengthAt, want ? want->cellPick.lengthAt : 0);
        same("world pick normal", cp.normalAt, want ? want->cellPick.normalAt : 0);
        same("world pick hit distance", cp.hitDistanceAt, want ? want->cellPick.hitDistanceAt : 0);
        same("world pick hit filter", cp.hitFilterAt, want ? want->cellPick.hitFilterAt : 0);
        same("world pick hit", cp.hitAt, want ? want->cellPick.hitAt : 0);
        same("world pick budget", cp.budgetAt, want ? want->cellPick.budgetAt : 0);
        same("world pick skipped", cp.skippedAt, want ? want->cellPick.skippedAt : 0);
        same("world pick reaches up to", cp.extent, want ? want->cellPick.extent : 0);
        same("world pick world live word", cp.worldLiveAt, want ? want->cellPick.worldLiveAt : 0);
        same("world pick world count", cp.worldCountAt, want ? want->cellPick.worldCountAt : 0);
        same("world pick world release slot", cp.worldReleaseSlot, want ? want->cellPick.worldReleaseSlot : 0);
    }
    if (prof->firstPersonRig) {
        code::FlatBones flat;
        CHECK(step("the flat bone table", [&] { return code::FindFlatBones(img, an, "BSFlattenedBoneTree", flat, fail); }));
        same("flat bone count at", flat.countAt, pin ? pin->flatBones.countAt : 0);
        same("flat bone table at", flat.tableAt, pin ? pin->flatBones.tableAt : 0);
        same("flat bone entry size", flat.stride, pin ? pin->flatBones.stride : 0);
        same("flat bone world at", flat.worldAt, pin ? pin->flatBones.worldAt : 0);
        std::uint64_t bound = 0;
        CHECK(step("the node's world bound", [&] { return code::FindWorldBound(img, an, "NiNode", bound, fail); }));
        same("world bound at", bound, pin ? 0xB0 : 0);
    }
    if (prof->firstPersonRig) {
        std::uint64_t root = 0;
        CHECK(step("the first-person skeleton root", [&] {
            return code::FindFirstPersonRoot(img, an, prof->firstPersonRig->className, prof->firstPersonRig->baseClass, root, fail);
        }));
        same("first-person skeleton root at", root, want ? want->firstPersonRoot : 0);
    }
    if (!prof->timerClamp.empty()) {
        code::TimerFloor tf;
        CHECK(step("the frame timer", [&] { return code::FindTimerFloor(img, an, prof->timerClamp, tf, fail); }));
        const code::TimerFloor w = want ? want->timerFloor : code::TimerFloor{};
        same("frame timer", tf.timer, w.timer);
        same("frame timer update", tf.update, w.update);
        same("frame timer floor at", tf.floorAt, w.floorAt);
        same("frame timer floor ms", tf.floorMs, w.floorMs);
    }
    if (!prof->lightReads.empty()) {
        std::uint64_t light = 0;
        CHECK(step("the player's light", [&] { return code::FindPlayerLight(img, an, prof->lightReads, light, fail); }));
        same("player light at", light, want ? want->playerLight : 0);
        // BSLight's NiLight, +0xB8 in every BSLight read in game on GOG 1.10.163 (2026-11-03).
        std::uint64_t object = 0;
        CHECK(step("the light's NiLight", [&] { return code::FindLightObject(img, an, "BSLight", object, fail); }));
        same("BSLight NiLight at", object, want ? 0xB8 : 0);
        // The layout's light type +0x180, spot 6 and cone +0xA4 before
        // discovery: GOG 1.10.163's type setter (RVA 0x285CD80) and shadow
        // scene light adder (RVA 0x280F330); the power armor headlamp read 6
        // and cos 35 there in game (2026-11-03).
        code::SpotLight spot;
        CHECK(step("how a light says it is a spot", [&] { return code::FindSpotLight(img, an, prof->lightReads, spot, fail); }));
        same("BSLight light type at", spot.typeAt, want ? 0x180 : 0);
        same("spot light type", spot.spotType, want ? 6 : 0);
        same("spot cone at", spot.coneAt, want ? 0xA4 : 0);
    }
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    std::printf("  read and searched in %lld ms\n", static_cast<long long>(ms));
}

void InstalledGames() {
    const char* exes = std::getenv("CREATION_GAME_EXES");
    if (exes == nullptr || *exes == '\0') {
        std::printf("No game exe named in CREATION_GAME_EXES: the real-image check did not run.\n");
        return;
    }
    const std::string list = exes;
    for (std::size_t start = 0; start <= list.size();) {
        const std::size_t end = list.find(';', start);
        const std::string one = list.substr(start, end == std::string::npos ? std::string::npos : end - start);
        if (!one.empty()) {
            try {
                InstalledGame(one);
            } catch (const std::exception& e) {
                std::printf("  threw: %s\n", e.what());
                CHECK(!"the real-image check runs");
            }
        }
        if (end == std::string::npos) break;
        start = end + 1;
    }
}

// The feature line each feature gets, by what went in and what the profile asked for.
std::string FeatureLine(const features::Outcome& o, const char* name) {
    for (const features::Line& line : features::Lines(o))
        if (std::strcmp(line.name, name) == 0) return line.off ? "off: " + *line.off : "on";
    return "missing";
}

void TestFeatureLines() {
    features::Outcome o;
    const std::vector<features::Line> none = features::Lines(o);
    CHECK(none.size() == 6);
    const char* order[] = {"crosshair", "light-follow", "lean-collision", "zoom", "ads", "frame-rate"};
    for (std::size_t i = 0; i < none.size() && i < 6; ++i) CHECK(std::strcmp(none[i].name, order[i]) == 0);
    CHECK(FeatureLine(o, "crosshair") == "off: no profile names the HUD crosshair to move onto the clean aim");
    CHECK(FeatureLine(o, "light-follow") == "off: no profile has a light follow the head");
    CHECK(FeatureLine(o, "lean-collision") == "off: no profile names the game's world pick, so a lean can go through walls");
    CHECK(FeatureLine(o, "zoom") == "off: the profile turns zoom compensation off");
    o.zoomWhy = "the camera's frustum was not found";
    CHECK(FeatureLine(o, "zoom") == "off: the camera's frustum was not found");
    CHECK(FeatureLine(o, "ads") == "off: no profile names an aiming test");
    CHECK(FeatureLine(o, "frame-rate") == "off: no profile names the game's frame timer");

    CHECK(!features::Lines(o)[0].holds);
    o.crosshairAsked = true;
    o.crosshairWhy = "scope not found";
    CHECK(FeatureLine(o, "crosshair") == "off: scope not found");
    CHECK(features::Lines(o)[0].holds);
    o.hudReticleAsked = true;
    o.hudReticleWhy = "no release";
    CHECK(FeatureLine(o, "crosshair") == "off: the HUD reticle is not moved: no release");
    CHECK(features::Lines(o)[0].holds);
    o.crosshairIn = true;
    CHECK(FeatureLine(o, "crosshair") == "on");
    CHECK(!features::Lines(o)[0].holds);
    o.scopeReticleWhy = "no release";
    CHECK(FeatureLine(o, "crosshair") == "off: a scope's overlay is not moved: no release");
    CHECK(features::Lines(o)[0].holds);
    o.scopeReticleWhy.clear();

    o.followsAny = true;
    o.lightWhy = "no light member";
    CHECK(FeatureLine(o, "light-follow") == "off: no light member");
    o.lightFollowIn = true;
    CHECK(FeatureLine(o, "light-follow") == "on");

    o.collisionNamed = true;
    CHECK(FeatureLine(o, "lean-collision") == "off: the profile turns collision off");
    o.collisionEnabled = true;
    o.leanWhy = "no pick";
    CHECK(FeatureLine(o, "lean-collision") == "off: no pick");
    o.leanIn = true;
    CHECK(FeatureLine(o, "lean-collision") == "on");

    o.zoom = true;
    CHECK(FeatureLine(o, "zoom") == "on");

    o.adsAbsent = "the game has no sights";
    CHECK(FeatureLine(o, "ads") == "off: the game has no sights");
    o.adsAsked = true;
    o.adsWhy = "no gun state";
    CHECK(FeatureLine(o, "ads") == "off: no gun state");
    o.adsIn = true;
    CHECK(FeatureLine(o, "ads") == "on");

    o.timerNamed = true;
    CHECK(FeatureLine(o, "frame-rate") == "off: FrameRateUnlock is off for this game, so its timer counts frames as the game has it");
    o.frameRateUnlock = true;
    o.frameRateWhy = "no timer";
    CHECK(FeatureLine(o, "frame-rate") == "off: no timer");
    o.frameRateIn = true;
    CHECK(FeatureLine(o, "frame-rate") == "on");
}

}  // namespace

// A test that throws counts as one failure, and the run goes on to the next.
void Run(const char* name, const std::function<void()>& test) {
    try {
        test();
    } catch (const std::exception& e) {
        ++g_failures;
        std::printf("FAIL %s threw: %s\n", name, e.what());
    }
}

int main() {
    Run("TestDiscovery", [&] { TestDiscovery("skyrim-se", Orientation::AxesInColumns, false); });
    Run("TestDiscovery", [&] { TestDiscovery("fallout-4", Orientation::AxesInColumns, false); });
    Run("TestDiscovery", [&] { TestDiscovery("fallout-4", Orientation::AxesInRows, false); });
    Run("TestDiscovery", [&] { TestDiscovery("starfield", Orientation::AxesInRows, true); });
    Run("TestRestPoseRetries", [] { TestRestPoseRetries(); });
    Run("TestRestPoseTakesProfileAxes", [] { TestRestPoseTakesProfileAxes(); });
    Run("TestCommutingRootWaits", [] { TestCommutingRootWaits(); });
    Run("TestSeeOrder", [] { TestSeeOrder(); });
    Run("TestSceneParse", [] { TestSceneParse(); });
    Run("TestNoCameraYet", [] { TestNoCameraYet(); });
    Run("TestComposeRoundTrip", [&] { TestComposeRoundTrip(Orientation::AxesInColumns); });
    Run("TestComposeRoundTrip", [&] { TestComposeRoundTrip(Orientation::AxesInRows); });
    Run("TestSharedFrame", [&] { TestSharedFrame(Orientation::AxesInColumns); });
    Run("TestSharedFrame", [&] { TestSharedFrame(Orientation::AxesInRows); });
    Run("TestProjection", [&] { TestProjection(Orientation::AxesInColumns); });
    Run("TestProjection", [&] { TestProjection(Orientation::AxesInRows); });
    Run("TestRebase", [&] { TestRebase(Orientation::AxesInColumns); });
    Run("TestRebase", [&] { TestRebase(Orientation::AxesInRows); });
    Run("TestCarry", [&] { TestCarry(Orientation::AxesInColumns); });
    Run("TestCarry", [&] { TestCarry(Orientation::AxesInRows); });
    Run("TestTurnInPlace", [&] { TestTurnInPlace(Orientation::AxesInColumns); });
    Run("TestTurnInPlace", [&] { TestTurnInPlace(Orientation::AxesInRows); });
    Run("TestProfiles", [] { TestProfiles(); });
    Run("TestProfileRefusals", [] { TestProfileRefusals(); });
    Run("TestAsciiIs", [] { TestAsciiIs(); });
    Run("TestSecondText", [] { TestSecondText(); });
    Run("TestSettingReader", [] { TestSettingReader(); });
    Run("TestMovieLoad", [] { TestMovieLoad(); });
    Run("TestSkyCamera", [] { TestSkyCamera(); });
    Run("TestCameraConvert", [] { TestCameraConvert(); });
    Run("TestShipMath", [] { TestShipMath(); });
    Run("TestValueRelease", [] { TestValueRelease(); });
    Run("TestShipPilot", [] { TestShipPilot(); });
    Run("TestTargetPicker", [] { TestTargetPicker(); });
    Run("TestLockAngle", [] { TestLockAngle(); });
    Run("TestCameraReadSpan", [] { TestCameraReadSpan(); });
    Run("TestShipHistory", [] { TestShipHistory(); });
    Run("TestGunState", [] { TestGunState(); });
    Run("TestSightsChain", [] { TestSightsChain(); });
    Run("TestSightsRead", [] { TestSightsRead(); });
    Run("TestMemberScan", [] { TestMemberScan(); });
    Run("TestLeanWalk", [] { TestLeanWalk(); });
    Run("TestCellPick", [] { TestCellPick(); });
    Run("TestFirstPersonRoot", [] { TestFirstPersonRoot(); });
    Run("TestLoaded3D", [] { TestLoaded3D(); });
    Run("TestFlatBones", [] { TestFlatBones(); });
    Run("TestWorldBound", [] { TestWorldBound(); });
    Run("TestLightObject", [] { TestLightObject(); });
    Run("TestChildList", [] { TestChildList(); });
    Run("TestTransform", [] { TestTransform(); });
    Run("TestSpotLight", [] { TestSpotLight(); });
    Run("TestCameraState", [] { TestCameraState(); });
    Run("TestCameraUpdate", [] { TestCameraUpdate(); });
    Run("TestNodeName", [] { TestNodeName(); });
    Run("TestNameText", [] { TestNameText(); });
    Run("TestDisplayFields", [] { TestDisplayFields(); });
    Run("TestEventSink", [] { TestEventSink(); });
    Run("TestMenuStack", [] { TestMenuStack(); });
    Run("TestMenuFrame", [] { TestMenuFrame(); });
    Run("TestMenuMessage", [] { TestMenuMessage(); });
    Run("TestVisibleRect", [] { TestVisibleRect(); });
    Run("TestRootVariables", [] { TestRootVariables(); });
    Run("TestCameraFloats", [] { TestCameraFloats(); });
    Run("TestFrustumPlanes", [] { TestFrustumPlanes(); });
    Run("TestMovieVariables", [] { TestMovieVariables(); });
    Run("TestTimerFloor", [] { TestTimerFloor(); });
    Run("TestFirstPersonPassMath", [] { TestFirstPersonPassMath(); });
    Run("TestFirstPersonPassFinder", [] { TestFirstPersonPassFinder(); });
    Run("TestEyePasses", [] { TestEyePasses(); });
    Run("TestEyePassesInTwo", [] { TestEyePassesInTwo(); });
    Run("TestKeptPictures", [] { TestKeptPictures(); });
    Run("TestHistory", [] { TestHistory(); });
    Run("TestLightGrids", [] { TestLightGrids(); });
    Run("TestLightTiles", [] { TestLightTiles(); });
    Run("TestScreenSize", [] { TestScreenSize(); });
    Run("TestMovieViews", [] { TestMovieViews(); });
    Run("TestMenuCameras", [] { TestMenuCameras(); });
    Run("TestDrawSignals", [] { TestDrawSignals(); });
    Run("TestOneSearchForBothEyes", [] { TestOneSearchForBothEyes(); });
    Run("TestSightTeller", [] { TestSightTeller(); });
    Run("TestWeaponPassFinder", [] { TestWeaponPassFinder(); });
    Run("TestWeaponPassMath", [] { TestWeaponPassMath(); });
    Run("TestLaserBeamFinder", [] { TestLaserBeamFinder(); });
    Run("TestFeatureLines", [] { TestFeatureLines(); });
    Run("InstalledGames", [] { InstalledGames(); });
    std::printf("%d checks, %d failed\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
