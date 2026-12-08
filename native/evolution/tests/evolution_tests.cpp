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
#include <vector>

#include "check.h"
#include "code.h"
#include "discover.h"
#include "evolution_math.h"
#include "map_image.h"

using namespace uht::evolution;
namespace code = ::uht::lionhead::code;
namespace tools = ::uht::lionhead::tools;
using uht::Rot;
using uht::Vec3;
using uht::test::Near;

namespace {

bool NearV(V3 a, V3 b, double t = 1e-6) { return Near(a.x, b.x, t) && Near(a.y, b.y, t) && Near(a.z, b.z, t); }

std::uint8_t g_code[16];

std::optional<code::Insn> DecodeBytes(std::initializer_list<std::uint8_t> bytes) {
    std::fill(std::begin(g_code), std::end(g_code), std::uint8_t{0x90});
    std::copy(bytes.begin(), bytes.end(), g_code);
    code::SetCopyOffset(0);
    return code::Decode(reinterpret_cast<std::uintptr_t>(g_code));
}

// The immediates discovery compares, read back the way the old decoder gave
// them: an imm32 as 32 bits and ret's imm16 as 16, so a pop count or an
// address above 2 GB is not taken for a negative number.
void TheImmediatesReadAsDiscoveryComparesThem() {
    // ret 4, and ret 0x8000, which reads as -32768 widened.
    std::optional<code::Insn> in = DecodeBytes({0xC2, 0x04, 0x00});
    CHECK(in && code::Ret(*in) && in->opcode == 0xC2 && static_cast<std::uint16_t>(in->imm) == 4u);
    in = DecodeBytes({0xC2, 0x00, 0x80});
    CHECK(in && code::Ret(*in) && static_cast<std::uint16_t>(in->imm) == 0x8000u && in->imm != 0x8000);
    // push 0x00A1B2C8, and push 0x80001000.
    in = DecodeBytes({0x68, 0xC8, 0xB2, 0xA1, 0x00});
    CHECK(in && in->opcode == 0x68 && in->has_imm && static_cast<std::uint32_t>(in->imm) == 0x00A1B2C8u);
    in = DecodeBytes({0x68, 0x00, 0x10, 0x00, 0x80});
    CHECK(in && static_cast<std::uint32_t>(in->imm) == 0x80001000u);
    // mov dword ptr [esi], 0x00D4C3B0: a constructor storing its vtable.
    in = DecodeBytes({0xC7, 0x06, 0xB0, 0xC3, 0xD4, 0x00});
    CHECK(in && in->opcode == 0xC7 && in->HasMemory() && in->mod == 0 && in->base == code::kEsi && in->index < 0 &&
          static_cast<std::uint32_t>(in->imm) == 0x00D4C3B0u);
    // mov ecx, 0x00E5F6A8, and mov dword ptr [0x00E5F6A8], 0x00D4C3B0: the
    // registration's type object and the vtable stored into it.
    in = DecodeBytes({0xB9, 0xA8, 0xF6, 0xE5, 0x00});
    CHECK(in && in->opcode == 0xB9 && in->has_imm && static_cast<std::uint32_t>(in->imm) == 0x00E5F6A8u);
    in = DecodeBytes({0xC7, 0x05, 0xA8, 0xF6, 0xE5, 0x00, 0xB0, 0xC3, 0xD4, 0x00});
    CHECK(in && in->IsAbsolute() && static_cast<std::uint32_t>(in->disp) == 0x00E5F6A8u && static_cast<std::uint32_t>(in->imm) == 0x00D4C3B0u);
    // push word 0x8000 (66 68 iw): 0x8000 to the old decoder, 0xFFFF8000 read
    // as 32 bits, and neither is an address in the image.
    in = DecodeBytes({0x66, 0x68, 0x00, 0x80});
    CHECK(in && in->opsize16 && static_cast<std::uint16_t>(in->imm) == 0x8000u && static_cast<std::uint32_t>(in->imm) == 0xFFFF8000u);
}

void TheDecoderReadsTheSseStoresDiscoveryLooksFor() {
    // movss dword ptr [esi+0x3A4], xmm0: the FOV store, F3 first.
    std::optional<code::Insn> in = DecodeBytes({0xF3, 0x0F, 0x11, 0x86, 0xA4, 0x03, 0x00, 0x00});
    CHECK(in && in->map == 1 && in->opcode2 == 0x11 && in->base == code::kEsi && in->disp == 0x3A4 &&
          *static_cast<const std::uint8_t*>(code::Bytes(in->rva)) == 0xF3);
    // movaps xmmword ptr [esi+0x2C0], xmm1, and movaps xmm1, [eax+0x10].
    in = DecodeBytes({0x0F, 0x29, 0x8E, 0xC0, 0x02, 0x00, 0x00});
    CHECK(in && in->map == 1 && in->opcode2 == 0x29 && in->reg == 1 && in->base == code::kEsi && in->disp == 0x2C0);
    in = DecodeBytes({0x0F, 0x28, 0x48, 0x10});
    CHECK(in && in->map == 1 && in->opcode2 == 0x28 && in->reg == 1 && in->base == code::kEax && in->disp == 0x10);
}

void TheCameraAtRestLooksDownTheSharedForward() {
    // A camera at rest looks down +z with +y up and +x right.
    const Basis rest{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    const Rot r = RotOf(rest);
    CHECK(Near(r.pitch, 0) && Near(r.yaw, 0) && Near(r.roll, 0));
    const Vec3 f = ToSharedDir(rest.forward), right = ToSharedDir(rest.right), up = ToSharedDir(rest.up);
    CHECK(Near(f.x, 1) && Near(right.y, 1) && Near(up.z, 1));
}

void TurningRightIsAPositiveYawAndLookingUpAPositivePitch() {
    // Facing the engine's +x (its right at rest) is a quarter turn right.
    CHECK(Near(RotOf({{0, 0, -1}, {0, 1, 0}, {1, 0, 0}}).yaw, 90));
    // Facing up +y, the up axis tipped back to -z.
    CHECK(Near(RotOf({{1, 0, 0}, {0, 0, -1}, {0, 1, 0}}).pitch, 90));
    // A roll right lowers the right axis.
    const Basis rolled = BasisOf({0, 0, 30});
    CHECK(rolled.right.y < 0 && Near(RotOf(rolled).roll, 30));
}

void ARotationSurvivesTheRoundTrip() {
    for (const Rot r : {Rot{10, 20, 5}, Rot{-35, 170, -12}, Rot{60, -90, 0}, Rot{0, -179, 40}}) {
        const Rot back = RotOf(BasisOf(r));
        CHECK(Near(back.pitch, r.pitch, 1e-9) && Near(back.yaw, r.yaw, 1e-9) && Near(back.roll, r.roll, 1e-9));
        const Basis b = BasisOf(r);
        CHECK(Near(Dot(b.right, b.up), 0, 1e-12) && Near(Dot(b.up, b.forward), 0, 1e-12) && Near(Dot(b.right, b.forward), 0, 1e-12));
    }
}

void PointsGoBetweenMetresAndCentimetres() {
    const V3 e{1.5, 2, -3};
    const Vec3 s = ToSharedPoint(e);
    CHECK(Near(s.x, -300) && Near(s.y, 150) && Near(s.z, 200));
    CHECK(NearV(FromSharedPoint(s), e, 1e-12));
}

void TheViewMatrixUndoesTheEye() {
    const Basis b = BasisOf({15, 40, 3});
    const V3 eye{4, 1.7, -9};
    float m[16];
    ViewMatrix(b, eye, m);
    // A row vector times the view: the eye goes to the origin, a point ahead of it to +z.
    const auto apply = [&](V3 p) {
        return V3{p.x * m[0] + p.y * m[4] + p.z * m[8] + m[12], p.x * m[1] + p.y * m[5] + p.z * m[9] + m[13],
                  p.x * m[2] + p.y * m[6] + p.z * m[10] + m[14]};
    };
    CHECK(NearV(apply(eye), {0, 0, 0}, 1e-5));
    CHECK(NearV(apply(eye + b.forward * 2), {0, 0, 2}, 1e-5));
    CHECK(NearV(apply(eye + b.right), {1, 0, 0}, 1e-5));
    CHECK(NearV(apply(eye + b.up), {0, 1, 0}, 1e-5));
    CHECK(m[3] == 0 && m[7] == 0 && m[11] == 0 && m[15] == 1);
}

// What discovery finds in an installed build, checked by hand in its code.
struct InstalledBuild {
    const char* game;
    std::uint32_t timeDateStamp, sizeOfImage;
    std::uintptr_t cameraVtable, update, transformed, viewProjection;
    std::uintptr_t avatarVtable;
    std::int32_t reticleShown, posture, health;
    std::uintptr_t flashVtable, setNumber, getVariable;
    std::int32_t entityPosition, entityWorld, cameraFov, cameraAspect;
    std::int32_t playerHandle;
    std::uint32_t zoomBit;
    std::int32_t playerSetNumber, playerGetVariable;
    std::int32_t cameraView, cameraAxes;
    std::uintptr_t humanPlayerVtable;
    std::int32_t isLocal;
    std::int32_t flashPlayer, scaleX, scaleY, width, height;
};

std::vector<InstalledBuild> InstalledBuilds() {
    return {
        {"The Darkness II, Steam (DarknessII.exe)", 0x4F68A875, 0x00DEC000, 0x00FF2800, 0x0077A810, 0x00A945F0, 0x004BE0C0, 0x01001630, 0x2439, 0x548, 0x4C0,
         0x00FDA6E8, 0x00C872E0, 0x00B0D4F0, 0x30, 0x70, 0x5F8, 0x5F4, 0x4E4, 1, 0x20, 0x2C, 0x480, 0x5C0, 0x00FE3EE8, 0x130, 0x30,
         0x60, 0x64, 0x68, 0x6C},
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
    CHECK(f.core.cameraVtable == b->cameraVtable);
    CHECK(f.core.update == b->update && f.core.transformed == b->transformed);
    CHECK(f.core.viewProjection == b->viewProjection);
    CHECK(f.player.avatarVtable == b->avatarVtable);
    CHECK(f.player.reticleShown == b->reticleShown);
    CHECK(f.player.posture == b->posture && f.player.health == b->health);
    CHECK(f.core.entityPosition == b->entityPosition && f.core.entityWorld == b->entityWorld);
    CHECK(f.core.cameraFov == b->cameraFov && f.core.cameraAspect == b->cameraAspect);
    CHECK(f.player.playerHandle == b->playerHandle);
    CHECK(f.player.zoomBit == b->zoomBit);
    CHECK(f.core.cameraView == b->cameraView && f.core.cameraAxes == b->cameraAxes);
    CHECK(f.player.humanPlayerVtable == b->humanPlayerVtable && f.player.isLocal == b->isLocal);
    CHECK(f.hud.has_value());
    if (!f.hud) {
        std::printf("   the HUD was not found: %s\n", f.hudMissing.c_str());
        return;
    }
    CHECK(f.hud->flashVtable == b->flashVtable && f.hud->setNumber == b->setNumber && f.hud->getVariable == b->getVariable);
    CHECK(f.hud->playerSetNumber == b->playerSetNumber && f.hud->playerGetVariable == b->playerGetVariable);
    CHECK(f.hud->player == b->flashPlayer);
    CHECK(f.hud->scaleX == b->scaleX && f.hud->scaleY == b->scaleY && f.hud->width == b->width && f.hud->height == b->height);
}

void AnAimAheadShowsAtTheCentreAndATurnMovesItTheOtherWay() {
    const Basis rest = BasisOf({0, 0, 0});
    const Ndc centre = Project(rest.forward, rest, 1, 1);
    CHECK(Near(centre.x, 0) && Near(centre.y, 0));
    // The head turned right and up: the clean aim shows left of and below the centre.
    const Basis turned = BasisOf({10, 20, 0});
    const Ndc aim = Project(rest.forward, turned, std::tan(Rad(40)), std::tan(Rad(25)));
    CHECK(aim.x < 0 && aim.y < 0 && aim.x > -1 && aim.y > -1);
    CHECK(Near(aim.x, -std::tan(Rad(20)) / std::tan(Rad(40)), 0.05));
    // A pure roll at pitch 0 leaves it at the centre.
    const Ndc rolled = Project(rest.forward, BasisOf({0, 0, 25}), 1, 1);
    CHECK(Near(rolled.x, 0) && Near(rolled.y, 0));
    // Behind the drawn view, on the edge of its side.
    const Ndc behind = Project(rest.forward, BasisOf({0, 120, 0}), 1, 1);
    CHECK(Near(std::fmax(std::fabs(behind.x), std::fabs(behind.y)), 1) && behind.x < 0);
}

void TheStageMoveFollowsProjectPosition() {
    // The picture's right and top edges are half the screen, in stage units, from its centre.
    const StageOffset right = ToStage(1, 0, 1280, 720, 0.875, 0.811), top = ToStage(0, 1, 1280, 720, 0.875, 0.811);
    CHECK(Near(right.x, 640 * 0.875, 1e-9) && Near(right.y, 0, 1e-9));
    CHECK(Near(top.x, 0, 1e-9) && Near(top.y, -360 * 0.811, 1e-9));
    // In between, the move is linear.
    for (const double nx : {-0.7, 0.0, 0.4})
        for (const double ny : {-0.3, 0.0, 0.9}) {
            const StageOffset d = ToStage(nx, ny, 1280, 720, 0.875, 0.811);
            CHECK(Near(d.x, nx * right.x, 1e-9) && Near(d.y, ny * top.y, 1e-9));
        }
    // Right on the picture is right on the stage; up on the picture is up, a smaller stage y.
    CHECK(ToStage(0.5, 0.5, 1280, 720, 1, 1).x > 0 && ToStage(0.5, 0.5, 1280, 720, 1, 1).y < 0);
}

}  // namespace

int main() {
    uht::test::Run("TheCameraAtRestLooksDownTheSharedForward", [] { TheCameraAtRestLooksDownTheSharedForward(); });
    uht::test::Run("TurningRightIsAPositiveYawAndLookingUpAPositivePitch", [] { TurningRightIsAPositiveYawAndLookingUpAPositivePitch(); });
    uht::test::Run("ARotationSurvivesTheRoundTrip", [] { ARotationSurvivesTheRoundTrip(); });
    uht::test::Run("PointsGoBetweenMetresAndCentimetres", [] { PointsGoBetweenMetresAndCentimetres(); });
    uht::test::Run("TheViewMatrixUndoesTheEye", [] { TheViewMatrixUndoesTheEye(); });
    uht::test::Run("AnAimAheadShowsAtTheCentreAndATurnMovesItTheOtherWay", [] { AnAimAheadShowsAtTheCentreAndATurnMovesItTheOtherWay(); });
    uht::test::Run("TheStageMoveFollowsProjectPosition", [] { TheStageMoveFollowsProjectPosition(); });
    uht::test::Run("TheImmediatesReadAsDiscoveryComparesThem", [] { TheImmediatesReadAsDiscoveryComparesThem(); });
    uht::test::Run("TheDecoderReadsTheSseStoresDiscoveryLooksFor", [] { TheDecoderReadsTheSseStoresDiscoveryLooksFor(); });
    const char* exes = std::getenv("EVOLUTION_GAME_EXES");
    if (!exes || !*exes) {
        std::printf("No exe named in EVOLUTION_GAME_EXES: the installed-game check did not run.\n");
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
