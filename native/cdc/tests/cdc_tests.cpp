// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <initializer_list>
#include <iterator>
#include <optional>
#include <string>
#include <utility>

#include <cameraunlock/memory/exe_mapper.h>

#include "cdc_math.h"
#include "check.h"
#include "code.h"
#include "discover.h"
#include "profile.h"

using namespace uht::cdc;
using uht::test::Near;
using uht::Rot;
using uht::Vec3;

namespace {

constexpr double kUnits = 316.05;

// A world transform: rows right, down, forward, position; w kept in column 4.
void Matrix(const V3& right, const V3& down, const V3& forward, const V3& pos, float* m) {
    const V3 rows[4] = {right, down, forward, pos};
    for (int r = 0; r < 4; ++r) {
        m[r * 4] = static_cast<float>(rows[r].x);
        m[r * 4 + 1] = static_cast<float>(rows[r].y);
        m[r * 4 + 2] = static_cast<float>(rows[r].z);
        m[r * 4 + 3] = r == 3 ? 1.0f : 0.0f;
    }
}

bool Same(const V3& a, const V3& b, double tol = 1e-5) { return Near(a.x, b.x, tol) && Near(a.y, b.y, tol) && Near(a.z, b.z, tol); }

// The world is right-handed with +Z up, so a camera facing +X with up +Z has
// its right along -Y; that is the shared frame's level view straight ahead.
void TheAxesMapOntoTheSharedFrame() {
    float m[16];
    Matrix({0, -1, 0}, {0, 0, -1}, {1, 0, 0}, {316.05, 632.1, 948.15}, m);
    const auto t = ReadTransform(m);
    CHECK(t.has_value());
    Vec3 eye{};
    Rot rot{};
    ToShared(*t, kUnits, eye, rot);
    CHECK(Near(rot.pitch, 0) && Near(rot.yaw, 0) && Near(rot.roll, 0));
    CHECK(Near(eye.x, 100, 1e-3) && Near(eye.y, -200, 1e-3) && Near(eye.z, 300, 1e-3));
}

// Facing the camera's right (world -Y) is a yaw of +90; facing up is pitch +90's way.
void TurnsReadWithTheirSigns() {
    float m[16];
    Matrix({-1, 0, 0}, {0, 0, -1}, {0, -1, 0}, {0, 0, 0}, m);
    Vec3 eye{};
    Rot rot{};
    ToShared(*ReadTransform(m), kUnits, eye, rot);
    CHECK(Near(rot.yaw, 90, 1e-4) && Near(rot.pitch, 0, 1e-4));
    const double s = std::sqrt(0.5);
    Matrix({0, -1, 0}, {s, 0, -s}, {s, 0, s}, {0, 0, 0}, m);
    ToShared(*ReadTransform(m), kUnits, eye, rot);
    CHECK(Near(rot.pitch, 45, 1e-4) && Near(rot.yaw, 0, 1e-4) && Near(rot.roll, 0, 1e-4));
    // Rolled to the right: the top of the view goes right, so down goes left (+Y world).
    Matrix({0, -s, -s}, {0, s, -s}, {1, 0, 0}, {0, 0, 0}, m);
    ToShared(*ReadTransform(m), kUnits, eye, rot);
    CHECK(Near(rot.roll, 45, 1e-4) && Near(rot.pitch, 0, 1e-4));
}

void AViewRoundTrips() {
    float m[16];
    Matrix({0, -1, 0}, {0, 0, -1}, {1, 0, 0}, {10, 20, 30}, m);
    const Transform t = *ReadTransform(m);
    const Vec3 eye{12.5, -40, 77};
    const Rot rot{-20, 135, 10};
    const Transform moved = FromShared(t, kUnits, eye, rot);
    Vec3 e2{};
    Rot r2{};
    ToShared(moved, kUnits, e2, r2);
    CHECK(Near(e2.x, eye.x, 1e-6) && Near(e2.y, eye.y, 1e-6) && Near(e2.z, eye.z, 1e-6));
    CHECK(Near(r2.pitch, rot.pitch, 1e-6) && Near(r2.yaw, rot.yaw, 1e-6) && Near(r2.roll, rot.roll, 1e-6));
    // Right-handed again: right x down is forward.
    const V3 c{moved.right.y * moved.down.z - moved.right.z * moved.down.y, moved.right.z * moved.down.x - moved.right.x * moved.down.z,
               moved.right.x * moved.down.y - moved.right.y * moved.down.x};
    CHECK(Same(c, moved.forward));
}

void WritingKeepsScaleAndW() {
    float m[16];
    Matrix({0, -2, 0}, {0, 0, -1}, {1, 0, 0}, {1, 2, 3}, m);
    m[15] = 0.5f;
    m[3] = 7.0f;
    Transform t = *ReadTransform(m);
    CHECK(Near(t.scale[0], 2));
    WriteTransform(t, m);
    CHECK(Near(m[1], -2) && m[15] == 0.5f && m[3] == 7.0f);
}

void ATransformThatIsNotACamerasIsRefused() {
    float m[16];
    Matrix({0, -1, 0}, {0, -1, 0}, {1, 0, 0}, {0, 0, 0}, m);
    CHECK(!ReadTransform(m));
    Matrix({0, 0, 0}, {0, 0, -1}, {1, 0, 0}, {0, 0, 0}, m);
    CHECK(!ReadTransform(m));
    Matrix({0, -1, 0}, {0, 0, -1}, {1, 0, 0}, {NAN, 0, 0}, m);
    CHECK(!ReadTransform(m));
}

// A point dead ahead is the centre; one to the right of the view lands right of it.
void TheAimProjectsThroughTheDrawnView() {
    float m[16];
    Matrix({0, -1, 0}, {0, 0, -1}, {1, 0, 0}, {0, 0, 0}, m);
    const Transform view = *ReadTransform(m);
    const auto centre = Project(view, {1000, 0, 0}, 0.5, 16.0 / 9.0);
    CHECK(centre && Near(centre->x, 0) && Near(centre->y, 0));
    const auto right = Project(view, {1000, -500, -250}, 0.5, 2.0);
    CHECK(right && Near(right->x, 0.5 / (2 * 0.5 * 2.0)) && Near(right->y, 0.25 / (2 * 0.5)));
    CHECK(!Project(view, {-10, 0, 0}, 0.5, 2.0));
    CHECK(Near(HorizontalFovDeg(std::tan(45 * kDeg / 2) * 1, 1.0), 45, 1e-9));
}

constexpr const char* kMinimal = "schema = 1\n[game]\nname = \"G\"\nengine = \"cdc\"\nexe = \"g.exe\"\nanticheat = []\n";

void TheProfileReadsWhatTheGameLacks() {
    const profile::Profile p = profile::Parse(std::string(kMinimal) + "[absent]\nlight-follow = \"no torch\"\n[collision]\nradius_cm = 20\n", "t");
    CHECK(p.absent.at("light-follow") == "no torch" && Near(p.collision.radiusCm, 20));
    CHECK(uht::test::Throws([] { profile::Parse(std::string(kMinimal) + "[absent]\nhead = \"x\"\n", "t"); }));
    CHECK(uht::test::Throws([] { profile::Parse(std::string(kMinimal) + "[absent]\nlight-follow = \" \"\n", "t"); }));
    CHECK(uht::test::Throws([] { profile::Parse(std::string(kMinimal) + "[[gate]]\nkind = \"while_true\"\npath = \"a.b\"\nreason = \"r\"\n", "t"); }));
    CHECK(uht::test::Throws([] { profile::Parse(std::string(kMinimal) + "[nonsense]\nx = 1\n", "t"); }));
}

// DXHR_GAME_DIR and DXHRDC_GAME_DIR name the folders of Human Revolution and
// its Director's Cut; discovery runs on the exe in each. The trace's hit record
// and the GFx number value are laid out as the backend took as fixed until
// 2026-11-25.
void DiscoveryReadsTheInstalledGames() {
    const std::pair<const char*, const char*> games[] = {{"DXHR_GAME_DIR", "dxhr.exe"}, {"DXHRDC_GAME_DIR", "DXHRDC.exe"}};
    for (const auto& [var, exe] : games) {
        const char* dir = std::getenv(var);
        if (!dir || !*dir) {
            std::printf("%s is not set; discovery on %s is not run\n", var, exe);
            continue;
        }
        const cameraunlock::memory::MappedExe m = cameraunlock::memory::MapExe(std::string(dir) + "\\" + exe, cameraunlock::memory::PointersAt::WhereItLies);
        found::Found f;
        try {
            f = found::Discover(found::code::Code(found::code::FromHeaders(m.Address())));
        } catch (const std::exception& e) {
            std::printf("   %s: discovery threw: %s\n", exe, e.what());
            CHECK(false);
            continue;
        }
        if (!f.hit.value) std::printf("   %s: no hit record: %s\n", exe, f.hit.why.c_str());
        CHECK(f.hit.value && f.hit.value->size == 0x40 && f.hit.value->point == 0x10);
        if (f.hit.value && !f.hit.value->normal) std::printf("   %s: no normal: %s\n", exe, f.hit.value->normalWhy.c_str());
        CHECK(f.hit.value && f.hit.value->normal == 0x20u);
        if (!f.reticle.value) std::printf("   %s: no reticle: %s\n", exe, f.reticle.why.c_str());
        CHECK(f.reticle.value && f.reticle.value->gfxType == 4 && f.reticle.value->gfxNumberType == 3 && f.reticle.value->gfxNumber == 8);
    }
}

// The immediates discovery reads, decoded from bytes with their top bit set,
// come out as the old decoder gave them: an imm16 zero-extended (ret n, and
// push imm16 for the trace kind), an imm32 and 83's sign-extended byte as
// they stand (the switch bound and mask, the handler a binding stores, push
// imm8 for the player state).
void ImmediatesReadAsTheOldDecoderGaveThem() {
    const auto decode = [](std::initializer_list<std::uint8_t> bytes) {
        static std::uint8_t at[16];
        std::fill(std::begin(at), std::end(at), std::uint8_t{0x90});
        std::copy(bytes.begin(), bytes.end(), at);
        const std::optional<found::code::Insn> in = found::code::Decode(reinterpret_cast<std::uintptr_t>(at));
        CHECK(in.has_value() && in->len == bytes.size() && in->has_imm);
        return in.value_or(found::code::Insn{});
    };
    CHECK(static_cast<std::uint16_t>(decode({0xC2, 0x00, 0x80}).imm) == 0x8000u);
    const found::code::Insn push16 = decode({0x66, 0x68, 0x34, 0x92});
    CHECK(push16.opsize16 && static_cast<std::uint16_t>(push16.imm) == 0x9234u);
    const found::code::Insn push32 = decode({0x68, 0x00, 0x00, 0x00, 0x90});
    CHECK(!push32.opsize16 && static_cast<std::uint32_t>(push32.imm) == 0x90000000u);
    CHECK(static_cast<std::uint32_t>(decode({0x81, 0xFA, 0x00, 0x00, 0x00, 0x80}).imm) == 0x80000000u);
    CHECK(static_cast<std::uint32_t>(decode({0x83, 0xE2, 0x8F}).imm) == 0xFFFFFF8Fu);
    CHECK(static_cast<std::uint32_t>(decode({0xC7, 0x40, 0x10, 0x00, 0x10, 0x40, 0xF0}).imm) == 0xF0401000u);
    CHECK(static_cast<std::uint32_t>(decode({0x6A, 0xFF}).imm) == 0xFFFFFFFFu);
}

void TheShippedProfilesLoadForTheirGames() {
    const std::wstring dir = L"" UHT_CDC_PROFILES;
    const profile::Profile p = profile::Load(dir, L"dxhr.exe");
    CHECK(p.name == "Deus Ex: Human Revolution");
    CHECK(p.anticheat && p.anticheat->empty());
    CHECK(p.absent.count("light-follow") == 1);
    CHECK(profile::Load(dir, L"Unknown.exe").source.rfind("engine defaults", 0) == 0);
    const profile::Profile dc = profile::Load(dir, L"DXHRDC.exe");
    CHECK(dc.name == "Deus Ex: Human Revolution - Director's Cut");
    CHECK(dc.anticheat && dc.anticheat->empty());
    CHECK(dc.absent.count("light-follow") == 1);
}

}  // namespace

int main() {
    uht::test::Run("TheAxesMapOntoTheSharedFrame", [] { TheAxesMapOntoTheSharedFrame(); });
    uht::test::Run("TurnsReadWithTheirSigns", [] { TurnsReadWithTheirSigns(); });
    uht::test::Run("AViewRoundTrips", [] { AViewRoundTrips(); });
    uht::test::Run("WritingKeepsScaleAndW", [] { WritingKeepsScaleAndW(); });
    uht::test::Run("ATransformThatIsNotACamerasIsRefused", [] { ATransformThatIsNotACamerasIsRefused(); });
    uht::test::Run("TheAimProjectsThroughTheDrawnView", [] { TheAimProjectsThroughTheDrawnView(); });
    uht::test::Run("TheProfileReadsWhatTheGameLacks", [] { TheProfileReadsWhatTheGameLacks(); });
    uht::test::Run("DiscoveryReadsTheInstalledGames", [] { DiscoveryReadsTheInstalledGames(); });
    uht::test::Run("ImmediatesReadAsTheOldDecoderGaveThem", [] { ImmediatesReadAsTheOldDecoderGaveThem(); });
    uht::test::Run("TheShippedProfilesLoadForTheirGames", [] { TheShippedProfilesLoadForTheirGames(); });
    return uht::test::Tally();
}
