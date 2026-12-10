// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <Windows.h>
#include <intrin.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include <MinHook.h>

#include "check.h"
#include "code.h"
#include "entry_thunk.h"
#include "frame_split.h"
#include "function_entry.h"
#include "gates.h"
#include "lens.h"
#include "profile.h"
#include "script.h"
#include "view_discovery.h"
#include "view_math.h"
#include "../../common/tests/profile_dirs.h"

namespace {

using namespace uht::asura;
using uht::Rot;
using uht::Vec3;
using uht::test::Near;
using uht::test::Throws;

// ---- the frame conversion

void Frame() {
    // Looking along the world's +Z, level: right +X, down +Y.
    const float level[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    const frame::Axes a = frame::AxesOf(level);
    CHECK(Near(frame::Handed(a), 1.0));
    const Rot r = frame::ToNeutral(a);
    CHECK(Near(r.pitch, 0) && Near(r.yaw, 0) && Near(r.roll, 0));

    // A forward with -Y in it looks up (the world is Y down).
    const Rot up{20, 0, 0};
    const frame::Axes ua = frame::FromNeutral(up);
    CHECK(ua.forward[1] < 0);
    CHECK(Near(frame::Handed(ua), 1.0, 1e-9));

    // Yaw right turns the forward toward the camera's right.
    const frame::Axes ya = frame::FromNeutral(Rot{0, 30, 0});
    CHECK(ya.forward[0] > 0);

    // Positive roll takes the camera's down toward its right, as the neutral
    // frame's roll does with up and right.
    const frame::Axes ra = frame::FromNeutral(Rot{0, 0, 15});
    const auto upN = cameraunlock::unreal::QuatRotateVec(cameraunlock::unreal::QuatFromEulerDeg(0, 0, 15), {0, 0, 1});
    double down[3];
    frame::FromNeutralDir({-upN.X, -upN.Y, -upN.Z}, down);
    CHECK(Near(ra.down[0], down[0], 1e-9) && Near(ra.down[1], down[1], 1e-9) && Near(ra.down[2], down[2], 1e-9));

    // Round trips, roll included.
    for (const Rot& in : {Rot{10, 20, 30}, Rot{-45, 170, -12}, Rot{80, -95, 5}, Rot{0, -179, 60}}) {
        float rot[9];
        frame::Store(frame::FromNeutral(in), rot);
        const Rot out = frame::ToNeutral(frame::AxesOf(rot));
        CHECK(Near(out.pitch, in.pitch, 1e-3) && Near(out.yaw, in.yaw, 1e-3) && Near(out.roll, in.roll, 1e-3));
        if (!Near(out.roll, in.roll, 1e-3))
            std::printf("round trip: %g %g %g came back %g %g %g\n", in.pitch, in.yaw, in.roll, out.pitch, out.yaw, out.roll);
    }

    const float pos[3] = {1.5f, -2.0f, 3.25f};
    const Vec3 n = frame::ToNeutral(pos);
    CHECK(Near(n.x, 325) && Near(n.y, 150) && Near(n.z, 200));
    float back[3];
    frame::FromNeutral(n, back);
    CHECK(back[0] == pos[0] && back[1] == pos[1] && back[2] == pos[2]);
}

// ---- the lens block

void Lens() {
    std::vector<float> v(0x180 / 4, 0.0f);
    const double aspect = 16.0 / 9.0, halfV = 0.4625;
    const double halfH = std::atan(std::tan(halfV) * aspect);
    auto put = [&](std::size_t at) {
        v[at] = static_cast<float>(aspect);
        v[at + 1] = static_cast<float>(1 / aspect);
        const double halves[2] = {halfH, halfV};
        for (int k = 0; k < 2; ++k) {
            const std::size_t b = at + 2 + k * 4;
            v[b] = static_cast<float>(halves[k]);
            v[b + 1] = static_cast<float>(1 / std::cos(halves[k]));
            v[b + 2] = static_cast<float>(std::tan(halves[k]));
            v[b + 3] = static_cast<float>(1 / std::tan(halves[k]));
        }
    };
    put(0xE4 / 4);
    const auto f = lens::Find(v.data(), v.size());
    CHECK(f && f->vertical == 0xFC);
    if (f) CHECK(Near(lens::TanHalfVertical(v.data(), *f), std::tan(halfV), 1e-6));
    put(0x40 / 4);
    CHECK(!lens::Find(v.data(), v.size()));
    std::vector<float> none(0x180 / 4, 1.0f);
    CHECK(!lens::Find(none.data(), none.size()));
}

// ---- the frame split, on this program's own stacks

const uht::source::Image& Self() {
    static const uht::source::Image image(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)));
    return image;
}

std::vector<split::Slot> g_publish, g_present;
volatile int g_sink = 0;

std::vector<split::Slot> StackNow(void* lowest) {
    const auto* tib = reinterpret_cast<const NT_TIB*>(NtCurrentTeb());
    const auto* lo = static_cast<const std::uintptr_t*>(lowest);
    return split::ReturnSlots(Self(), lo, static_cast<const std::uintptr_t*>(tib->StackBase), reinterpret_cast<std::uintptr_t>(lo));
}

__declspec(noinline) void Publish() {
    g_publish = StackNow(_AddressOfReturnAddress());
    g_sink = g_sink + 1;
}
__declspec(noinline) void Present() {
    g_present = StackNow(_AddressOfReturnAddress());
    g_sink = g_sink + 1;
}
__declspec(noinline) void Update() {
    g_sink = g_sink + 1;
    Publish();
    g_sink = g_sink + 1;
}
__declspec(noinline) void Render() {
    g_sink = g_sink + 1;
    Present();
    g_sink = g_sink + 1;
}
__declspec(noinline) void FrameFunction() {
    g_sink = g_sink + 1;
    Update();
    g_sink = g_sink + 1;
    Render();
    g_sink = g_sink + 1;
}

void Split() {
    FrameFunction();
    try {
        const split::Split s = split::Find(Self(), g_publish, g_present);
        CHECK(s.update == reinterpret_cast<uht::source::Va>(&Update));
        CHECK(s.render == reinterpret_cast<uht::source::Va>(&Render));
    } catch (const std::exception& e) {
        CHECK(false);
        std::printf("split: %s\n", e.what());
    }
    CHECK(Throws([] { split::Find(Self(), g_publish, g_publish); }));
    CHECK(Throws([] { split::Find(Self(), {}, g_present); }));
}

// ---- the decoder, on bytes in this program's own code

#pragma section(".text$dec", read, execute)
// clang-cl marks constant data read-only whatever the pragma says, and
// lld-link puts it in a second .text that is not executable. This makes every
// .text executable, as MSVC's link already leaves the one it merges these into.
#pragma comment(linker, "/SECTION:.text,ER")
__declspec(allocate(".text$dec")) const unsigned char kDecoded[] = {
    0xE8, 0x10, 0x00, 0x00, 0x00,              // call +0x10
    0x0F, 0x82, 0xF0, 0xFF, 0xFF, 0xFF,        // jb -0x10
    0x72, 0xFE,                                // jb to itself
    0x66, 0xC7, 0x00, 0x00, 0x80,              // mov word [eax/rax], 0x8000
    0x81, 0xC1, 0x00, 0x00, 0x00, 0x80,        // add ecx, 0x80000000
    0x66, 0xB9, 0xFF, 0xFF,                    // mov cx, 0xFFFF
    0x83, 0xC0, 0xFC,                          // add eax, -4
    0xC2, 0x00, 0x80,                          // ret 0x8000
    0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC,
};

void Decoder() {
    const auto at = reinterpret_cast<Va>(kDecoded);
    const code::Insn call = code::Decode(Self(), at);
    CHECK(call.CallRel() && call.next == at + 5 && call.target == at + 5 + 0x10 && !call.hasImm);
    const code::Insn jb = code::Decode(Self(), call.next);
    CHECK(jb.opcode == 0x0F && jb.opcode2 == 0x82 && jb.target == jb.next - 0x10 && !jb.hasImm);
    const code::Insn jbShort = code::Decode(Self(), jb.next);
    CHECK(jbShort.opcode == 0x72 && jbShort.target == jbShort.at);
    // Immediates come sign-extended from their width: a word reads back through uint16.
    const code::Insn word = code::Decode(Self(), jbShort.next);
    CHECK(word.opcode == 0xC7 && word.prefix66 && word.imm == -0x8000 && static_cast<std::uint16_t>(word.imm) == 0x8000);
    const code::Insn add = code::Decode(Self(), word.next);
    CHECK(add.opcode == 0x81 && add.imm == -0x80000000LL && static_cast<std::uint32_t>(add.imm) == 0x80000000u);
    const code::Insn cx = code::Decode(Self(), add.next);
    CHECK(cx.opcode == 0xB9 && cx.prefix66 && cx.reg == 1 && cx.imm == -1 && static_cast<std::uint16_t>(cx.imm) == 0xFFFF);
    const code::Insn sub = code::Decode(Self(), cx.next);
    CHECK(sub.opcode == 0x83 && sub.imm == -4);
    const code::Insn ret = code::Decode(Self(), sub.next);
    CHECK(ret.Ret() && static_cast<std::uint16_t>(ret.imm) == 0x8000);
}

// ---- the entry thunk, on functions of every calling convention

int g_entered = 0;
double g_trash = 0;
__declspec(noinline) double Trash(int a, double b, long long c, float d, int e, double f) {
    return std::sin(a * b) + std::cos(static_cast<double>(c) * d) + std::sqrt(e * f);
}
// Calls into the CRT with every argument register and xmm0-5 in use, so the
// hooked functions see their arguments only if the thunk saved them.
void __cdecl Entered(void* context) {
    g_entered += *static_cast<int*>(context);
    g_trash = g_trash + Trash(11, 12.5, 13, 14.5f, 15, 16.5) + std::exp(std::sin(g_trash) * std::cos(1.75) + std::tan(0.5));
}
int g_one = 1;

__declspec(noinline) double Mixed(int a, double b, long long c, float d, int e, double f) {
    g_sink = g_sink + 1;
    return a + b + static_cast<double>(c) + d + e + f;
}
#ifndef _WIN64
__declspec(noinline) int __stdcall Std(int a, int b, int c) {
    g_sink = g_sink + 1;
    return a * 100 + b * 10 + c;
}
__declspec(noinline) int __fastcall Fast(int a, int b, int c) {
    g_sink = g_sink + 1;
    return a * 100 + b * 10 + c;
}
struct Thing {
    int base = 7;
    __declspec(noinline) int __thiscall Add(int a, int b) {
        g_sink = g_sink + 1;
        return base + a + b;
    }
};
#endif

void Thunk() {
    const MH_STATUS init = MH_Initialize();
    CHECK(init == MH_OK || init == MH_ERROR_ALREADY_INITIALIZED);
    thunk::HookEntry(reinterpret_cast<void*>(&Mixed), &Entered, &g_one, "Mixed");
    CHECK(Near(Mixed(1, 2.5, 3, 4.25f, 5, 6.125), 21.875));
    CHECK(g_entered == 1);
#ifndef _WIN64
    thunk::HookEntry(reinterpret_cast<void*>(&Std), &Entered, &g_one, "Std");
    CHECK(Std(1, 2, 3) == 123);
    thunk::HookEntry(reinterpret_cast<void*>(&Fast), &Entered, &g_one, "Fast");
    CHECK(Fast(4, 5, 6) == 456);
    int (__thiscall Thing::*add)(int, int) = &Thing::Add;
    void* addAt = nullptr;
    std::memcpy(&addAt, &add, sizeof(addAt));
    thunk::HookEntry(addAt, &Entered, &g_one, "Thing::Add");
    Thing t;
    CHECK(t.Add(1, 2) == 10);
    CHECK(g_entered == 4);
#endif
    CHECK(Throws([] { thunk::HookEntry(reinterpret_cast<void*>(&Mixed), &Entered, &g_one, "Mixed again"); }));
}

// ---- profiles and gates

void Paths() {
    const profile::Path v = profile::ParsePath("var.u8:Player.InScope");
    CHECK(v.kind == profile::Path::Kind::Var && v.type == profile::Path::Type::U8 && v.name == L"Player.InScope");
    CHECK(profile::ParsePath("var.f32:A.B").type == profile::Path::Type::F32);
    CHECK(profile::ParsePath("fn:Frontend.InGame.IsInCutscene").kind == profile::Path::Kind::Fn);
    CHECK(Throws([] { profile::ParsePath("Player.InScope"); }));
    CHECK(Throws([] { profile::ParsePath("var.u16:Player.InScope"); }));
    CHECK(Throws([] { profile::ParsePath("var.u8:Player In Scope"); }));
    CHECK(Throws([] { profile::ParsePath("var.u8:"); }));
}

const char* kMinimal = R"(schema = 1
[game]
name = "Test"
engine = "asura"
exe = "Test.exe"
anticheat = []
)";

void Profiles() {
    CHECK(!Throws([] { profile::Parse(kMinimal, "minimal"); }));
    CHECK(Throws([] { profile::Parse(std::string(kMinimal) + "[reticle]\nhide = \"fn:A.B\"\n", "hide fn"); }));
    CHECK(Throws([] { profile::Parse(std::string(kMinimal) + "[reticle]\nhid = \"var.u8:A.B\"\n", "misspelt"); }));
    CHECK(Throws([] { profile::Parse(std::string(kMinimal) + "[zoom]\nbase = \"var.f32:A.B\"\n", "zoom base"); }));
    CHECK(Throws([] { profile::Parse(std::string(kMinimal) + "[[follow]]\ncomponent = \"var.u8:A.B\"\n", "follow"); }));
    const profile::Profile p =
        profile::Parse(std::string(kMinimal) + "[reticle]\nhide = \"var.u8:AVP.HUD.ShowCrosshair\"\ndistance_m = 50\n", "reticle");
    CHECK(p.reticle && p.reticle->hide && p.reticle->hide->name == L"AVP.HUD.ShowCrosshair" && Near(p.reticle->distanceCm, 5000));
    CHECK(!p.motionBlur);
    CHECK(Throws([] { profile::Parse(std::string(kMinimal) + "[motion_blur]\nenabled = \"fn:A.B\"\n", "blur fn"); }));
    CHECK(Throws([] { profile::Parse(std::string(kMinimal) + "[motion_blur]\n", "blur empty"); }));
    const profile::Profile blur = profile::Parse(std::string(kMinimal) + "[motion_blur]\nenabled = \"var.u8:Render.MotionBlur.Enabled\"\n", "blur");
    CHECK(blur.motionBlur && blur.motionBlur->name == L"Render.MotionBlur.Enabled" && blur.motionBlur->type == profile::Path::Type::U8);

    int shipped = 0;
    for (const auto& e : ShippedProfiles(UHT_ASURA_PROFILES_DIR)) {
        if (e.path().extension() != ".toml") continue;
        ++shipped;
        try {
            const std::string text = uht::profile::detail::ReadFile(e.path().wstring());
            const profile::Profile sp = profile::Parse(text, e.path().string());
            CHECK(!sp.exes.empty() && sp.anticheat.has_value());
        } catch (const std::exception& ex) {
            CHECK(false);
            std::printf("%s: %s\n", e.path().string().c_str(), ex.what());
        }
    }
    CHECK(shipped > 0 || ShippedProfileDirs(UHT_ASURA_PROFILES_DIR).empty());
}

void Gates() {
    const profile::Profile p = profile::Parse(std::string(kMinimal) + R"(
[[gate]]
kind = "while_false"
path = "var.u8:Game.InLevel"
reason = "not in a level"
[[gate]]
kind = "while_true"
path = "fn:Game.Paused"
reason = "paused"
unreadable = "pass"
[[gate]]
kind = "while_above"
path = "var.i32:Game.Cutscenes"
value = 0
reason = "a cutscene"
unless = ["var.u8:Game.Skip"]
)",
                                              "gates");
    std::map<std::string, std::optional<double>> values{
        {"var.u8:Game.InLevel", 1}, {"fn:Game.Paused", std::nullopt}, {"var.i32:Game.Cutscenes", 0}, {"var.u8:Game.Skip", 0}};
    auto read = [&](const profile::Path& path) { return values.at(path.text); };
    CHECK(gates::Held(p.gates, read).empty());
    values["var.u8:Game.InLevel"] = 0;
    CHECK(gates::Held(p.gates, read) == "not in a level");
    values["var.u8:Game.InLevel"] = 1;
    values["fn:Game.Paused"] = 1;
    CHECK(gates::Held(p.gates, read) == "paused");
    values["fn:Game.Paused"] = 0;
    values["var.i32:Game.Cutscenes"] = 2;
    CHECK(gates::Held(p.gates, read) == "a cutscene");
    values["var.u8:Game.Skip"] = 1;
    CHECK(gates::Held(p.gates, read).empty());
    values["var.u8:Game.InLevel"] = std::nullopt;
    CHECK(gates::Held(p.gates, read).find("not in a level") == 0);

    const std::vector<profile::Path> aiming{profile::ParsePath("var.u8:A.Scope"), profile::ParsePath("var.u8:A.Bins")};
    std::map<std::string, std::optional<double>> sights{{"var.u8:A.Scope", 0}, {"var.u8:A.Bins", 0}};
    auto readSights = [&](const profile::Path& path) { return sights.at(path.text); };
    CHECK(!gates::Any(aiming, readSights));
    sights["var.u8:A.Bins"] = 1;
    CHECK(gates::Any(aiming, readSights));
}

// ---- discovery on an installed game

#ifndef _WIN64
// Aliens vs. Predator's AvP_DX11.exe, Steam build 252020: what its code was
// read to hold, so discovery is checked against it.
void InstalledAvp(const std::string& dir) {
    const std::string path = dir + "\\AvP_DX11.exe";
    const HMODULE module = LoadLibraryExA(path.c_str(), nullptr, LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    if (!module) throw std::runtime_error("could not map " + path);
    // An image resource maps with the low bits of its handle set.
    const uht::source::Image image(reinterpret_cast<std::uintptr_t>(module) & ~std::uintptr_t{3}, false);
    const view::ViewFound v = view::FindView(image);
    CHECK(v.pointer == 0x9CCD48);
    CHECK(v.setRotation == 0x4FA170);
    CHECK(v.mainView == 0x9DB198);
    // The layout the backend took as fixed until 2026-11-25.
    CHECK(v.rotation == 0x0C);
    if (!v.position) std::printf("AvP_DX11.exe: no position: %s\n", v.positionWhy.c_str());
    CHECK(v.position && *v.position == 0x00);
    CHECK(script::Variable(image, L"AVP.IsInGame") == 0xA71E25);
    CHECK(script::Variable(image, L"AVP.HUD.ShowCrosshair") == 0xA6694A);
    CHECK(script::Variable(image, L"AVP.Hud.Human.IsAiming") == 0xA68B5F);
    const uht::source::Va isNull = script::Function(image, L"Asura.Lobby.IsNull");
    CHECK(isNull == 0x5A69A0);
    CHECK(script::ResultSetter(image, isNull) == 0x58A870);
    CHECK(Throws([&] { script::Variable(image, L"No.Such.Name"); }));
    // Entries from a return address deep in each: the setter's call at
    // +0x7E, and the handler's after its answer call.
    CHECK(FunctionEntry(image, 0x4FA1F3) == 0x4FA170);
    CHECK(FunctionEntry(image, 0x5A69C0) == 0x5A69A0);

    const std::string dx9 = dir + "\\AvP.exe";
    const HMODULE m9 = LoadLibraryExA(dx9.c_str(), nullptr, LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    if (!m9) throw std::runtime_error("could not map " + dx9);
    const uht::source::Image i9(reinterpret_cast<std::uintptr_t>(m9) & ~std::uintptr_t{3}, false);
    const view::ViewFound v9 = view::FindView(i9);
    std::printf("AvP.exe: view pointer %s, main view %s, rotation setter %s\n", uht::source::Hex(v9.pointer).c_str(), uht::source::Hex(v9.mainView).c_str(),
                uht::source::Hex(v9.setRotation).c_str());
    CHECK(i9.InWritable(v9.mainView, 0x100));
    CHECK(v9.rotation == 0x0C);
    if (!v9.position) std::printf("AvP.exe: no position: %s\n", v9.positionWhy.c_str());
    CHECK(v9.position && *v9.position == 0x00);
    CHECK(script::Variable(i9, L"AVP.IsInGame") != 0);
}
#endif

}  // namespace

void Run(const char* name, void (*section)()) {
    try {
        section();
    } catch (const std::exception& e) {
        CHECK(false);
        std::printf("%s: %s\n", name, e.what());
    }
}

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    Run("frame", &Frame);
    Run("lens", &Lens);
    Run("split", &Split);
    Run("decoder", &Decoder);
    Run("thunk", &Thunk);
    Run("paths", &Paths);
    Run("profiles", &Profiles);
    Run("gates", &Gates);
#ifndef _WIN64
    if (const char* dir = std::getenv("AVP_GAME_DIR")) {
        try {
            InstalledAvp(dir);
        } catch (const std::exception& e) {
            CHECK(false);
            std::printf("installed game: %s\n", e.what());
        }
    } else {
        std::printf("AVP_GAME_DIR is not set; discovery on the installed game is not run\n");
    }
#else
    std::printf("Sniper Elite V2 Remastered's discovery is checked in the running game only\n");
#endif
    return uht::test::Tally();
}
