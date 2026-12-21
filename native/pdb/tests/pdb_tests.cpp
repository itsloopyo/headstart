// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The PDB backend against pdb_fixture.dll, a module built with a PDB of its own
// beside these tests, and its view conventions against each engine's own basis
// code.

#include <Windows.h>

#include <Psapi.h>

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <optional>
#include <random>
#include <set>
#include <string>

#include <cameraunlock/unreal/ue_math.h>
#include <toml.hpp>

#include "bound_values.h"
#include "convention.h"
#include "detour.h"
#include "lean.h"
#include "path.h"
#include <cameraunlock/memory/process_memory.h>
#include "profile.h"
#include "screen.h"
#include "symbols.h"
#include "view_features.h"
#include "view_hook.h"
#include "view_state.h"
#include "../../common/tests/profile_dirs.h"
#include "../../common/tests/wine.h"

using namespace uht;
using namespace uht::pdb;

using uht::test::g_checks;
using uht::test::g_failures;
using uht::test::SkippedUnderWine;
using uht::test::UnderWine;

namespace {

#define CHECK_NEAR(a, b, eps)                                                                                    \
    do {                                                                                                         \
        ++g_checks;                                                                                              \
        const double va = (a), vb = (b);                                                                         \
        if (!(std::fabs(va - vb) <= (eps))) {                                                                    \
            ++g_failures;                                                                                        \
            std::printf("FAIL %s:%d: %s == %s (%.6f vs %.6f)\n", __FILE__, __LINE__, #a, #b, va, vb);            \
        }                                                                                                        \
    } while (0)

// Passes when `f` throws and the message holds `needle`.
void CheckThrows(const char* what, const std::function<void()>& f, const std::string& needle) {
    ++g_checks;
    try {
        f();
    } catch (const std::exception& e) {
        if (std::string(e.what()).find(needle) != std::string::npos) return;
        ++g_failures;
        std::printf("FAIL %s: threw \"%s\", wanted \"%s\"\n", what, e.what(), needle.c_str());
        return;
    }
    ++g_failures;
    std::printf("FAIL %s: did not throw\n", what);
}

// Mirrors of the fixture's types, to write through the addresses paths give.
struct Vec {
    float x, y, z;
};
struct Physent {
    Vec o;
    float yaw, pitch, roll;
};

struct Fixture {
    HMODULE module = nullptr;
    std::wstring path, dir;
    std::uintptr_t base = 0;
    std::uint64_t size = 0;
};

Fixture LoadFixture() {
    Fixture f;
    f.path = UHT_PDB_FIXTURE;
    f.dir = f.path.substr(0, f.path.find_last_of(L"\\/"));
    f.module = LoadLibraryW(f.path.c_str());
    if (!f.module) {
        std::printf("FAIL: cannot load %ls (win32 %lu)\n", f.path.c_str(), GetLastError());
        std::exit(1);
    }
    MODULEINFO info{};
    GetModuleInformation(GetCurrentProcess(), f.module, &info, sizeof(info));
    f.base = reinterpret_cast<std::uintptr_t>(info.lpBaseOfDll);
    f.size = info.SizeOfImage;
    return f;
}

template <class T>
T* Export(const Fixture& f, const char* name) {
    return reinterpret_cast<T*>(GetProcAddress(f.module, name));
}

void TestSymbols(const Fixture& f, const Symbols& s) {
    const Symbol cl = s.Find("cl");
    CHECK(!cl.function);
    CHECK(cl.address == reinterpret_cast<std::uintptr_t>(Export<void>(f, "cl")));
    CHECK(cl.type.kind == Kind::Struct && cl.type.name == "Client");

    const Symbol fov = s.Find("game::fov");
    CHECK(fov.function && fov.type.kind == Kind::Function);
    CHECK(s.Target(fov.type).kind == Kind::Int);

    // A typedef is followed to the struct it names.
    const Member refdef = s.FindMember(cl.type, "refdef");
    CHECK(refdef.type.kind == Kind::Struct && refdef.type.name == "Refdef");
    // A member of a base class, at the base's offset within the struct.
    if (!SkippedUnderWine("dbghelp lists no base classes, so Refdef's magic, from Header, is not found")) {
        const Member magic = s.FindMember(refdef.type, "magic");
        CHECK(magic.offset == 0 && magic.type.kind == Kind::Int);
    }
    if (UnderWine())
        CheckThrows("base member under Wine", [&] { s.FindMember(refdef.type, "magic"); }, "Refdef has no member magic (under Wine,");
    const Member vieworg = s.FindMember(refdef.type, "vieworg");
    CHECK(vieworg.type.kind == Kind::Array && s.Count(vieworg.type) == 3 && s.Target(vieworg.type).kind == Kind::Float);
    const Member mode = s.FindMember(refdef.type, "mode");
    CHECK(mode.bitWidth == 5 && mode.bitPosition == 3);

    // An enum's members by name.
    const Symbol connState = s.Find("connState");
    CHECK(connState.type.kind == Kind::Int && s.Enumerator(connState.type, "ca_active") == 7);
    CHECK(s.Enumerator(connState.type, "ca_disconnected") == 0);
    CheckThrows("no such enum member", [&] { s.Enumerator(connState.type, "ca_loading"); }, "has no member ca_loading");
    CheckThrows("not an enum", [&] { s.Enumerator(cl.type, "ca_active"); }, "is not an enum");
    // An enumerator by its name alone, whichever enum it is in, named or not.
    CHECK(s.Constant("TAG_MUZZLE") == 2);
    if (!SkippedUnderWine("dbghelp leaves out the enum with no name that RAY_CLIPMAT and RAY_POLY are in"))
        CHECK(s.Constant("RAY_CLIPMAT") == 8 && s.Constant("RAY_POLY") == 5);
    if (UnderWine())
        CheckThrows("enumerator with no enum under Wine", [&] { s.Constant("RAY_CLIPMAT"); }, "member RAY_CLIPMAT (under Wine,");
    // Which enum comes first is dbghelp's order, which Wine's does not share.
    std::string twice;
    try {
        s.Constant("ca_active");
    } catch (const std::exception& e) {
        twice = e.what();
    }
    CHECK(twice == "enumerator ca_active is 7 in one enum and 2 in another" ||
          twice == "enumerator ca_active is 2 in one enum and 7 in another");
    CheckThrows("no such enumerator", [&] { s.Constant("TAG_NONE"); }, "no enum in the PDB has a member TAG_NONE");

    CHECK(s.FindMember(cl.type, "paused").type.kind == Kind::Bool);
    CHECK(s.FindMember(cl.type, "scale").type.kind == Kind::Float && s.FindMember(cl.type, "scale").type.size == 8);

    // The function pointer's signature.
    const Symbol rf = s.Find("R_RenderFrame");
    CHECK(!rf.function && rf.type.kind == Kind::Pointer);
    const std::vector<Type> params = s.Params(s.Target(rf.type));
    CHECK(params.size() == 1 && params[0].kind == Kind::Pointer && s.Target(params[0]).name == "Refdef");

    CheckThrows("missing symbol", [&] { s.Find("nothing_here"); }, "no symbol nothing_here");
    CheckThrows("bare namespaced name", [&] { s.Find("twin"); }, "no symbol twin");
    CHECK(*reinterpret_cast<int*>(s.Find("two::twin").address) == 2);
    CheckThrows("overload", [&] { s.Find("Overloaded"); }, "2 symbols named Overloaded");
    // An overload by the types of its arguments.
    CHECK(s.Find("Overloaded(int)").address != s.Find("Overloaded( float )").address);
    CHECK(s.Params(s.Find("Overloaded(float)").type)[0].kind == Kind::Float);
    CheckThrows("no such overload", [&] { s.Find("Overloaded(double)"); }, "no function Overloaded(double); it has Overloaded(");
    CheckThrows("overload by no arguments", [&] { s.Find("Overloaded()"); }, "no function Overloaded()");
    CheckThrows("unclosed argument list", [&] { s.Find("Overloaded(int"); }, "one pair of brackets at the end");
    CheckThrows("empty argument type", [&] { s.Find("Mix(int,)"); }, "an argument type is missing");
    CheckThrows("argument list alone", [&] { s.Find("(int)"); }, "follows a function's name");
    // A struct pointer through its typedef, a member function without its this,
    // and a function with no arguments.
    if (!SkippedUnderWine("dbghelp does not say whether a pointer is a reference, so RenderFrameImpl(Refdef *) is refused"))
        CHECK(s.Find("RenderFrameImpl(Refdef *)").function);
    if (UnderWine()) {
        CheckThrows("pointer argument type under Wine", [&] { s.Find("RenderFrameImpl(Refdef *)"); },
                    "under Wine, dbghelp does not say whether a pointer is a reference");
        // A pointer is no plain type, so a list without one passes over it.
        CheckThrows("plain argument type against a pointer under Wine", [&] { s.Find("RenderFrameImpl(int)"); },
                    "no function RenderFrameImpl(int); it has RenderFrameImpl(a pointer)");
        CheckThrows("pattern under Wine", [&] { s.Find("Emitter::Em*"); }, "names functions by a pattern");
    }
    if (!SkippedUnderWine("dbghelp gives a member function no this pointer, so Emitter::Emit is refused"))
        CHECK(s.Find("Emitter::Emit(float)").function);
    if (UnderWine()) {
        CheckThrows("member function under Wine", [&] { s.Find("Emitter::Emit(float)"); }, "Emitter::Emit is a member of a class");
        CheckThrows("static member function under Wine", [&] { s.Find("Emitter::Count"); }, "Emitter::Count is a member of a class");
    }
    CHECK(s.Find("game::fov()").function);
    CHECK(s.Find("hud::hasinput(bool, bool)").function);
    CHECK(s.Find("hud::negative(int)").function);
    CheckThrows("missing member", [&] { s.FindMember(cl.type, "nope"); }, "Client has no member nope");
    // A base class's own refusal reaches the caller, not a "has no member".
    if (!SkippedUnderWine("dbghelp lists no base classes, so Header::version is not seen as static"))
        CheckThrows("static member of a base", [&] { s.FindMember(refdef.type, "version"); }, "Header::version is static");
    // A struct's own member hides its base's of the same name.
    CHECK(s.FindMember(s.Find("shadow").type, "magic").offset == sizeof(int));
}

void TestPaths(const Fixture& f, const Symbols& s) {
    const cameraunlock::memory::ProcessMemory mem;
    auto* cl = Export<unsigned char>(f, "cl");
    const auto bind = [&](const char* text) { return Path::Parse(text).Bind(s); };

    // Client: state at 0, refdef (Header.magic, x, y, fov_x, vieworg, viewangles, bits).
    const Bound state = bind("cl.state");
    state.RequireNumber();
    *reinterpret_cast<int*>(cl) = 7;
    CHECK(state.Number(mem) == 7.0);

    // An index named by an enumerator binds as its value.
    CHECK(bind("cl.frames[TAG_MUZZLE].fov_x").Address(mem) == bind("cl.frames[2].fov_x").Address(mem));
    CHECK(bind("cl.frames[ TAG_MUZZLE ].fov_x").Text() == "cl.frames[ TAG_MUZZLE = 2 ].fov_x");
    CHECK(bind("game::player1[TAG_CAMERA].frames[TAG_MUZZLE].fov_x").Text() ==
          "game::player1[TAG_CAMERA = 0].frames[TAG_MUZZLE = 2].fov_x");
    CheckThrows("index enumerator missing", [&] { bind("cl.frames[TAG_NONE].fov_x"); }, "no enum in the PDB has a member TAG_NONE");
    if (!SkippedUnderWine("dbghelp leaves out the enum with no name that RAY_CLIPMAT is in"))
        CheckThrows("index enumerator past the array", [&] { bind("cl.frames[RAY_CLIPMAT]"); }, "index 8 is past the array's 4");

    const Bound fovx = bind("cl.refdef.fov_x");
    const Bound org1 = bind("cl.refdef.vieworg[1]");
    *reinterpret_cast<float*>(*fovx.Address(mem)) = 87.5f;
    *reinterpret_cast<float*>(*org1.Address(mem)) = -3.25f;
    CHECK(fovx.Number(mem) == 87.5);
    CHECK(org1.Number(mem) == -3.25);
    CHECK(*org1.Address(mem) == *bind("cl.refdef.vieworg").Address(mem) + 4);

    // Bitfields, unsigned and signed.
    const Bound modeBits = bind("cl.refdef.mode");
    const Bound delta = bind("cl.refdef.delta");
    unsigned& bits = *reinterpret_cast<unsigned*>(*modeBits.Address(mem));
    bits = (21u << 3) | 5u | (0xEu << 8);
    CHECK(modeBits.Number(mem) == 21.0);
    CHECK(bind("cl.refdef.flags").Number(mem) == 5.0);
    CHECK(delta.Number(mem) == -2.0);

    // Pointers are followed where a member is taken of them; a null one reads as nothing.
    const Bound current = bind("cl.current.fov_x");
    CHECK(!current.Number(mem));
    *reinterpret_cast<void**>(*bind("cl.current").Address(mem)) = reinterpret_cast<void*>(*bind("cl.frames[2]").Address(mem));
    *reinterpret_cast<float*>(*bind("cl.frames[2].fov_x").Address(mem)) = 66.0f;
    CHECK(current.Number(mem) == 66.0);
    CHECK(bind("cl.current").Number(mem) == static_cast<double>(*bind("cl.frames[2]").Address(mem)));
    CHECK(bind("game::player1.frames[2].fov_x").Number(mem) == 66.0);
    CHECK(bind("camera1.o.y").Address(mem) == bind("camera.o.y").Address(mem));
    CHECK(!bind("noRefdef.x").Address(mem));

    // Calls with integer arguments, read by return type.
    CHECK(bind("game::fov()").Number(mem) == 90.0);
    CHECK(bind("game::inzoom()").Number(mem) == 1.0);
    CHECK(bind("hud::hasinput(false, true)").Number(mem) == 710.0);
    CHECK(bind("hud::hasinput(true,false)").Number(mem) == 701.0);
    CHECK(bind("hud::negative(0x10)").Number(mem) == -16.0);
    CHECK(bind("game::zoomfov()").Number(mem) == 37.5);
    *reinterpret_cast<double*>(*bind("cl.scale").Address(mem)) = 2.5;
    CHECK(bind("game::scale()").Number(mem) == 2.5);

    // A hooked function's argument, typed by the function pointer's signature.
    const std::vector<Type> params = s.Params(s.Target(s.Find("R_RenderFrame").type));
    const Bound arg = Path::Parse("arg0.vieworg[1]").Bind(s, params);
    const std::uint64_t args[4] = {*bind("cl.refdef").Address(mem), 0, 0, 0};
    CHECK(arg.Number(mem, args) == -3.25);
    CHECK(*arg.Address(mem, args) == *org1.Address(mem));

    CheckThrows("data called", [&] { bind("cl()"); }, "cl is data, not a function");
    CheckThrows("function not called", [&] { bind("game::fov"); }, "call it as game::fov()");
    CheckThrows("argument count", [&] { bind("hud::hasinput(true)"); }, "takes 2 arguments, given 1");
    CheckThrows("float argument", [&] { bind("SetView(1, 2)"); }, "takes a float");
    CheckThrows("index past end", [&] { bind("cl.frames[4]"); }, "past the array's 4");
    CheckThrows("member of int", [&] { bind("cl.state.x"); }, "not a struct");
    CheckThrows("struct number", [&] { bind("cl.refdef").RequireNumber(); }, "not a number");
    CheckThrows("argument out of range", [&] { Path::Parse("arg1.x").Bind(s, params); }, "takes 1 arguments");
    CheckThrows("syntax", [&] { Path::Parse("cl..state"); }, "expected a name");
    CheckThrows("syntax", [&] { Path::Parse("hud::hasinput(true"); }, "expected ')'");
    CheckThrows("message names the path", [&] { bind("cl.refdef.nope"); }, "path \"cl.refdef.nope\": Refdef has no member nope");
}

struct Drawn {
    int w, h;
    float x, y, blend;
    double scale;
    int tag;
};

std::optional<Bound> g_crossX;
std::uint64_t g_seen[8];

std::uint64_t MoveCross(int slot, std::uint64_t* args) {
    std::memcpy(g_seen, args, sizeof(g_seen));
    g_crossX->SetArg(args, 0.25);
    return uht::pdb::detour::CallOriginal(slot, args);
}

std::uint64_t PassOn(int slot, std::uint64_t* args) { return uht::pdb::detour::CallOriginal(slot, args); }

// A detour hands its handler float register and stack arguments as they came,
// passes on what the handler leaves, and gives back a float return.
void TestDetours(const Fixture& f, const Symbols& s) {
    namespace detour = ::uht::pdb::detour;
    const cameraunlock::memory::ProcessMemory mem;
    const Symbol draw = s.Find("DrawCross");
    detour::Target target = detour::Hookable(s, draw.type, "DrawCross");
    target.address = draw.address;
    CHECK(target.params.size() == 7);
    g_crossX = Path::Parse("arg2").Bind(s, target.params);
    CHECK(g_crossX->IsBareArg() && g_crossX->Leaf().kind == Kind::Float);
    // The view's angles are written where they are read, so a float with no address is refused.
    CheckThrows("view float with no address", [&] { uht::pdb::BindFloat(s, Path::Parse("arg2"), target.params); }, "no address");
    const Bound y = Path::Parse("arg3").Bind(s, target.params), blend = Path::Parse("arg4").Bind(s, target.params),
                scale = Path::Parse("arg5").Bind(s, target.params), tag = Path::Parse("arg6").Bind(s, target.params);
    detour::Install(0, target, &MoveCross, "DrawCross");

    auto* call = Export<void(int, int, float, float, float, double, int)>(f, "DrawCross");
    call(1280, 720, 0.5f, 0.75f, 0.125f, -2.5, 77);
    const Drawn& got = *Export<Drawn>(f, "drawn");
    CHECK(got.w == 1280 && got.h == 720);
    CHECK(got.x == 0.25f);
    CHECK(got.y == 0.75f && got.blend == 0.125f && got.scale == -2.5 && got.tag == 77);
    CHECK(y.Number(mem, g_seen) == 0.75);
    CHECK(blend.Number(mem, g_seen) == 0.125);
    CHECK(scale.Number(mem, g_seen) == -2.5);
    CHECK(tag.Number(mem, g_seen) == 77.0);

    const Symbol mix = s.Find("Mix");
    detour::Target mt = detour::Hookable(s, mix.type, "Mix");
    mt.address = mix.address;
    detour::Install(1, mt, &PassOn, "Mix");
    CHECK(Export<float(int, float)>(f, "Mix")(3, 0.5f) == 3.5f);

    CHECK(detour::Hookable(s, s.Find("SetView").type, "SetView").params.size() == 2);

    // A member function takes its this pointer first; a static one has none.
    if (!SkippedUnderWine("dbghelp gives a member function no this pointer, so Emitter's functions are refused")) {
        const std::vector<Type> emit = detour::Hookable(s, s.Find("Emitter::Emit").type, "Emitter::Emit").params;
        CHECK(emit.size() == 2 && emit[0].kind == Kind::Pointer && emit[1].kind == Kind::Float);
        CHECK(Path::Parse("arg0.from").Bind(s, emit).Leaf().name == "Vec");
        CHECK(detour::Hookable(s, s.Find("Emitter::Count").type, "Emitter::Count").params.size() == 1);
    }
    CheckThrows("struct argument", [&] { detour::Hookable(s, s.Find("ByValue").type, "ByValue"); },
                "ByValue takes a Vec; a hook passes on numbers and pointers only");
}

// ProjectToScreen against points placed in the view's own frame.
void TestScreen() {
    namespace ue = ::cameraunlock::unreal;
    std::mt19937 rng(99);
    std::uniform_real_distribution<double> angle(-170, 170), pitch(-80, 80), pos(-3000, 3000), off(-0.9, 0.9);
    for (int i = 0; i < 200; ++i) {
        const Vec3 at{pos(rng), pos(rng), pos(rng)};
        const Rot rot{pitch(rng), angle(rng), angle(rng) / 4};
        const double hfov = 60 + (i % 60), aspect = i % 2 ? 16.0 / 9.0 : 4.0 / 3.0;
        const double tx = std::tan(hfov * 3.14159265358979323846 / 360.0), ty = tx / aspect;
        const double sx = off(rng), sy = off(rng), depth = 50 + i * 10;
        const ue::FVector world = ue::QuatRotateVec(ue::QuatFromEulerDeg(rot.pitch, rot.yaw, rot.roll),
                                                    {depth, sx * tx * depth, sy * ty * depth});
        const auto p = uht::pdb::ProjectToScreen({at.x + world.X, at.y + world.Y, at.z + world.Z}, at, rot, hfov, aspect);
        CHECK(p.has_value());
        if (!p) continue;
        CHECK_NEAR(p->x, 0.5 + 0.5 * sx, 1e-9);
        CHECK_NEAR(p->y, 0.5 - 0.5 * sy, 1e-9);
        const ue::FVector behind = ue::QuatRotateVec(ue::QuatFromEulerDeg(rot.pitch, rot.yaw, rot.roll), {-depth, 0, 0});
        CHECK(!uht::pdb::ProjectToScreen({at.x + behind.X, at.y + behind.Y, at.z + behind.Z}, at, rot, hfov, aspect));
    }
    const Vec3 f = uht::pdb::Forward({0, 90, 0});
    CHECK_NEAR(f.x, 0, 1e-12);
    CHECK_NEAR(f.y, 1, 1e-12);
}

// A turn of 3D space as a matrix that multiplies column vectors.
struct Turn {
    double m[3][3];
    Turn operator*(const Turn& o) const {
        Turn out{};
        for (int row = 0; row < 3; ++row)
            for (int col = 0; col < 3; ++col)
                for (int k = 0; k < 3; ++k) out.m[row][col] += m[row][k] * o.m[k][col];
        return out;
    }
};

// A right-handed turn of `degrees` about coordinate axis `axis` (0 x, 1 y, 2 z).
Turn AboutAxis(int axis, double degrees) {
    const double t = degrees * 3.14159265358979323846 / 180.0;
    const int i = (axis + 1) % 3, j = (axis + 2) % 3;
    Turn out{};
    out.m[axis][axis] = 1;
    out.m[i][i] = std::cos(t), out.m[i][j] = -std::sin(t);
    out.m[j][i] = std::sin(t), out.m[j][j] = std::cos(t);
    return out;
}

// The forward, right and up axes Quake II's angle convention gives a view with
// `angles` [pitch, yaw, roll] in degrees. Its axes are x forward, y left and z
// up, and a view is yawed left about up, then pitched down about its own left,
// then rolled right about its own forward.
void QuakeConventionAxes(const double angles[3], double forward[3], double right[3], double up[3]) {
    const Turn view = AboutAxis(2, angles[1]) * AboutAxis(1, angles[0]) * AboutAxis(0, angles[2]);
    for (int k = 0; k < 3; ++k) {
        forward[k] = view.m[k][0];
        right[k] = -view.m[k][1];  // the second column is where the view's left points
        up[k] = view.m[k][2];
    }
}

// The forward, right and up axes the Cube engine's angle convention gives a
// view with `yaw`, `pitch` and `roll` in degrees. Its axes are x left, y
// forward and z up, and a view is yawed right about up, then pitched up about
// its own x, then rolled right about its own forward. The axes are left-handed,
// so AboutAxis's positive turn about z is a yaw to the right, and a roll to the
// right is a negative turn about y.
void CubeConventionAxes(double yaw, double pitch, double roll, double forward[3], double right[3], double up[3]) {
    const Turn view = AboutAxis(2, yaw) * AboutAxis(0, pitch) * AboutAxis(1, -roll);
    for (int k = 0; k < 3; ++k) {
        forward[k] = view.m[k][1];
        right[k] = -view.m[k][0];  // the first column is where the view's left points
        up[k] = view.m[k][2];
    }
}

namespace ue = ::cameraunlock::unreal;

// The shared frame is Unreal's, so Unreal's own rotator maths gives its axes.
void UnrealAxes(const Rot& rot, double f[3], double r[3], double u[3]) {
    const ue::FQuat4d q = ue::QuatFromEulerDeg(rot.pitch, rot.yaw, rot.roll);
    const ue::FVector vf = ue::QuatRotateVec(q, {1, 0, 0}), vr = ue::QuatRotateVec(q, {0, 1, 0}),
                      vu = ue::QuatRotateVec(q, {0, 0, 1});
    f[0] = vf.X, f[1] = vf.Y, f[2] = vf.Z;
    r[0] = vr.X, r[1] = vr.Y, r[2] = vr.Z;
    u[0] = vu.X, u[1] = vu.Y, u[2] = vu.Z;
}

// For random views, the game's own basis carried into Unreal's axes by the
// convention's position mapping matches the basis of the rotator it converts
// to, and the conversion round-trips.
void TestConvention(Convention c, const std::function<void(const GameView&, double[3], double[3], double[3])>& basis) {
    std::mt19937 rng(1234);
    std::uniform_real_distribution<double> angle(-170, 170), pitch(-85, 85), pos(-5000, 5000);
    for (int i = 0; i < 200; ++i) {
        GameView v;
        v.pitch = pitch(rng), v.yaw = angle(rng), v.roll = angle(rng) / 4;
        v.pos[0] = pos(rng), v.pos[1] = pos(rng), v.pos[2] = pos(rng);
        double gf[3], gr[3], gu[3];
        basis(v, gf, gr, gu);
        Vec3 loc;
        Rot rot;
        ToUnreal(c, v, 2.0, loc, rot);
        double uf[3], ur[3], uu[3];
        UnrealAxes(rot, uf, ur, uu);
        // A direction maps as a position does, without the scale.
        const auto carry = [&](const double g[3], double out[3]) {
            GameView d;
            std::memcpy(d.pos, g, sizeof(d.pos));
            Vec3 l;
            Rot unused;
            ToUnreal(c, d, 1.0, l, unused);
            out[0] = l.x, out[1] = l.y, out[2] = l.z;
        };
        double cf[3], cr[3], cu[3];
        carry(gf, cf), carry(gr, cr), carry(gu, cu);
        for (int k = 0; k < 3; ++k) {
            CHECK_NEAR(cf[k], uf[k], 1e-9);
            CHECK_NEAR(cr[k], ur[k], 1e-9);
            CHECK_NEAR(cu[k], uu[k], 1e-9);
        }
        const GameView back = FromUnreal(c, loc, rot, 2.0);
        CHECK_NEAR(back.pitch, v.pitch, 1e-9);
        CHECK_NEAR(back.yaw, v.yaw, 1e-9);
        CHECK_NEAR(back.roll, v.roll, 1e-9);
        for (int k = 0; k < 3; ++k) CHECK_NEAR(back.pos[k], v.pos[k], 1e-9);
    }
}

namespace pp = ::uht::pdb::profile;

const std::string kTooManyHooks = "at most " + std::to_string(::uht::pdb::detour::kSlots) + " hooks";

// The fixture's Raycast puts a wall across its x = 10. In the cube convention
// at 12.5 cm a unit, the game's +x is the shared frame's -y.
void TestLean(const Fixture& f, const Symbols& s) {
    namespace math = ::cameraunlock::math;
    pp::Trace spec = pp::ParseTrace("Raycast(from, direction, distance, 19, 0, 0)");
    spec.normal = Path::Parse("hitnormal");
    const lean::Trace trace(s, spec, 10.0, Convention::Cube, 12.5);
    CHECK(trace.Describe().find("Raycast, 6 arguments, normal hitnormal") != std::string::npos);

    const auto hit = trace.Cast(math::Vec3(0, 0, 0), math::Vec3(0, -1, 0), 200.0f);
    CHECK(hit.queried && hit.hit);
    CHECK_NEAR(hit.distance, 125.0, 1e-3);
    CHECK_NEAR(hit.normal.x, 0.0, 1e-6);
    CHECK_NEAR(hit.normal.y, 1.0, 1e-6);
    CHECK(*Export<int>(f, "raymode") == 19 && *Export<int>(f, "raysize") == 0 && *Export<void*>(f, "raylist") == nullptr);
    if (!SkippedUnderWine("dbghelp leaves out the enum with no name that the trace's RAY_CLIPMAT and RAY_POLY are in")) {
        pp::Trace named = pp::ParseTrace("Raycast(from, direction, distance, RAY_CLIPMAT | RAY_POLY, 0, 0)");
        named.normal = Path::Parse("hitnormal");
        const lean::Trace t(s, named, 10.0, Convention::Cube, 12.5);
        CHECK(t.Describe().find("RAY_CLIPMAT | RAY_POLY = 13") != std::string::npos);
        *Export<int>(f, "raymode") = 0;
        CHECK(t.Cast(math::Vec3(0, 0, 0), math::Vec3(0, -1, 0), 200.0f).hit && *Export<int>(f, "raymode") == 13);
    }
    CheckThrows("trace enumerator missing",
                [&] { lean::Trace(s, pp::ParseTrace("Raycast(from, direction, distance, RAY_NONE, 0, 0)"), 10, Convention::Cube, 12.5); },
                "no enum in the PDB has a member RAY_NONE");

    const auto closer = trace.Cast(math::Vec3(0, -50, 0), math::Vec3(0, -1, 0), 200.0f);
    CHECK(closer.hit);
    CHECK_NEAR(closer.distance, 75.0, 1e-3);
    const auto short_ = trace.Cast(math::Vec3(0, 0, 0), math::Vec3(0, -1, 0), 100.0f);
    CHECK(short_.queried && !short_.hit);
    const auto away = trace.Cast(math::Vec3(0, 0, 0), math::Vec3(0, 1, 0), 200.0f);
    CHECK(away.queried && !away.hit);
    // 100.1 cm is 8.008 units, which a float rounds down: the game's answer of
    // the distance it was handed is still a miss.
    const auto rounded = trace.Cast(math::Vec3(0, 0, 0), math::Vec3(0, 1, 0), 100.1f);
    CHECK(rounded.queried && !rounded.hit);

    // The sweep holds a lean of 200 cm towards the wall 125 cm off at 125 less
    // the 10 cm radius, and leaves one along the wall alone.
    const uht::view::LeanQuery query = const_cast<lean::Trace&>(trace).Query();
    const auto blocked = query.query(query.context, math::Vec3(0, 0, 0), math::Vec3(0, -1, 0), 200.0f);
    CHECK(blocked.queried && blocked.blocked);
    CHECK_NEAR(blocked.distance, 115.0, 1e-3);
    const auto along = query.query(query.context, math::Vec3(0, 0, 0), math::Vec3(1, 0, 0), 200.0f);
    CHECK(along.queried && !along.blocked);

    CheckThrows("trace argument count", [&] { lean::Trace(s, pp::ParseTrace("Raycast(from, direction, distance, 19, 0)"), 10, Convention::Cube, 12.5); },
                "Raycast takes 6 arguments, given 5");
    CheckThrows("integer distance", [&] { lean::Trace(s, pp::ParseTrace("CastWithInt(from, direction, distance)"), 10, Convention::Cube, 12.5); },
                "argument 3 is a int32, not the float distance");
    CheckThrows("vector in an integer", [&] { lean::Trace(s, pp::ParseTrace("Raycast(from, 0, distance, direction, 0, 0)"), 10, Convention::Cube, 12.5); },
                "argument 4 is a int32, not a vector by pointer or reference");
    CheckThrows("not a function", [&] { lean::Trace(s, pp::ParseTrace("cl(from, direction, distance)"), 10, Convention::Cube, 12.5); },
                "cl is not a function");

    // A cast that fills a result: the same wall, in the quake convention at
    // 2.5 cm a unit, where the game's +x is the shared frame's +x.
    pp::Trace box = pp::ParseTrace("BoxTrace(result, from, zero, zero, to, 3)");
    box.fraction = Path::Parse("arg0.fraction");
    box.normal = Path::Parse("arg0.plane.normal");
    const lean::Trace filled(s, box, 10.0, Convention::Quake, 2.5);
    CHECK(filled.Describe().find("BoxTrace, 6 arguments, fraction arg0.fraction, normal arg0.plane.normal") != std::string::npos);
    const auto boxHit = filled.Cast(math::Vec3(0, 0, 0), math::Vec3(1, 0, 0), 50.0f);
    CHECK(boxHit.queried && boxHit.hit);
    CHECK_NEAR(boxHit.distance, 25.0, 1e-3);
    CHECK_NEAR(boxHit.normal.x, -1.0, 1e-6);
    CHECK(*Export<int>(f, "boxmask") == 3);
    const auto boxShort = filled.Cast(math::Vec3(0, 0, 0), math::Vec3(1, 0, 0), 20.0f);
    CHECK(boxShort.queried && !boxShort.hit);
    const auto boxAway = filled.Cast(math::Vec3(0, 0, 0), math::Vec3(-1, 0, 0), 50.0f);
    CHECK(boxAway.queried && !boxAway.hit);

    pp::Trace intFraction = box;
    intFraction.fraction = Path::Parse("arg0.allSolid");
    CheckThrows("integer fraction", [&] { lean::Trace(s, intFraction, 10, Convention::Quake, 2.5); },
                "fraction arg0.allSolid is a int32, not a float");
    CheckThrows("result in a float", [&] {
        pp::Trace t = pp::ParseTrace("Raycast(from, to, result, 19, 0, 0)");
        t.fraction = Path::Parse("hitnormal.x");
        lean::Trace(s, t, 10, Convention::Cube, 12.5);
    }, "argument 3 is a float, not a result by pointer");
}

// The reads and writes the hooks make through bound paths.
void TestBoundValues(const Fixture& f, const Symbols& s) {
    const cameraunlock::memory::ProcessMemory mem;
    auto* camera = Export<Physent>(f, "camera");
    auto* state = Export<int>(f, "cl");
    const auto bind = [&](const char* text) { return Path::Parse(text).Bind(s); };

    const Triple o = BindTriple(s, Path::Parse("camera.o"), {});
    CHECK(!o.layout.doubles && o.layout.offset[0] == 0 && o.layout.offset[1] == 4 && o.layout.offset[2] == 8);
    camera->o = {1.5f, -2.0f, 3.25f};
    double got[3] = {};
    CHECK(ReadTriple(o, nullptr, got) && got[0] == 1.5 && got[1] == -2.0 && got[2] == 3.25);
    const double put[3] = {4.0, 5.5, -6.0};
    WriteTriple(o, nullptr, put);
    CHECK(camera->o.x == 4.0f && camera->o.y == 5.5f && camera->o.z == -6.0f);

    const Triple org = BindTriple(s, Path::Parse("cl.refdef.vieworg"), {});
    CHECK(!org.layout.doubles && org.layout.offset[1] == 4 && org.layout.offset[2] == 8);
    CHECK(!ReadTriple(BindTriple(s, Path::Parse("noRefdef.vieworg"), {}), nullptr, got));
    CheckThrows("triple of a float", [&] { BindTriple(s, Path::Parse("camera.yaw"), {}); }, "path \"camera.yaw\" is a float, not three floats");
    CheckThrows("float of an int", [&] { BindFloat(s, Path::Parse("cl.state"), {}); }, "path \"cl.state\" is a int32, not a float");
    CheckThrows("number of a struct", [&] { BindNumber(s, Path::Parse("cl.refdef"), {}); }, "not a number");
    CHECK(Describe(bind("cl.state")) == "cl.state (int32)");

    // Unchecked writes of floats, doubles and rounded integers of the leaf's size.
    WriteFloat(bind("camera.yaw"), nullptr, 12.25);
    CHECK(camera->yaw == 12.25f);
    const Bound scale = bind("cl.scale");
    WriteNumber(scale, nullptr, 2.75);
    CHECK(scale.Number(mem) == 2.75);
    const Bound clState = bind("cl.state");
    *state = 0;
    WriteNumber(clState, nullptr, 6.5);
    CHECK(*state == 7);
    WriteNumber(clState, nullptr, -2.4);
    CHECK(*state == -2);

    // Place puts a global back with Restore; an argument is changed in the
    // hook's copy only; a global that does not read is left alone.
    *state = 3;
    const Placed placed = Place(clState, nullptr, 9.4);
    CHECK(placed.global == &clState && placed.was == 3.0 && *state == 9);
    Restore(placed, nullptr);
    CHECK(*state == 3);
    const std::vector<Type> drawParams = detour::Hookable(s, s.Find("DrawCross").type, "DrawCross").params;
    const Bound x = Path::Parse("arg2").Bind(s, drawParams);
    std::uint64_t args[8] = {0, 0, 0xAAAAAAAA00000000ull, 0, 0, 0, 0, 0};
    const Placed inArg = Place(x, args, 0.25);
    CHECK(!inArg.global);
    float placedX = 0;
    std::memcpy(&placedX, &args[2], sizeof(float));
    CHECK(placedX == 0.25f && (args[2] >> 32) == 0xAAAAAAAAull);
    const Placed unread = Place(bind("noRefdef.fov_x"), nullptr, 1.0);
    CHECK(!unread.global);
    Restore(unread, nullptr);

    // Three floats or three doubles laid out by an offset each.
    alignas(8) unsigned char buffer[32] = {};
    const ThreeFloats floats{{8, 0, 4}, false}, doubles{{0, 8, 16}, true};
    const double v[3] = {1.0, -2.5, 0.125};
    StoreThree(buffer, floats, v);
    float fs[3];
    std::memcpy(fs, buffer, sizeof(fs));
    CHECK(fs[0] == -2.5f && fs[1] == 0.125f && fs[2] == 1.0f);
    double back[3] = {};
    CHECK(LoadThree(mem, reinterpret_cast<std::uintptr_t>(buffer), floats, back) && back[0] == 1.0 && back[1] == -2.5 && back[2] == 0.125);
    StoreThree(buffer, doubles, v);
    CHECK(LoadThree(mem, reinterpret_cast<std::uintptr_t>(buffer), doubles, back) && back[0] == 1.0 && back[1] == -2.5 && back[2] == 0.125);
    CHECK(!LoadThree(mem, 0, floats, back));
}

// The turn a carried light is given: the head's turn about the same axis,
// scaled, and the angle the log reports it by.
void TestLightTurn() {
    namespace cu = ::cameraunlock::unreal;
    const cu::FVector forward{1, 0, 0};
    CHECK_NEAR(pdb::view::DegreesBetween({1, 0, 0}, {0, 1, 0}), 90.0, 1e-9);
    CHECK_NEAR(pdb::view::DegreesBetween({1, 0, 0}, {2, 0, 0}), 0.0, 1e-9);
    CHECK_NEAR(pdb::view::DegreesBetween({1, 0, 0}, {-1, 0, 0}), 180.0, 1e-9);

    const cu::FQuat4d none = cu::QuatScaleTurn({0, 0, 0, 1}, 1.5);
    CHECK(none.X == 0 && none.Y == 0 && none.Z == 0 && none.W == 1);
    const cu::FQuat4d yaw30 = cu::QuatFromEulerDeg(0, 30, 0);
    const cu::FQuat4d scaled = cu::QuatScaleTurn(yaw30, 1.5);
    CHECK_NEAR(pdb::view::DegreesBetween(forward, cu::QuatRotateVec(scaled, forward)), 45.0, 1e-9);
    const cu::FVector turned = cu::QuatRotateVec(scaled, forward);
    CHECK(turned.Y > 0);
    // The same turn written with every sign flipped scales the same way.
    const cu::FQuat4d flipped = cu::QuatScaleTurn({-yaw30.X, -yaw30.Y, -yaw30.Z, -yaw30.W}, 1.5);
    CHECK_NEAR(flipped.X, scaled.X, 1e-12);
    CHECK_NEAR(flipped.Y, scaled.Y, 1e-12);
    CHECK_NEAR(flipped.Z, scaled.Z, 1e-12);
    CHECK_NEAR(flipped.W, scaled.W, 1e-12);
    const cu::FQuat4d pitch20 = cu::QuatFromEulerDeg(20, 0, 0);
    CHECK_NEAR(pdb::view::DegreesBetween(forward, cu::QuatRotateVec(cu::QuatScaleTurn(pitch20, 0.5), forward)), 10.0, 1e-9);
}

// A pincushion warp as Red Eclipse's VisorSurface::coords undoes it (back =
// true), written as it is there (src/engine/renderfx.cpp:1202-1220).
ScreenPoint VisorCoordsBack(double cx, double cy, double aspect, double curve) {
    double tx = cx - 0.5, ty = cy - 0.5;
    const double px = tx * aspect, py = ty;
    const double m = 1.0 + curve - curve * (px * px + py * py) / (0.25 * (aspect * aspect + 1.0));
    tx *= m, ty *= m;
    return {tx + 0.5, ty + 0.5};
}

void TestPincushion() {
    std::mt19937 rng(7);
    std::uniform_real_distribution<double> at(0, 1), curve(0, 0.2);
    for (int i = 0; i < 200; ++i) {
        const double aspect = i % 3 == 0 ? 4.0 / 3.0 : i % 3 == 1 ? 16.0 / 9.0 : 32.0 / 9.0, c = curve(rng);
        const ScreenPoint p{at(rng), at(rng)};
        const ScreenPoint got = ThroughPincushion(p, c, aspect), want = VisorCoordsBack(p.x, p.y, aspect, c);
        CHECK_NEAR(got.x, want.x, 1e-12);
        CHECK_NEAR(got.y, want.y, 1e-12);
    }
    // The corners stay put, the middle is drawn smaller by 1 + curve, and no
    // curve is no warp.
    for (const ScreenPoint corner : {ScreenPoint{0, 0}, ScreenPoint{1, 0}, ScreenPoint{0, 1}, ScreenPoint{1, 1}}) {
        const ScreenPoint got = ThroughPincushion(corner, 0.08, 16.0 / 9.0);
        CHECK_NEAR(got.x, corner.x, 1e-12);
        CHECK_NEAR(got.y, corner.y, 1e-12);
    }
    const ScreenPoint inner = ThroughPincushion({0.501, 0.5}, 0.08, 16.0 / 9.0);
    CHECK_NEAR((inner.x - 0.5) / 0.001, 1.08, 1e-5);
    const ScreenPoint none = ThroughPincushion({0.3, 0.8}, 0, 16.0 / 9.0);
    CHECK_NEAR(none.x, 0.3, 1e-12);
    CHECK_NEAR(none.y, 0.8, 1e-12);
}

// A ring drawn around the crosshair moves by as far as the crosshair does,
// only in the calls its conditions pick, and not inside the map.
void TestReticleFollow(const Fixture& f, const Symbols& s) {
    namespace view = ::uht::pdb::view;
    if (SkippedUnderWine("dbghelp gives the fixture's Ring no members, and every follow here reads arg0.shape")) {
        CheckThrows("Ring's member under Wine", [&] { s.FindMember(s.Target(s.Params(s.Find("DrawRing").type)[0]), "shape"); },
                    "has no member shape (under Wine,");
        return;
    }
    const std::string text =
        "schema = 1\n[game]\nname = \"T\"\nexe = \"t.exe\"\nengine = \"pdb\"\n"
        "[view]\nhook = \"RenderFrameImpl\"\nmode = \"around\"\nconvention = \"quake\"\nunits_per_metre = 40\n"
        "position = \"arg0.vieworg\"\nangles = \"arg0.viewangles\"\nfov = \"arg0.fov_x\"\n[collision]\nenabled = false\n"
        "[reticle]\nhook = \"DrawCross\"\nx = \"arg2\"\ny = \"arg3\"\nrelative = true\nwidth = \"arg0\"\nheight = \"arg1\"\n"
        "[[reticle_follow]]\nhook = \"DrawRing\"\nx = \"arg1\"\ny = \"arg2\"\nwidth = \"hudw\"\nheight = \"hudh\"\n"
        "when = [\"ringsurface == 0\", \"arg0.shape != TAG_MUZZLE\"]\nunless_inside = \"DrawMap\"\n"
        "pincushion = \"ringcurve\"\npincushion_when = \"ringwarp == 1\"\n";
    const pp::Profile p = pp::Parse(text, "t.toml");
    bool noted = false;
    const std::string want = "reticle follow in DrawRing at arg1 (float), arg2 (float) across hudw (float) by hudh (float), when "
                             "ringsurface (int32) is 0 = 0, when arg0.shape (int32) is not TAG_MUZZLE = 2, not inside DrawMap, "
                             "through a pincushion of ringcurve (float) while ringwarp (int32) is 1 = 1";
    for (const std::string& n : view::Check(s, p)) noted = noted || n == want;
    CHECK(noted);
    if (!noted)
        for (const std::string& n : view::Check(s, p)) std::printf("  note: %s\n", n.c_str());

    // Two follows held off inside one function hook it once.
    pp::Profile twice = p;
    twice.reticleFollows.push_back(twice.reticleFollows[0]);
    std::vector<std::string> unused;
    view::g = view::State{};
    CHECK(view::BindReticleFollows(s, twice, false, unused).insides.size() == 1);
    CHECK(view::g.insides.size() == 1 && view::g.reticleFollows[1].unlessInside == std::vector<std::size_t>{0});
    view::g = view::State{};
    // Each function held off inside takes a slot of its own.
    for (int i = 0; i < detour::kSlots - 5; ++i) twice.scopes.push_back({"RenderFrameImpl"});
    CHECK(!view::Check(s, twice).empty());
    twice.reticleFollows[1].unlessInside.push_back("Mix");
    CheckThrows("follows and insides past the slots", [&] { view::Check(s, twice); }, kTooManyHooks);

    pp::Profile intX = p;
    intX.reticleFollows[0].x = Path::Parse("ringsurface");
    CHECK(!view::Check(s, intX).empty());
    pp::Profile argInt = p;
    argInt.reticleFollows[0].x = Path::Parse("arg0.shape");
    CHECK(!view::Check(s, argInt).empty());
    pp::Profile notPlace = p;
    notPlace.reticleFollows[0].x = Path::Parse("arg0");
    CheckThrows("follow x a pointer", [&] { view::Check(s, notPlace); }, "[[reticle_follow]] DrawRing arg0 is a");
    pp::Profile noInside = p;
    noInside.reticleFollows[0].unlessInside = {"NoSuchDraw"};
    CheckThrows("follow inside a missing function", [&] { view::Check(s, noInside); }, "NoSuchDraw");
    pp::Profile badWhen = p;
    badWhen.reticleFollows[0].when[1].value = "NO_SUCH_SHAPE";
    CheckThrows("follow when names no enumerator", [&] { view::Check(s, badWhen); }, "no enum in the PDB has a member NO_SUCH_SHAPE");

    // In the running hooks: the head turned 20 degrees right and 10 down.
    view::g = view::State{};
    std::vector<std::string> notes;
    const detour::Target cross = view::BindReticle(s, p, false, notes);
    (void)cross;
    const view::ReticleFollowTargets targets = view::BindReticleFollows(s, p, false, notes);
    CHECK(targets.follows.size() == 1 && targets.insides.size() == 1);
    view::g.reticleFollowSlot = detour::kSlots - 2;
    view::g.insideSlot = detour::kSlots - 1;
    detour::Install(view::g.reticleFollowSlot, targets.follows[0], &view::ReticleFollowHook, "DrawRing");
    detour::Install(view::g.insideSlot, targets.insides[0], &view::InsideHook, "DrawMap");
    const double fov = 90, aspect = 16.0 / 9.0, distance = p.reticle->shared.distanceCm;
    view::g.pose = view::Pose{{0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {-10, 20, 0}, fov, std::nullopt};
    const auto at = ProjectToScreen({distance, 0, 0}, {0, 0, 0}, {-10, 20, 0}, fov, aspect);
    CHECK(at && at->x < 0.5 && at->y < 0.5);

    struct Ring {
        int shape;
    };
    auto* draw = Export<void(Ring*, float, float)>(f, "DrawRing");
    auto* map = Export<void(Ring*)>(f, "DrawMap");
    float& ringx = *Export<float>(f, "ringx");
    float& ringy = *Export<float>(f, "ringy");
    int& surface = *Export<int>(f, "ringsurface");
    int& warp = *Export<int>(f, "ringwarp");
    const float curve = *Export<float>(f, "ringcurve");
    Ring ring{0};
    draw(&ring, 0.75f, 0.5f);
    CHECK_NEAR(ringx, 0.75 + (at->x - 0.5) * aspect, 1e-5);
    CHECK_NEAR(ringy, 0.5 + (at->y - 0.5), 1e-5);
    ring.shape = 2;
    draw(&ring, 0.75f, 0.5f);
    CHECK(ringx == 0.75f && ringy == 0.5f);
    ring.shape = 0;
    surface = 1;
    draw(&ring, 0.75f, 0.5f);
    CHECK(ringx == 0.75f && ringy == 0.5f);
    surface = 0;
    map(&ring);
    CHECK(ringx == 0.25f && ringy == 0.5f);
    warp = 1;
    draw(&ring, 0.75f, 0.5f);
    const ScreenPoint warped = VisorCoordsBack(at->x, at->y, aspect, curve);
    CHECK_NEAR(ringx, 0.75 + (warped.x - 0.5) * aspect, 1e-5);
    CHECK_NEAR(ringy, 0.5 + (warped.y - 0.5), 1e-5);
    warp = 0;
    view::g.pose->rotation = {0, 180, 0};
    ringx = ringy = -1;
    draw(&ring, 0.75f, 0.5f);
    CHECK(ringx == -1 && ringy == -1);
    view::g.pose.reset();
    draw(&ring, 0.75f, 0.5f);
    CHECK(ringx == 0.75f && ringy == 0.5f);
    view::g = view::State{};
}

void TestSearchPath() {
    CHECK(SearchPath(L"C:\\game", {}) == L"C:\\game");
    CHECK(SearchPath(L"C:\\game", {"bin", "..\\..\\pdbs"}) == L"C:\\game;C:\\game\\bin;C:\\game\\..\\..\\pdbs");
    // The profile's folders are UTF-8.
    CHECK(SearchPath(L"C:\\game", {"caf\xc3\xa9"}) == L"C:\\game;C:\\game\\caf\u00e9");
}

// A whole profile with a lean trace and a carried light binds against the fixture.
void TestBindAll(const Symbols& s) {
    const pp::Profile p = pp::Parse(
        "schema = 1\n[game]\nname = \"T\"\nexe = \"t.exe\"\nengine = \"pdb\"\n"
        "[view]\nhook = \"RenderFrameImpl\"\nmode = \"around\"\nconvention = \"quake\"\nunits_per_metre = 40\n"
        "position = \"arg0.vieworg\"\nangles = \"arg0.viewangles\"\nfov = \"arg0.fov_x\"\nframe = \"cl.state\"\n"
        "[collision]\ntrace = \"Raycast(from, direction, distance, 19, 0, 0)\"\nnormal = \"hitnormal\"\n"
        "[[follow]]\ncomponent = \"torch\"\nhook = \"PlaceLight\"\nowner = \"arg0.owner\"\nfrom = \"arg0.from\"\nto = \"arg0.to\"\n",
        "t.toml");
    const std::vector<std::string> notes = pdb::view::Check(s, p);
    bool lean = false, follow = false;
    for (const std::string& n : notes) {
        lean = lean || n.find("lean trace Raycast") != std::string::npos;
        follow = follow || n.find("follow torch (pointer) placed by PlaceLight for arg0.owner (pointer)") != std::string::npos;
    }
    CHECK(lean && follow);

    pp::Profile bad = p;
    bad.followHooks[0].owner = Path::Parse("arg0.from.x");
    CheckThrows("follow owner not a pointer", [&] { pdb::view::Check(s, bad); }, "must both be pointers");
    pp::Profile crowded = p;
    for (int i = 0; i < detour::kSlots - 1; ++i) {
        crowded.followHooks.push_back(crowded.followHooks[0]);
        crowded.follows.push_back(crowded.follows[0]);
    }
    CheckThrows("more hooks than slots", [&] { pdb::view::Check(s, crowded); }, kTooManyHooks);
    crowded.followHooks.pop_back();
    crowded.follows.pop_back();
    int followNotes = 0;
    for (const std::string& n : pdb::view::Check(s, crowded)) followNotes += n.find("follow torch") != std::string::npos;
    CHECK(followNotes == detour::kSlots - 1);

    // Quake II's shapes: a cast that fills a result, a light aimed by angles,
    // and a crosshair an integer offset from the centre.
    const pp::Profile q = pp::Parse(
        "schema = 1\n[game]\nname = \"T\"\nexe = \"t.exe\"\nengine = \"pdb\"\n"
        "[view]\nhook = \"RenderFrameImpl\"\nmode = \"around\"\nconvention = \"quake\"\nunits_per_metre = 40\n"
        "position = \"arg0.vieworg\"\nangles = \"arg0.viewangles\"\nfov = \"game::fovSetting\"\n"
        "[collision]\ntrace = \"BoxTrace(result, from, zero, zero, to, 1)\"\nfraction = \"arg0.fraction\"\nnormal = \"arg0.plane.normal\"\n"
        "[[follow]]\ncomponent = \"cl.refdef.viewangles\"\nhook = \"Mix\"\n"
        "[reticle]\nhook = \"DrawCross\"\nx = \"ch_x.integer\"\ny = \"game::fovSetting\"\nrelative = true\n"
        "width = \"arg0\"\nheight = \"arg1\"\nfov = \"cl.refdef.fov_x\"\n",
        "q.toml");
    const std::vector<std::string> qn = pdb::view::Check(s, q);
    bool box = false, angles = false, offset = false;
    for (const std::string& n : qn) {
        box = box || n.find("lean trace BoxTrace, 6 arguments, fraction arg0.fraction") != std::string::npos;
        angles = angles || n.find("follow the light aimed by cl.refdef.viewangles (array) in Mix") != std::string::npos;
        offset = offset || n.find("reticle in DrawCross at ch_x.integer (int32), game::fovSetting (int32) across arg0 (int32) by "
                                  "arg1 (int32), fov cl.refdef.fov_x (float)") != std::string::npos;
    }
    CHECK(box && angles && offset);
    if (!(box && angles && offset))
        for (const std::string& n : qn) std::printf("  note: %s\n", n.c_str());

    // A crosshair drawn only in the calls where an argument holds a value: an
    // enumerator read off the PDB, or a whole number.
    pp::Profile only = q;
    only.reticle->when = pp::Condition{Path::Parse("arg6"), "", true};
    const auto whenNote = [&](const std::string& value, const std::string& note) {
        only.reticle->when->value = value;
        bool seen = false;
        for (const std::string& n : pdb::view::Check(s, only)) seen = seen || n.find(note) != std::string::npos;
        CHECK(seen);
    };
    whenNote("TAG_MUZZLE", ", when arg6 (int32) is TAG_MUZZLE = 2");
    whenNote("-3", ", when arg6 (int32) is -3 = -3");
    only.reticle->when->value = "TAG_NONE";
    CheckThrows("when names no enumerator", [&] { pdb::view::Check(s, only); }, "no enum in the PDB has a member TAG_NONE");
    only.reticle->when->value = "-";
    CheckThrows("when a lone minus", [&] { pdb::view::Check(s, only); }, "- is not a whole number");
    whenNote("0x10", ", when arg6 (int32) is 0x10 = 16");
    only.reticle->when->equal = false;
    whenNote("TAG_FLAG", ", when arg6 (int32) is not TAG_FLAG = 1");
    only.reticle->when->value = "12ab";
    CheckThrows("when a number with letters after", [&] { pdb::view::Check(s, only); }, "12ab is not a whole number");

    // So does the reticle.
    pp::Profile lit = q;
    for (int i = 0; i < detour::kSlots - 3; ++i) {
        lit.followHooks.push_back(lit.followHooks[0]);
        lit.follows.push_back(lit.follows[0]);
    }
    CHECK(!pdb::view::Check(s, lit).empty());
    lit.followHooks.push_back(lit.followHooks[0]);
    lit.follows.push_back(lit.follows[0]);
    CheckThrows("reticle and follows past the slots", [&] { pdb::view::Check(s, lit); }, kTooManyHooks);
    pp::Profile notOffset = q;
    notOffset.reticle->relative = false;
    notOffset.reticle->width.reset();
    notOffset.reticle->height.reset();
    notOffset.reticle->aspect = Path::Parse("arg0");
    CheckThrows("integer crosshair without offset", [&] { pdb::view::Check(s, notOffset); }, "ch_x.integer is a int32, not a float");
    pp::Profile intArg = q;
    intArg.reticle->x = Path::Parse("arg0");
    CheckThrows("integer crosshair argument", [&] { pdb::view::Check(s, intArg); }, "not a float or a whole integer outside the arguments");
    pp::Profile notAngles = q;
    notAngles.follows[0].component = Path::Parse("cl.state");
    CheckThrows("follow angles not three floats", [&] { pdb::view::Check(s, notAngles); }, "not three floats");

    // A held weapon drawn in passes of its own, through a rebuilt view matrix.
    const std::string rebuild =
        "schema = 1\n[game]\nname = \"T\"\nexe = \"t.exe\"\nengine = \"pdb\"\n"
        "[view]\nhook = \"SetCamMatrix\"\nmode = \"rebuild\"\nconvention = \"cube\"\nunits_per_metre = 8\n"
        "position = \"camera.o\"\nyaw = \"camera.yaw\"\npitch = \"camera.pitch\"\nroll = \"camera.roll\"\n"
        "fov = \"fovy\"\nframe = \"cl.state\"\nderived = [\"cammatrix\", \"wideview\"]\n[collision]\nenabled = false\n";
    const std::string weapon = "[weapon]\nmatrix = \"cammatrix\"\ninverse = \"invcamprojmatrix\"\nworld_fov = \"fovy\"\ndraw = \"DrawAvatar\"\n"
                               "pass = \"AvatarScale\"\npass_fov = \"arg0\"\ntags = \"AvatarTags\"\n";
    const pp::Profile w = pp::Parse(rebuild + weapon + "muzzle = \"arg0.refdef.vieworg\"\n", "w.toml");
    const std::vector<std::string> wn = pdb::view::Check(s, w);
    bool drawnBy = false;
    for (const std::string& n : wn)
        drawnBy = drawnBy || n == "weapon drawn by DrawAvatar through cammatrix, each pass started by AvatarScale at arg0 (float), the world "
                                  "at fovy (float), the muzzle arg0.refdef.vieworg (array) read back by AvatarTags through invcamprojmatrix";
    CHECK(drawnBy);
    if (!drawnBy)
        for (const std::string& n : wn) std::printf("  note: %s\n", n.c_str());
    // The weapon's three hooks and the scopes count against the slots too.
    pp::Profile scoped = w;
    for (int i = 0; i < detour::kSlots - 4; ++i) scoped.scopes.push_back({"SetCamMatrix"});
    CHECK(!pdb::view::Check(s, scoped).empty());
    scoped.scopes.push_back({"SetCamMatrix"});
    CheckThrows("weapon and scopes past the slots", [&] { pdb::view::Check(s, scoped); }, kTooManyHooks);
    pp::Profile wide = w;
    wide.weapon->matrix = "wideview";
    CheckThrows("weapon matrix the wrong size", [&] { pdb::view::Check(s, wide); }, "[weapon] matrix wideview is 32 bytes, not the 64 of 16 floats");
    pp::Profile noFunction = w;
    noFunction.weapon->pass = "NoSuchPass";
    CheckThrows("weapon pass missing", [&] { pdb::view::Check(s, noFunction); }, "NoSuchPass");
    pp::Profile notInverse = w;
    notInverse.weapon->inverse = "fovy";
    CheckThrows("weapon inverse not a matrix", [&] { pdb::view::Check(s, notInverse); }, "[weapon] inverse fovy is not 64 bytes of data, the size of 16 floats");
    pp::Profile notMuzzle = w;
    notMuzzle.weapon->muzzle = Path::Parse("arg0.state");
    CheckThrows("weapon muzzle not three floats", [&] { pdb::view::Check(s, notMuzzle); }, "arg0.state");
    pp::Profile namedFov = w;
    namedFov.weapon->passFov = Path::Parse("arg2");
    CheckThrows("weapon pass fov past the arguments", [&] { pdb::view::Check(s, namedFov); }, "arg2");

    CheckThrows("weapon matrix not derived", [&] {
        pp::Parse(rebuild + "[weapon]\nmatrix = \"fovy\"\ninverse = \"invcamprojmatrix\"\nworld_fov = \"fovy\"\ndraw = \"DrawAvatar\"\n"
                  "pass = \"AvatarScale\"\npass_fov = \"arg0\"\ntags = \"AvatarTags\"\nmuzzle = \"arg0.refdef.vieworg\"\n", "w.toml");
    }, "is not in [view] derived");
    CheckThrows("weapon pass fov a global", [&] {
        std::string text = rebuild + weapon + "muzzle = \"arg0.refdef.vieworg\"\n";
        text.replace(text.find("pass_fov = \"arg0\""), 17, "pass_fov = \"avatarfov\"");
        pp::Parse(text, "w.toml");
    }, "pass_fov is an argument of pass");
    CheckThrows("weapon without a muzzle", [&] { pp::Parse(rebuild + weapon, "w.toml"); }, "[weapon] needs muzzle");
    CheckThrows("weapon muzzle a global", [&] { pp::Parse(rebuild + weapon + "muzzle = \"camera.o\"\n", "w.toml"); },
                "muzzle is in the arguments of tags");
    CheckThrows("weapon unknown key", [&] { pp::Parse(rebuild + weapon + "muzzle = \"arg0.refdef.vieworg\"\nratio = 1\n", "w.toml"); }, "ratio");
}


void TestProfiles() {
    // Every shipped profile parses, and the manifest claims exactly the exes
    // the profiles are for: a game it claims without a profile would load a
    // backend that stops at once.
    int shipped = 0;
    std::set<std::string> profileExes, claimedExes;
    const auto lower = [](std::string s) {
        for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return s;
    };
    for (const std::filesystem::path& dir : ShippedProfileDirs(UHT_PROFILES_DIR))
    for (const std::wstring& file : uht::profile::detail::ProfileFiles(dir.wstring())) {
        ++shipped;
        try {
            const pp::Profile p = pp::Parse(uht::profile::detail::ReadFile(file), uht::profile::Narrow(file));
            for (const std::string& exe : p.exes) profileExes.insert(lower(exe));
            ++g_checks;
        } catch (const std::exception& e) {
            ++g_checks, ++g_failures;
            std::printf("FAIL %s\n", e.what());
        }
    }
    CHECK(shipped >= 1);
    const toml::table manifest = toml::parse_file(UHT_MANIFEST);
    CHECK(manifest["name"].value_or(std::string{}) == "pdb");
    const auto claim = [&](const toml::table& t) {
        if (const toml::array* games = t["game"].as_array())
            for (const toml::node& game : *games)
                if (const toml::array* exes = game.as_table()->get_as<toml::array>("exe"))
                    for (const toml::node& exe : *exes) claimedExes.insert(lower(exe.value_or(std::string{})));
    };
    claim(manifest);
#ifdef UHT_PRERELEASE_PROFILES_DIR
    // The private repository has this file only while the backend has a pre-release game.
    const auto prerelease = std::filesystem::path(UHT_PRERELEASE_PROFILES_DIR).parent_path() / "manifest.prerelease.toml";
    if (std::filesystem::exists(prerelease)) claim(toml::parse_file(prerelease.string()));
#endif
    CHECK(!claimedExes.empty());
    CHECK(claimedExes == profileExes);

    const std::string head = "schema = 1\n[game]\nname = \"T\"\nexe = \"t.exe\"\nengine = \"pdb\"\n";
    const std::string view =
        "[view]\nhook = \"Render\"\nmode = \"around\"\nconvention = \"quake\"\nunits_per_metre = 40\n"
        "position = \"arg0.org\"\nangles = \"arg0.ang\"\nfov = \"arg0.fov\"\n";
    const std::string noCollision = "[collision]\nenabled = false\n";
    const auto parse = [&](const std::string& text) { return pp::Parse(text, "t.toml"); };

    const pp::Profile p = parse(head + view + noCollision +
                                     "[[gate]]\nkind = \"unless_equals\"\npath = \"cls.state\"\nvalue = 7\n"
                                     "[ads]\naiming = \"game::zooming\"\n[zoom]\nbase = \"fov.integer\"\n");
    CHECK(p.view.mode == pp::View::Mode::Around && p.view.convention == Convention::Quake);
    CHECK(p.view.unitsPerMetre == 40 && p.view.angles && !p.view.yaw);
    CHECK(p.gates.size() == 1 && p.gates[0].kind == pp::Gate::Kind::UnlessEquals && p.gates[0].value == 7);
    CHECK(p.gates[0].path.Text() == "cls.state");
    const pp::Profile named = parse(head + view + noCollision +
                                    "[[gate]]\nkind = \"unless_equals\"\npath = \"cls.state\"\nvalue = \"ca_active\"\n");
    CHECK(named.gates.size() == 1 && named.gates[0].valueName == "ca_active");
    CheckThrows("named above",
                [&] { parse(head + view + noCollision + "[[gate]]\nkind = \"while_above\"\npath = \"cl.maxclients\"\nvalue = \"one\"\n"); },
                "must be a number");
    CHECK(p.ads && p.ads->aiming.size() == 1 && p.zoom.base && p.zoom.base->Text() == "fov.integer");

    const pp::Profile cube = parse(
        head + noCollision +
        "[view]\nhook = \"setcammatrix\"\nmode = \"rebuild\"\nconvention = \"cube\"\nunits_per_metre = 8\n"
        "position = \"camera.o\"\nyaw = \"camera.yaw\"\npitch = \"camera.pitch\"\nroll = \"camera.roll\"\n"
        "active_when = \"camera1 == &camera\"\nderived = [\"cammatrix\"]\n[zoom]\nenabled = false\n"
        "[[scope]]\nfunction = \"game::recomputecamera\"\nview = \"clean\"\n");
    CHECK(cube.view.activePointer && cube.view.activePointer->Text() == "camera1" && cube.view.activeTarget == "camera");
    CHECK(cube.scopes.size() == 1 && cube.view.derived.size() == 1);

    CheckThrows("collision on", [&] { parse(head + view); }, "[collision] needs trace");
    const pp::Profile traced = parse(head + view + "[collision]\nradius_cm = 8\ntrace = \"ray(from, direction, distance, 0x13, true)\"\nnormal = \"hitsurface\"\n");
    CHECK(traced.trace && traced.trace->function == "ray" && traced.collision.radiusCm == 8);
    CHECK(traced.trace->args.size() == 5 && traced.trace->args[2] == pp::Trace::Arg::Distance);
    CHECK(traced.trace->literals[3] == 19 && traced.trace->literals[4] == 1 && traced.trace->normal->Text() == "hitsurface");
    CHECK(!parse(head + view + noCollision).trace);
    CheckThrows("trace when off", [&] { parse(head + view + "[collision]\nenabled = false\ntrace = \"ray(from, direction, distance)\"\n"); },
                "mean nothing with enabled = false");
    const pp::Trace orred = pp::ParseTrace("ray(from, direction, distance, RAY_CLIPMAT|RAY_POLY, 0)");
    CHECK(orred.literalNames[3] == std::vector<std::string>({"RAY_CLIPMAT", "RAY_POLY"}) && orred.literalNames[4].empty());
    CheckThrows("trace bad enumerator", [&] { pp::ParseTrace("ray(from, direction, distance, RAY_A | 3)"); }, "enumerators joined by |");
    CheckThrows("trace empty enumerator", [&] { pp::ParseTrace("ray(from, direction, distance, RAY_A |)"); }, "enumerators joined by |");
    CheckThrows("trace without direction", [&] { pp::ParseTrace("ray(from, distance)"); }, "needs from, direction and distance");
    const pp::Profile filled = parse(head + view + "[collision]\ntrace = \"CL_Trace(result, from, zero, zero, to, 3)\"\nfraction = \"arg0.fraction\"\n");
    CHECK(filled.trace->FillsResult() && filled.trace->fraction->Text() == "arg0.fraction");
    CHECK(filled.trace->args[2] == pp::Trace::Arg::Zero && filled.trace->args[4] == pp::Trace::Arg::To);
    CheckThrows("result without fraction", [&] { parse(head + view + "[collision]\ntrace = \"CL_Trace(result, from, zero, zero, to, 3)\"\n"); },
                "[collision] needs fraction");
    CheckThrows("fraction with a distance", [&] { parse(head + view + "[collision]\ntrace = \"ray(from, direction, distance)\"\nfraction = \"f\"\n"); },
                "fraction is for a trace that fills a result");
    CheckThrows("result and direction", [&] { pp::ParseTrace("ray(result, from, to, direction)"); }, "takes from, to and result, and no direction");
    CheckThrows("result without to", [&] { pp::ParseTrace("ray(result, from)"); }, "takes from, to and result");
    CheckThrows("trace twice", [&] { pp::ParseTrace("ray(from, from, direction, distance)"); }, "from is passed twice");
    // Any other word is an enumerator, looked for in the PDB at bind (TestLean).
    CHECK(pp::ParseTrace("ray(from, direction, distance, mode)").literalNames[3] == std::vector<std::string>({"mode"}));
    CheckThrows("trace word", [&] { pp::ParseTrace("ray(from, direction, distance, mo-de)"); }, "\"mo-de\" is not from");
    const pp::Profile aimed = parse(head + view + noCollision + "[[follow]]\ncomponent = \"cl.predicted_angles\"\nhook = \"V_Flashlight\"\n");
    CHECK(aimed.followHooks.size() == 1 && !aimed.followHooks[0].owner && aimed.follows[0].component.Text() == "cl.predicted_angles");
    CheckThrows("follow half the parts", [&] {
        parse(head + view + noCollision + "[[follow]]\ncomponent = \"torch\"\nhook = \"f\"\nowner = \"arg0.e\"\n");
    }, "owner, from and to go together");
    CheckThrows("trace not a call", [&] { pp::ParseTrace("ray"); }, "write it as a call");
    CheckThrows("no view", [&] { parse(head + noCollision); }, "needs [view]");
    CheckThrows("other engine", [&] { parse("schema = 1\n[game]\nname = \"T\"\nexe = \"t.exe\"\nengine = \"unreal\"\n" + view + noCollision); },
                "engine is unreal");
    CheckThrows("unknown key", [&] { parse(head + view + noCollision + "[zoom]\nbase_fov = \"x\"\n"); }, "base_fov");
    CheckThrows("class gate", [&] { parse(head + view + noCollision + "[[gate]]\nkind = \"class\"\npath = \"pawn\"\nrequire = [\"X\"]\n"); },
                "names no value");
    CheckThrows("bad path", [&] { parse(head + view + noCollision + "[[gate]]\nkind = \"while_true\"\npath = \"cls..state\"\n"); },
                "expected a name");
    const std::string follow = "[[follow]]\ncomponent = \"game::focus.torch\"\nhook = \"fx::emit\"\nowner = \"arg0.e\"\n"
                               "from = \"arg0.from\"\nto = \"arg0.to\"\n";
    const pp::Profile followed = parse(head + view + noCollision + follow + "multiplier = 2\n");
    CHECK(followed.follows.size() == 1 && followed.followHooks.size() == 1 && followed.lightMultiplier == 2.0);
    CHECK(followed.followHooks[0].hook == "fx::emit" && followed.followHooks[0].owner->Text() == "arg0.e");
    CHECK(followed.follows[0].component.Text() == "game::focus.torch" && followed.followHooks[0].to->Text() == "arg0.to");
    CheckThrows("follow without hook", [&] { parse(head + view + noCollision + "[[follow]]\ncomponent = \"torch\"\n"); },
                "[[follow]] needs hook");
    CheckThrows("follow component in an argument", [&] {
        std::string f = follow;
        f.replace(f.find("game::focus.torch"), 17, "arg0");
        parse(head + view + noCollision + f);
    }, "not an argument");
    CheckThrows("zoom without fov", [&] {
        std::string v = view;
        v.erase(v.find("fov = "));
        parse(head + v + noCollision);
    }, "needs [view] fov");
    CheckThrows("scope in around", [&] { parse(head + view + noCollision + "[[scope]]\nfunction = \"f\"\nview = \"clean\"\n"); },
                "needs [view] mode rebuild");
    CHECK(parse(head + view + "active_when = \"camera1\t==\t&camera\t\"\n" + noCollision).view.activeTarget == "camera");
    CheckThrows("active_when", [&] {
        std::string v = view + "active_when = \"camera1 = camera\"\n";
        parse(head + v + noCollision);
    }, "active_when must read");
    const std::string reticle = "[reticle]\nhook = \"Draw\"\nx = \"arg2\"\ny = \"arg3\"\naspect = \"aspect\"\n";
    const pp::Profile withReticle = parse(head + view + noCollision + reticle + "distance_m = 50\n");
    CHECK(withReticle.reticle && withReticle.reticle->hook == "Draw" && withReticle.reticle->x.Text() == "arg2");
    CHECK(!withReticle.reticle->aim && withReticle.reticle->shared.distanceCm == 5000);
    CHECK(parse(head + view + noCollision + reticle + "aim = \"worldpos\"\n").reticle->aim->Text() == "worldpos");
    CheckThrows("reticle without fov", [&] {
        std::string v = view;
        v.erase(v.find("fov = "));
        parse(head + v + noCollision + "[zoom]\nenabled = false\n" + reticle);
    }, "[reticle] needs fov, or [view] fov");
    {
        std::string v = view;
        v.erase(v.find("fov = "));
        CHECK(parse(head + v + noCollision + "[zoom]\nenabled = false\n" + reticle + "fov = \"cl.refdef.fov_x\"\n").reticle->fov);
    }
    const std::string offset = "[reticle]\nhook = \"SCR_DrawCrosshair\"\nx = \"ch_x.integer\"\ny = \"ch_y.integer\"\n"
                               "relative = true\n";
    const pp::Profile offsetReticle = parse(head + view + noCollision + offset + "width = \"scr.hud_width\"\nheight = \"scr.hud_height\"\n");
    CHECK(offsetReticle.reticle->relative && !offsetReticle.reticle->aspect && offsetReticle.reticle->width->Text() == "scr.hud_width");
    CheckThrows("offset without height", [&] { parse(head + view + noCollision + offset + "width = \"w\"\n"); }, "needs width and height");
    CheckThrows("offset with aspect", [&] { parse(head + view + noCollision + offset + "width = \"w\"\nheight = \"h\"\naspect = \"a\"\n"); },
                "leave aspect out");
    CheckThrows("width without offset", [&] { parse(head + view + noCollision + reticle + "width = \"w\"\n"); },
                "width and height are for relative");
    CheckThrows("reticle without aspect", [&] { parse(head + view + noCollision + "[reticle]\nhook = \"Draw\"\nx = \"arg2\"\ny = \"arg3\"\n"); },
                "[reticle] needs aspect");
    CheckThrows("reticle without y", [&] { parse(head + view + noCollision + "[reticle]\nhook = \"Draw\"\nx = \"arg2\"\n"); },
                "[reticle] needs y");
    const pp::Profile when = parse(head + view + noCollision + reticle + "when = \"arg0.winstyle  ==  WINSTYLE_CROSSHAIR\"\n");
    CHECK(when.reticle->when->path.Text() == "arg0.winstyle" && when.reticle->when->value == "WINSTYLE_CROSSHAIR" &&
          when.reticle->when->equal);
    const pp::Profile whenNot = parse(head + view + noCollision + reticle + "when = \"arg0.shape!=BEARING\"\n");
    CHECK(whenNot.reticle->when->path.Text() == "arg0.shape" && whenNot.reticle->when->value == "BEARING" && !whenNot.reticle->when->equal);
    CHECK(!withReticle.reticle->when);
    CheckThrows("when without a value", [&] { parse(head + view + noCollision + reticle + "when = \"arg0.winstyle ==\"\n"); },
                "[reticle] when must read");
    CheckThrows("when without ==", [&] { parse(head + view + noCollision + reticle + "when = \"arg0.winstyle\"\n"); },
                "[reticle] when must read");
    CheckThrows("when with two values", [&] { parse(head + view + noCollision + reticle + "when = \"arg0.a == 1 == 2\"\n"); },
                "[reticle] when must read");
    CheckThrows("when with both", [&] { parse(head + view + noCollision + reticle + "when = \"arg0.a != 1 == 2\"\n"); },
                "[reticle] when must read");

    // What is drawn around the crosshair, moved with it.
    const std::string ring = "[[reticle_follow]]\nhook = \"DrawRing\"\nx = \"arg1\"\ny = \"arg2\"\nwidth = \"hudw\"\nheight = \"hudh\"\n";
    const pp::Profile follows = parse(head + view + noCollision + reticle + ring +
                                      "when = [\"ringsurface == 0\", \"arg0.shape != 2\"]\nunless_inside = \"DrawMap\"\n"
                                      "pincushion = \"ringcurve\"\npincushion_when = \"ringwarp == 1\"\n" + ring);
    CHECK(follows.reticleFollows.size() == 2);
    const pp::ReticleFollow& rf = follows.reticleFollows[0];
    CHECK(rf.hook == "DrawRing" && rf.x.Text() == "arg1" && rf.y.Text() == "arg2" && rf.width.Text() == "hudw" && rf.height.Text() == "hudh");
    CHECK(rf.when.size() == 2 && rf.when[0].equal && rf.when[0].path.Text() == "ringsurface" && rf.when[0].value == "0");
    CHECK(!rf.when[1].equal && rf.when[1].path.Text() == "arg0.shape" && rf.when[1].value == "2");
    CHECK((rf.unlessInside == std::vector<std::string>{"DrawMap"}));
    CHECK(rf.pincushion->Text() == "ringcurve" && rf.pincushionWhen->path.Text() == "ringwarp" && rf.pincushionWhen->value == "1");
    const pp::ReticleFollow& plain = follows.reticleFollows[1];
    CHECK(plain.when.empty() && plain.unlessInside.empty() && !plain.pincushion && !plain.pincushionWhen);
    CheckThrows("follow without reticle", [&] { parse(head + view + noCollision + ring); }, "[[reticle_follow]] moves with the crosshair, so it needs [reticle]");
    CheckThrows("follow without height", [&] {
        parse(head + view + noCollision + reticle + "[[reticle_follow]]\nhook = \"DrawRing\"\nx = \"arg1\"\ny = \"arg2\"\nwidth = \"hudw\"\n");
    }, "[[reticle_follow]] needs height");
    CheckThrows("follow when unreadable", [&] { parse(head + view + noCollision + reticle + ring + "when = \"shape\"\n"); },
                "[[reticle_follow]] when must read");
    CheckThrows("pincushion_when alone", [&] { parse(head + view + noCollision + reticle + ring + "pincushion_when = \"w == 1\"\n"); },
                "pincushion_when needs pincushion");
    CheckThrows("pincushion in the arguments", [&] { parse(head + view + noCollision + reticle + ring + "pincushion = \"arg3\"\n"); },
                "pincushion arg3 names the warp's curve outside any call");
    CheckThrows("follow with the aim in the reticle's arguments", [&] {
        parse(head + view + noCollision + reticle + "aim = \"arg4.o\"\n" + ring);
    }, "needs the [reticle] aim outside its hook's arguments");
    CheckThrows("follow with the fov in the reticle's arguments", [&] {
        parse(head + view + noCollision + reticle + "fov = \"arg5\"\n" + ring);
    }, "needs the [reticle] fov outside its hook's arguments");
    CheckThrows("follow unknown key", [&] { parse(head + view + noCollision + reticle + ring + "scale = 2\n"); }, "scale");
    CheckThrows("half angles", [&] {
        std::string v = view;
        const std::string angles = "angles = \"arg0.ang\"";
        v.replace(v.find(angles), angles.size(), "yaw = \"a.y\"");
        parse(head + v + noCollision);
    }, "go together");
}

}  // namespace

// A test that throws is one failure, reported by name; the rest still run.
void Run(const char* name, const std::function<void()>& test) {
    try {
        test();
    } catch (const std::exception& e) {
        ++g_checks, ++g_failures;
        std::printf("FAIL %s threw: %s\n", name, e.what());
    } catch (...) {
        ++g_checks, ++g_failures;
        std::printf("FAIL %s threw something that is not a std::exception\n", name);
    }
}

int main() {
    const Fixture f = LoadFixture();
    std::optional<Symbols> s;
    Run("fixture symbols", [&] { s.emplace(f.path, f.base, f.size, f.dir); });
    if (s) {
        Run("symbols", [&] { TestSymbols(f, *s); });
        Run("paths", [&] { TestPaths(f, *s); });
        Run("detours", [&] { TestDetours(f, *s); });
        Run("lean", [&] { TestLean(f, *s); });
        Run("bound values", [&] { TestBoundValues(f, *s); });
        Run("bind all", [&] { TestBindAll(*s); });
        Run("reticle follow", [&] { TestReticleFollow(f, *s); });
    }
    Run("profiles", [] { TestProfiles(); });
    Run("screen", [] { TestScreen(); });
    Run("pincushion", [] { TestPincushion(); });
    Run("light turn", [] { TestLightTurn(); });
    Run("search path", [] { TestSearchPath(); });
    CheckThrows("no PDB", [&] { Symbols(L"C:\\Windows\\System32\\kernel32.dll", 0x180000000, 0x100000, L"C:\\nowhere"); },
                "no PDB matching");
    Run("quake convention", [] {
        TestConvention(Convention::Quake, [](const GameView& v, double f[3], double r[3], double u[3]) {
            const double a[3] = {v.pitch, v.yaw, v.roll};
            QuakeConventionAxes(a, f, r, u);
        });
    });
    Run("cube convention", [] {
        TestConvention(Convention::Cube, [](const GameView& v, double f[3], double r[3], double u[3]) {
            CubeConventionAxes(v.yaw, v.pitch, v.roll, f, r, u);
        });
    });
    return uht::test::Tally();
}
