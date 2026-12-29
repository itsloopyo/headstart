// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// Finding how RoadCraft's engine puts a place on the screen, on a small x64 image built here, and what a camera that looks
// through the HUD's panel does with one.

#include "gs/sight.h"

#include "test_support.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <utility>
#include <vector>

using namespace uht::saber;
using saber_test::Check;

namespace {

constexpr unsigned kSize = 0x5000, kFunctions = 0x4000, kUnwind = 0x3000;
constexpr int kLoad = 0x10, kAdd = 0x58, kMultiply = 0x59, kSubtract = 0x5c, kDivide = 0x5e;

struct Faults {
    bool two = false;       // two functions put a place on the screen
    bool noWindow = false;  // what does knows no window
    bool oneBack = false;   // only one goes the other way
    bool noMarks = false;   // no object that the HUD's marks see through
    bool twoMarks = false;
    bool keepsNone = false;  // its second method does not keep the camera
    bool apart = false;     // one of its methods passes on to something else than the camera
    unsigned shift = 0;     // members that much further on
};

struct Fixture {
    std::vector<std::uint8_t> bytes = std::vector<std::uint8_t>(kSize);
    std::vector<std::pair<unsigned, unsigned>> functions;
    unsigned at = 0x1000;

    template <class T>
    void Put(unsigned where, T v) { std::memcpy(bytes.data() + where, &v, sizeof v); }
    // op xmm1, dword [rcx + member]
    void Use(int operation, unsigned member) {
        const bool near8 = member < 0x80;
        for (const int b : {0xf3, 0x0f, operation, near8 ? 0x49 : 0x89}) bytes[at++] = static_cast<std::uint8_t>(b);
        if (near8) bytes[at++] = static_cast<std::uint8_t>(member);
        else Put(at, member), at += 4;
    }
    template <class F>
    unsigned Function(const F& body) {
        at = (at + 15) & ~15u;
        const unsigned begin = at;
        body();
        while (at < begin + 0xc0) bytes[at++] = 0x90;
        bytes[at++] = 0xc3;
        functions.emplace_back(begin, at);
        return begin;
    }
    unsigned ToScreen(const Faults& f) {
        const unsigned s = f.shift;
        return Function([&] {
            Use(kLoad, 0), Use(kSubtract, 0x34), Use(kSubtract, 0x30), Use(kSubtract, 0x38), Use(kMultiply, 0x50), Use(kMultiply, 0x68);
            Use(kLoad, 0x80 + s), Use(kLoad, 0x130 + s), Use(kSubtract, f.noWindow ? 0x20 : 0x12c + s), Use(kMultiply, 0x2dc + s), Use(kAdd, 0x138 + s);
            Use(kDivide, 0x2ec + s), Use(kMultiply, 0x2e0 + s), Use(kAdd, 0x13c + s), Use(kDivide, 0x2f0 + s), Use(kAdd, 0x140 + s);
            Use(kLoad, 0x144 + s), Use(kDivide, 0x2ec + s), Use(kLoad, 0x13c + s), Use(kLoad, 0x148 + s), Use(kDivide, 0x2f0 + s), Use(kLoad, 0x140 + s);
        });
    }
    unsigned FromScreen(unsigned s, bool adds) {
        return Function([&] {
            Use(kLoad, 0x140 + s), Use(kLoad, 0x80 + s), Use(kSubtract, 0x13c + s), Use(kMultiply, 0x2f0 + s), Use(kMultiply, 0x2ec + s), Use(kAdd, 0x148 + s);
            Use(kDivide, 0x2dc + s), Use(kDivide, 0x2e0 + s), Use(kAdd, 0x12c + s), Use(kAdd, 0x130 + s), Use(kMultiply, 0x10);
            if (adds) Use(kAdd, 0x30), Use(kAdd, 0x34), Use(kAdd, 0x38);
        });
    }
    void Bytes(std::initializer_list<int> all) {
        for (const int b : all) bytes[at++] = static_cast<std::uint8_t>(b);
    }
    // mov rcx, [rcx + camera]; test rcx, rcx; jne `to`; ret
    unsigned PassesOn(int camera, unsigned to) {
        at = (at + 15) & ~15u;
        const unsigned begin = at;
        Bytes({0x48, 0x8b, 0x49, camera, 0x48, 0x85, 0xc9, 0x0f, 0x85}), Put(at, to - at - 4), at += 4;
        Bytes({0xc3});
        return begin;
    }
    // What the HUD's marks see through: Follow is its second method, the window's corners the ninth, and then three pass on.
    unsigned Marks(unsigned table, const Faults& f) {
        const int camera = 0x20 + static_cast<int>(f.shift);
        const unsigned gets = Function([&] { Bytes({0x48, 0x89, 0x43, f.keepsNone ? camera + 8 : camera}); });  // mov [rbx + camera], rax
        at = (at + 15) & ~15u;
        const unsigned corners = at;
        // mov rdx, [rcx + camera]; xor ecx, ecx; test rdx, rdx; lea rax, [rdx + corners]; cmove rax, rcx; ret
        Bytes({0x48, 0x8b, 0x51, camera, 0x33, 0xc9, 0x48, 0x85, 0xd2, 0x48, 0x8d, 0x82}), Put(at, 0x88 + f.shift), at += 4;
        Bytes({0x48, 0x0f, 0x44, 0xc1, 0xc3});
        const unsigned methods[] = {put, gets, put, put, put, put, put, put, corners, PassesOn(camera, put), PassesOn(camera, look), PassesOn(f.apart ? camera + 8 : camera, put)};
        for (const unsigned m : methods) Put<std::uint64_t>(table, 0x140000000 + m), table += 8;
        return gets;
    }
    unsigned put = 0, look = 0, place = 0, follow = 0;

    explicit Fixture(const Faults& f) {
        Put<std::uint16_t>(0, 0x5a4d), Put<unsigned>(0x3c, 0x80), Put<unsigned>(0x80, 0x4550), Put<std::uint16_t>(0x84, 0x8664);
        Put<std::uint16_t>(0x86, 4), Put<std::uint16_t>(0x94, 240), Put<std::uint16_t>(0x98, 0x20b), Put<unsigned>(0x98 + 56, kSize);
        const struct {
            const char* name;
            unsigned begin, size, flags;
        } sections[] = {{".text", 0x1000, 0x2000, 0x60000020}, {".rdata", kUnwind, 0x800, 0x40000040}, {".data", 0x3800, 0x800, 0xc0000040}, {".pdata", kFunctions, 0x1000, 0x40000040}};
        unsigned header = 0x98 + 240;
        for (const auto& s : sections) {
            std::memcpy(bytes.data() + header, s.name, std::strlen(s.name));
            Put(header + 8, s.size), Put(header + 12, s.begin), Put(header + 36, s.flags), header += 40;
        }
        bytes[kUnwind] = 1;
        // One that measures how far off a place is, and no more.
        Function([&] { Use(kSubtract, 0x30), Use(kSubtract, 0x34), Use(kSubtract, 0x38), Use(kLoad, 0x80); });
        put = ToScreen(f);
        if (f.two) ToScreen(f);
        look = FromScreen(f.shift, false);
        if (!f.oneBack) place = FromScreen(f.shift, true);
        if (!f.noMarks) follow = Marks(kUnwind + 0x100, f);
        if (f.twoMarks) Marks(kUnwind + 0x200, f);
        unsigned record = kFunctions;
        for (const auto& [begin, end] : functions) Put(record, begin), Put(record + 4, end), Put(record + 8, kUnwind), record += 12;
        Put<unsigned>(0x98 + 136, kFunctions), Put<unsigned>(0x98 + 140, record - kFunctions);
    }
    x64::ImageView View() const { return {bytes.data(), bytes.size(), 0x140000000}; }
};

void Finds(unsigned shift) {
    const Fixture f({.shift = shift});
    gs::SightCode c;
    if (!Check(gs::DiscoverSight(f.View(), c), "everything is found")) return void(std::printf("  %s\n", c.error.c_str()));
    Check(c.toScreen == f.put && c.fromScreen[0] == f.look && c.fromScreen[1] == f.place, "what puts a place on the screen, and both ways back");
    Check(c.nearPlane == 0x80 + shift && c.left == 0x12c + shift && c.bottom == 0x130 + shift && c.tall == 0x138 + shift, "the window");
    Check(c.follow == f.follow && c.followed == 0x20 + shift && c.corners == 0x8c + shift, "how the HUD's marks get their camera, and the corners of its window");
    Check(c.scaleX == 0x2dc + shift && c.scaleY == 0x2e0 + shift && c.width == 0x144 + shift && c.height == 0x148 + shift, "the pixels to a unit of it, and the screen");
}

void Rejects(const Faults& faults, const char* why, const char* what) {
    const Fixture f(faults);
    gs::SightCode c;
    const bool found = gs::DiscoverSight(f.View(), c);
    if (!Check(!found && c.error == why && !c.toScreen, what)) std::printf("  %s\n", c.error.c_str());
}

}  // namespace

int main() {
    saber_test::Run("found", [] { Finds(0), Finds(0x40); });
    saber_test::Run("refused", [] {
        Rejects({.two = true}, "what puts a place on the screen is ambiguous", "two that put a place on the screen are refused");
        Rejects({.noWindow = true}, "what puts a place on the screen was not found", "and one that knows no window");
        Rejects({.oneBack = true}, "what finds a place under the screen was found 1 times", "and only one way back");
        Rejects({.noMarks = true}, "what the HUD's marks see through was not found", "nothing that the HUD's marks see through");
        Rejects({.apart = true}, "what the HUD's marks see through was not found", "one that asks two cameras");
        Rejects({.keepsNone = true}, "how the HUD's marks get their camera was not found", "one whose second method is something else");
        Rejects({.twoMarks = true}, "what the HUD's marks see through is ambiguous", "and two of them");
    });
    saber_test::Run("through the panel", [] {
        const gs::SightCode c{.nearPlane = 0, .left = 4, .bottom = 8, .tall = 12, .scaleX = 16, .scaleY = 20, .width = 24, .height = 28, .corners = 32};
        float camera[16] = {0.1f, 0, 0, 0, 0, 0, 1920, 1080};
        const uht::vr::Edges panel = uht::vr::EdgesOfHud({0.25f, 0.1f, 0.5f}, 1920.0f / 1080);
        gs::LookThrough(reinterpret_cast<std::uint8_t*>(camera), c, panel);
        // As the engine does it: a place `x` to the right and `y` up, one unit ahead.
        const auto on = [&](float x, float y) { return std::pair((x * camera[0] - camera[1]) * camera[4], (camera[2] - y * camera[0] + camera[3]) * camera[5]); };
        const auto is = [](std::pair<float, float> a, float x, float y) { return std::fabs(a.first - x) < 0.01f && std::fabs(a.second - y) < 0.01f; };
        Check(is(on(panel.left, panel.up), 0, 0), "the panel's upper left corner is the screen's");
        Check(is(on(panel.right, panel.down), 1920, 1080), "so is the lower right one");
        Check(camera[8] == camera[1] && camera[9] == camera[2] && camera[10] - camera[8] > 0 && camera[11] == camera[9] && camera[12] == camera[10] &&
                  std::fabs(camera[13] - camera[9] - camera[3]) < 1e-6f && camera[14] == camera[8] && camera[15] == camera[13],
              "the window's corners go round from the lower left one");
        // The middle of the panel, from a head 25 cm to its right, 10 cm above and half a metre nearer than two.
        Check(is(on(-0.25f / 1.5f, -0.1f / 1.5f), 960, 540), "and its middle, from a head that leans");
    });
    return saber_test::Summary("gs_sight");
}
