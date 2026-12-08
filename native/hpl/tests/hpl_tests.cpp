// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <initializer_list>
#include <string>
#include <vector>

#include "../../hpl3/src/frame.h"
#include "check.h"
#include "code.h"
#include "discover.h"
#include "held.h"
#include "map_image.h"
#include "shape.h"

using namespace uht::hpl;
namespace code = ::uht::lionhead::code;
namespace lionhead_tools = ::uht::lionhead::tools;
namespace frame = ::uht::hpl3;
using uht::test::Near;

namespace {

void AHeadTurnedRightPutsTheAimLeftOfCentre() {
    frame::CameraPose clean;
    double forward[3];
    frame::Forward(clean.yaw, clean.pitch, forward);
    const double target[3] = {forward[0] * 10, forward[1] * 10, forward[2] * 10};
    frame::CameraPose drawn = clean;
    // The shared frame's yaw is positive to the right (frame.h).
    frame::FromShared(uht::Rot{0, 20, 0}, drawn);
    double x = 0, y = 0;
    CHECK(frame::Project(drawn, target, 1.0, 16.0 / 9.0, x, y));
    CHECK(x < -0.1 && Near(y, 0, 1e-9));
    // Looking up puts it below the centre.
    frame::FromShared(uht::Rot{15, 0, 0}, drawn);
    CHECK(frame::Project(drawn, target, 1.0, 16.0 / 9.0, x, y));
    CHECK(y < -0.1 && Near(x, 0, 1e-9));
}

// A held model turns about the eye by LightMultiplier times the head's turn, at
// most a quarter turn, and comes along with the eye.
void AHeldModelLeadsTheHeadAboutTheEye() {
    frame::CameraPose clean;
    clean.yaw = 0.4;
    clean.pitch = -0.2;
    clean.pos[0] = 3;
    clean.pos[1] = 1.6;
    clean.pos[2] = -2;
    frame::CameraPose drawn = clean;
    drawn.yaw = clean.yaw + 20 * frame::kDeg;
    const auto angle = [](const frame::Rot3& r) { return held::Angle(r) / frame::kDeg; };
    CHECK(Near(angle(held::Turn(clean, drawn, 1.5)), 30, 1e-6));
    CHECK(Near(angle(held::Turn(clean, drawn, 1.0)), 20, 1e-6));
    CHECK(Near(angle(held::Turn(clean, drawn, 0.0)), 0, 1e-6));
    // Held to 90 degrees, and past a head turn of 90 to the head's own turn.
    drawn.yaw = clean.yaw + 80 * frame::kDeg;
    CHECK(Near(angle(held::Turn(clean, drawn, 1.5)), 90, 1e-6));
    drawn.yaw = clean.yaw + 120 * frame::kDeg;
    CHECK(Near(angle(held::Turn(clean, drawn, 1.5)), 120, 1e-6));
    // Pitch and yaw together turn 1.5 times as far about the head turn's own axis.
    drawn.yaw = clean.yaw + 20 * frame::kDeg;
    drawn.pitch = clean.pitch + 15 * frame::kDeg;
    const frame::Rot3 cleanTurn = frame::Compose(clean.yaw, clean.pitch, clean.roll);
    const frame::Rot3 head = frame::Mul(frame::Transpose(cleanTurn), frame::Compose(drawn.yaw, drawn.pitch, drawn.roll));
    const frame::Rot3 tilted = held::Turn(clean, drawn, 1.5);
    CHECK(Near(angle(tilted), 1.5 * angle(head), 1e-6));
    const frame::Rot3 back = frame::Mul(frame::Mul(frame::Transpose(cleanTurn), tilted), cleanTurn);
    CHECK(Near(back.m[7] - back.m[5], (head.m[7] - head.m[5]) * std::sin(held::Angle(back)) / std::sin(held::Angle(head)), 1e-6));
    drawn.pitch = clean.pitch;
    // A model 0.3 m down the clean view and level with it: turned with a head
    // yaw of 20 at 1.5x it sits 0.3 m down a view yawed 30, and faces that way.
    drawn = clean;
    drawn.yaw = clean.yaw + 20 * frame::kDeg;
    drawn.pos[0] += 0.1;
    double forward[3];
    frame::Forward(clean.yaw, clean.pitch, forward);
    const frame::Rot3 c = frame::Compose(clean.yaw, clean.pitch, clean.roll);
    float model[16] = {};
    for (int row = 0; row < 3; ++row) {
        for (int col = 0; col < 3; ++col) model[row * 4 + col] = static_cast<float>(c.m[row * 3 + col]);
        model[row * 4 + 3] = static_cast<float>(clean.pos[row] + forward[row] * 0.3);
    }
    model[15] = 1;
    float out[16];
    held::Carry(model, held::Turn(clean, drawn, 1.5), clean.pos, drawn.pos, out);
    double led[3];
    frame::Forward(clean.yaw + 30 * frame::kDeg, clean.pitch, led);
    const frame::Rot3 facing = frame::Compose(clean.yaw + 30 * frame::kDeg, clean.pitch, clean.roll);
    for (int row = 0; row < 3; ++row) {
        CHECK(Near(out[row * 4 + 3], drawn.pos[row] + led[row] * 0.3, 1e-5));
        for (int col = 0; col < 3; ++col) CHECK(Near(out[row * 4 + col], facing.m[row * 3 + col], 1e-5));
    }
    CHECK(out[15] == 1);
}

// A carried model ([held] carried) is not turned: under a head turn it stays
// where the game put it and lands on the screen where the world behind it
// does, where the same model turned with the head at 1.5x lands elsewhere;
// under a lean it goes with the eye, facing as the game had it. A model both
// lists name is turned, and one neither names is left.
void ACarriedModelSlidesWithTheWorld() {
    const std::vector<std::string> turned = {"Flashlight"}, carried = {"lantern"};
    CHECK(held::HowHeld("lantern", turned, carried) == held::Hold::Carried);
    CHECK(held::HowHeld("Flashlight", turned, carried) == held::Hold::Turned);
    CHECK(held::HowHeld("Flashlight", turned, {"Flashlight"}) == held::Hold::Turned);
    CHECK(held::HowHeld("hands", turned, carried) == held::Hold::Left);
    frame::CameraPose clean;
    clean.yaw = 0.4;
    clean.pitch = -0.2;
    clean.pos[0] = 3;
    clean.pos[1] = 1.6;
    clean.pos[2] = -2;
    double forward[3];
    frame::Forward(clean.yaw - 15 * frame::kDeg, clean.pitch - 10 * frame::kDeg, forward);
    const frame::Rot3 c = frame::Compose(clean.yaw, clean.pitch, clean.roll);
    float model[16] = {};
    for (int row = 0; row < 3; ++row) {
        for (int col = 0; col < 3; ++col) model[row * 4 + col] = static_cast<float>(c.m[row * 3 + col]);
        model[row * 4 + 3] = static_cast<float>(clean.pos[row] + forward[row] * 0.3);
    }
    model[15] = 1;
    frame::CameraPose drawn = clean;
    drawn.yaw = clean.yaw + 20 * frame::kDeg;
    drawn.pitch = clean.pitch + 8 * frame::kDeg;
    float out[16];
    held::Carry(model, held::kNoTurn, clean.pos, drawn.pos, out);
    for (int i = 0; i < 16; ++i) CHECK(out[i] == model[i]);
    const double at[3] = {out[3], out[7], out[11]};
    const double behind[3] = {clean.pos[0] + forward[0] * 50, clean.pos[1] + forward[1] * 50, clean.pos[2] + forward[2] * 50};
    double hx = 0, hy = 0, wx = 0, wy = 0, cx = 0, cy = 0;
    for (const double aspect : {16.0 / 9.0, 21.0 / 9.0, 32.0 / 9.0}) {
        CHECK(frame::Project(drawn, at, 1.0, aspect, hx, hy) && frame::Project(drawn, behind, 1.0, aspect, wx, wy));
        CHECK(Near(hx, wx, 1e-5) && Near(hy, wy, 1e-5));
        CHECK(frame::Project(clean, at, 1.0, aspect, cx, cy));
        CHECK(std::abs(hx - cx) > 0.1);
    }
    float led[16];
    held::Carry(model, held::Turn(clean, drawn, 1.5), clean.pos, drawn.pos, led);
    const double ledAt[3] = {led[3], led[7], led[11]};
    CHECK(frame::Project(drawn, ledAt, 1.0, 16.0 / 9.0, hx, hy) && frame::Project(drawn, behind, 1.0, 16.0 / 9.0, wx, wy));
    CHECK(std::abs(hx - wx) > 0.1);
    drawn.pos[0] += 0.1;
    drawn.pos[2] -= 0.05;
    held::Carry(model, held::kNoTurn, clean.pos, drawn.pos, out);
    for (int row = 0; row < 3; ++row) {
        CHECK(Near(out[row * 4 + 3], model[row * 4 + 3] + (drawn.pos[row] - clean.pos[row]), 1e-5));
        for (int col = 0; col < 3; ++col) CHECK(out[row * 4 + col] == model[row * 4 + col]);
    }
}

// What discovery reads from each build of the game whose values were checked
// by hand against the code (and, for the global object, the player's camera and
// the physics chain, against amnesia-the-dark-descent-headtracking's NOTES and
// src/game_offsets.h). Identified by the PE header's time stamp and image size.
struct InstalledBuild {
    const char* game;
    std::uint32_t timeDateStamp, sizeOfImage;
    std::uintptr_t render, base;
    std::uint32_t inputVtable;
    std::uintptr_t drawHud, drawGfx, drawnFrom;
    std::uintptr_t setMatrix, handsVtable;
};

std::vector<InstalledBuild> InstalledBuilds() {
    return {
        {"Amnesia: The Dark Descent, Steam (Amnesia.exe)", 0x65410BA4, 0x007D4000, 0x005815D0, 0x00B41A34, 0x00A3D344, 0x00513EA0, 0x00555A70, 0x00513FAC,
         0x00576110, 0x00A47E44},
        {"Amnesia: The Dark Descent, without Steam (Amnesia_NoSteam.exe)", 0x65411327, 0x007CF000, 0x0057DE50, 0x00B3C604, 0x00A39C0C,
         0x00510160, 0x00551BB0, 0x0051026C, 0x005724D0, 0x00A446F4},
    };
}

// The decoder reads through code::Bytes, which with no copy offset is the
// address itself; the buffer is padded with nops past what a shape reads.
std::uint8_t g_code[64];

std::uintptr_t Put(std::initializer_list<std::uint8_t> bytes) {
    std::fill(std::begin(g_code), std::end(g_code), std::uint8_t{0x90});
    std::copy(bytes.begin(), bytes.end(), g_code);
    code::SetCopyOffset(0);
    return reinterpret_cast<std::uintptr_t>(g_code);
}

code::Insn DecodeBytes(std::initializer_list<std::uint8_t> bytes) { return code::Decode(Put(bytes)).value(); }

// The shapes read immediates and displacements at the widths the old decoder
// gave them: a word store's immediate zero-extended (imm_raw, which the shapes
// read for mov r/m, imm), an imm32 or an address
// at or past 0x80000000 as its 32 bits, a jcc's condition from either form.
void TheShapesReadImmediatesAtTheirWidths() {
    namespace shape = found::shape;
    // mov word [ecx + 8], 0x8000 and mov dword [ecx + 8], 0xBF800000 (-1.0f).
    CHECK(DecodeBytes({0x66, 0xC7, 0x41, 0x08, 0x00, 0x80}).imm_raw == 0x8000u);
    CHECK(DecodeBytes({0xC7, 0x41, 0x08, 0x00, 0x00, 0x80, 0xBF}).imm_raw == 0xBF800000u);
    // jne rel32 and je rel8.
    CHECK(shape::Condition(DecodeBytes({0x0F, 0x85, 0x00, 0x00, 0x00, 0x00})) == 5);
    CHECK(shape::Condition(DecodeBytes({0x74, 0x00})) == 4);
    // mov eax, [0x90400000] (A1 moffs) and mov ecx, [0x90400000].
    int reg = -1;
    CHECK(shape::LoadAbs(DecodeBytes({0xA1, 0x00, 0x00, 0x40, 0x90}), reg) == std::uintptr_t{0x90400000u} && reg == code::kEax);
    CHECK(shape::LoadAbs(DecodeBytes({0x8B, 0x0D, 0x00, 0x00, 0x40, 0x90}), reg) == std::uintptr_t{0x90400000u} && reg == code::kEcx);
    // cmp byte [ecx + 0x10], 0 is the test; cmp byte [ecx + 0x10], 0x80 is not.
    CHECK(shape::CmpByteZero(DecodeBytes({0x80, 0x79, 0x10, 0x00})));
    CHECK(!shape::CmpByteZero(DecodeBytes({0x80, 0x79, 0x10, 0x80})));
    // SetMatrix's opening: mov esi, [esp + 8]; lea edi, [ecx + 0x80]; mov ecx,
    // 16; rep movsd; jmp.
    const std::uintptr_t setMatrix = Put({0x8B, 0x74, 0x24, 0x08, 0x8D, 0xB9, 0x80, 0x00, 0x00, 0x00, 0xB9, 0x10, 0x00, 0x00, 0x00, 0xF3,
                                          0xA5, 0xE9, 0x00, 0x00, 0x00, 0x00, 0xC3});
    CHECK(shape::SetMatrixLocal(setMatrix) == std::optional<std::int32_t>{0x80});
}

void InstalledGame(const std::string& path) {
    std::printf("installed game %s\n", path.c_str());
    const std::uintptr_t base = lionhead_tools::MapImage(path.c_str());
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
    CHECK(c.render == b->render);
    CHECK(c.base == b->base && c.player == 0xBC && c.playerCamera == 0x50);
    const found::CameraLayout& k = c.camera;
    CHECK(k.position == 0 && k.pitch == 0x28 && k.yaw == 0x2C && k.roll == 0x30);
    CHECK(k.fov == 0xC && k.aspect == 0x10 && k.nearClip == 0x18 && k.rotateMode == 0x44);
    CHECK((k.dirty == std::vector<std::int32_t>{0x851, 0x854, 0x853}));
    CHECK(f.scripts.count("GetPlayerHealth") && f.scripts.at("GetPlayerHealth").returns == 'f');
    CHECK(f.scripts.at("GetPlayerHealth").popsNothing);
    CHECK(c.active.offset == 0x58);
    CHECK(c.input.vtable == b->inputVtable && c.input.state == 0x3C && c.input.game == 1);
    if (!f.physics.value) std::printf("   no physics: %s\n", f.physics.why.c_str());
    CHECK(f.physics.value && (f.physics.value->chain == std::vector<std::int32_t>{0x94, 0x60, 0x60}) && f.physics.value->worldVtable && f.physics.value->castRaySlot == 0x84 &&
          f.physics.value->bodyIsCharacter == 0x357 && f.physics.value->bodyCollides == 0x3AC);
    if (!f.crosshair.value) std::printf("   no crosshair: %s\n", f.crosshair.why.c_str());
    CHECK(f.crosshair.value && f.crosshair.value->drawHud == b->drawHud && f.crosshair.value->drawGfx == b->drawGfx &&
          f.crosshair.value->drawnFrom == b->drawnFrom && f.crosshair.value->hudSet == 0x20 && f.crosshair.value->virtualSize == 0x30);
    // The hands, their arms' mesh entity and their current hand object, and the
    // hand object's name, at +8 in VS2008's string layout.
    if (!f.hands.value) std::printf("   no hands: %s\n", f.hands.why.c_str());
    CHECK(f.hands.value && (f.hands.value->chain == std::vector<std::int32_t>{0xBC, 0x280}) && f.hands.value->held == std::vector<std::int32_t>{0x5C} &&
          f.hands.value->name == 8 && f.hands.value->text.text == 0 && f.hands.value->text.size == 0x10 && f.hands.value->text.capacity == 0x14 &&
          f.hands.value->entity == 0x44 && f.hands.value->entityOfHands && f.hands.value->setMatrix == b->setMatrix &&
          f.hands.value->localMatrix == 0x2C && f.hands.value->vtable == b->handsVtable);
}

// Each path in the ;-separated `list`, through `check`; one that throws is a failure.
template <class F>
void EachPath(const char* list, const F& check) {
    const std::string all = list;
    for (std::size_t start = 0; start <= all.size();) {
        const std::size_t end = all.find(';', start);
        const std::string one = all.substr(start, end == std::string::npos ? std::string::npos : end - start);
        if (!one.empty()) {
            try {
                check(one);
            } catch (const std::exception& e) {
                ++uht::test::g_failures;
                std::printf("FAIL %s threw: %s\n", one.c_str(), e.what());
            }
        }
        if (end == std::string::npos) break;
        start = end + 1;
    }
}

}  // namespace

int main() {
    uht::test::Run("AHeadTurnedRightPutsTheAimLeftOfCentre", [] { AHeadTurnedRightPutsTheAimLeftOfCentre(); });
    uht::test::Run("AHeldModelLeadsTheHeadAboutTheEye", [] { AHeldModelLeadsTheHeadAboutTheEye(); });
    uht::test::Run("ACarriedModelSlidesWithTheWorld", [] { ACarriedModelSlidesWithTheWorld(); });
    uht::test::Run("TheShapesReadImmediatesAtTheirWidths", [] { TheShapesReadImmediatesAtTheirWidths(); });
    const char* exes = std::getenv("HPL_GAME_EXES");
    if (!exes || !*exes) std::printf("No exe named in HPL_GAME_EXES: the installed-game check did not run.\n");
    else EachPath(exes, InstalledGame);
    return uht::test::Tally();
}
