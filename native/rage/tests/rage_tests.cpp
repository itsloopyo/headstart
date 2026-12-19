// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>

#include "camera_matrix.h"
#include "camera_setter.h"
#include "check.h"
#include "drawn_frame.h"
#include "first_person_eye.h"
#include "head_turn.h"
#include "native_gates.h"
#include "natives.h"
#include "online_guard.h"
#include "rage_profile.h"
#include "reticle.h"
#include "screen_aim.h"
#include "view_hook.h"

using namespace uht::rage;

namespace {

std::string ReadFile(const char* path) {
    std::ifstream f(path, std::ios::binary);
    std::stringstream s;
    s << f.rdbuf();
    return s.str();
}

const char* kMinimal = R"(schema = 1
[game]
name = "Test"
exe = "Test.exe"
engine = "rage"
[natives]
NET = "0x10FAB35428CCC9D7"
[online]
while_true = "NET"
[collision]
enabled = false
)";

void ShippedProfilesParse() {
    const profile::Profile p = profile::Parse(ReadFile(UHT_PROFILES_DIR "/RDR2.toml"), "RDR2.toml");
    CHECK(p.exes.size() == 1 && p.exes[0] == "RDR2.exe");
    CHECK(p.natives.at("NETWORK_IS_GAME_IN_PROGRESS") == 0x10FAB35428CCC9D7ull);
    CHECK(p.online.size() == 2);
    CHECK(p.gates.size() == 4);
    CHECK(p.ads && p.ads->aiming == std::vector<std::string>{"IS_AIM_CAM_ACTIVE"});
    CHECK(p.collision.enabled && p.lineProbe && p.lineProbe->start == "START_EXPENSIVE_SYNCHRONOUS_SHAPE_TEST_LOS_PROBE" &&
          p.lineProbe->flags == 17 && p.lineProbe->options == 4);
    CHECK(p.firstPerson && p.firstPerson->force == "_FORCE_FIRST_PERSON_CAM_THIS_FRAME" && p.firstPerson->key.empty() &&
          !p.firstPerson->startOn);
    CHECK((p.firstPerson->active == std::vector<std::string>{"_IS_IN_FULL_FIRST_PERSON_MODE", "IS_GAMEPLAY_CAM_RENDERING"}));
    CHECK(p.firstPerson->backCm == 8.0);
    CHECK(p.scriptTick == "WAIT");
    CHECK(p.headLook && p.headLook->look == "TASK_LOOK_AT_COORD" && p.headLook->clear == "TASK_CLEAR_LOOK_AT" &&
          p.headLook->player == "PLAYER_PED_ID" && p.headLook->flags == 2048 && p.headLook->priority == 3);
    CHECK(p.reticle && std::fabs(p.reticle->distanceCm - 10000.0) < 1e-9);
}

void FirstPersonSections() {
    const std::string tick = "[script]\ntick = \"NET\"\n";
    const profile::Profile on = profile::Parse(std::string(kMinimal) + "[first_person]\nforce = \"NET\"\nstart_on = true\n" +
                                               "[hotkeys]\nfirst_person = \"Delete\"\n" + tick, "first person");
    CHECK(on.firstPerson && on.firstPerson->force == "NET" && on.firstPerson->startOn && on.firstPerson->key == "Delete");
    CHECK(on.scriptTick == "NET");
    CHECK(!profile::Parse(kMinimal, "minimal").firstPerson);
    CHECK(uht::test::Throws([&] { profile::Parse(std::string(kMinimal) + "[first_person]\nforce = \"NET\"\n", "no tick"); }));
    CHECK(uht::test::Throws([&] { profile::Parse(std::string(kMinimal) + "[first_person]\n" + tick, "no force"); }));
    CHECK(uht::test::Throws([&] { profile::Parse(std::string(kMinimal) + "[first_person]\nforce = \"NOPE\"\n" + tick, "unnamed force"); }));
    CHECK(uht::test::Throws([&] { profile::Parse(std::string(kMinimal) + "[hotkeys]\nfirst_person = \"Delete\"\n", "key alone"); }));
    CHECK(uht::test::Throws([&] { profile::Parse(std::string(kMinimal) + "[script]\n", "empty script"); }));
    CHECK(uht::test::Throws([&] { profile::Parse(std::string(kMinimal) + tick, "tick with nothing to run"); }));
    CHECK(uht::test::Throws([&] { profile::Parse(std::string(kMinimal) + "[script]\ntick = \"NOPE\"\n[first_person]\nforce = \"NET\"\n", "unnamed tick"); }));
    CHECK(uht::test::Throws([&] {
        profile::Parse(std::string(kMinimal) + "[first_person]\nforce = \"NET\"\n[hotkeys]\nfirst_person = \"Nokey\"\n" + tick, "bad key");
    }));
    const profile::Profile off = profile::Parse(std::string(kMinimal) + "[first_person]\nforce = \"NET\"\n" + tick, "start_on left out");
    CHECK(off.firstPerson && !off.firstPerson->startOn && off.firstPerson->key.empty());
    CHECK(off.firstPerson->active.empty() && off.firstPerson->backCm == 0.0);
    const std::string section = std::string(kMinimal) + tick + "[first_person]\nforce = \"NET\"\n";
    const profile::Profile back = profile::Parse(section + "active = \"NET\"\nback_cm = 8\n", "step back");
    CHECK(back.firstPerson->active == std::vector<std::string>{"NET"} && back.firstPerson->backCm == 8.0);
    for (const char* bad : {"active = \"NET\"\n", "back_cm = 8\n", "active = \"NET\"\nback_cm = 0\n",
                            "active = \"NET\"\nback_cm = 31\n", "active = []\nback_cm = 8\n", "active = \"NOPE\"\nback_cm = 8\n"})
        CHECK(uht::test::Throws([&] { profile::Parse(section + bad, "bad step back"); }));
}

// A wall `g_wallCm` along any lean asked for, or none.
float g_wallCm = 0;
cameraunlock::camera::LeanObstruction Wall(void*, const cameraunlock::math::Vec3&, const cameraunlock::math::Vec3&, float length) {
    return {true, g_wallCm > 0 && g_wallCm < length, g_wallCm};
}

void TheEyeStepsBackAlongTheLook() {
    g_wallCm = 0;
    StepBack step(10, {&Wall, nullptr});
    SharedView v{{100, 200, 300}, {0, 90, 0}};
    step.Apply(v, true, true, true, 1000);
    CHECK(uht::test::Near(v.location.x, 100, 1e-4) && uht::test::Near(v.location.y, 190, 1e-4) && uht::test::Near(v.location.z, 300, 1e-4));
    // Looking 30 degrees down: the eye comes back and up.
    SharedView down{{0, 0, 0}, {-30, 0, 0}};
    step.Apply(down, true, true, true, 1010);
    CHECK(uht::test::Near(down.location.x, -8.660254, 1e-4) && uht::test::Near(down.location.z, 5, 1e-4));
    CHECK(down.rotation.pitch == -30);
    // A wall 4 cm behind the eye stops it there, unless the player turned collision off.
    g_wallCm = 4;
    SharedView walled{{0, 0, 0}, {0, 0, 0}};
    step.Apply(walled, true, false, true, 1020);
    CHECK(uht::test::Near(walled.location.x, -4, 1e-4));
    SharedView through{{0, 0, 0}, {0, 0, 0}};
    step.Apply(through, true, false, false, 1030);
    CHECK(uht::test::Near(through.location.x, -10, 1e-4));
    g_wallCm = 0;
}

void TheStepBackEases() {
    StepBack step(10, {});
    const auto back = [&](bool on, bool cut, double ms) {
        SharedView v{};
        step.Apply(v, on, cut, true, ms);
        return -v.location.x;
    };
    CHECK(back(true, false, 1000) == 0.0);
    CHECK(uht::test::Near(back(true, false, 1125), 5, 1e-4));
    CHECK(uht::test::Near(back(true, false, 1300), 10, 1e-4));
    CHECK(uht::test::Near(back(false, false, 1425), 5, 1e-4));
    // A cut takes or gives the whole step at once.
    CHECK(back(false, true, 1430) == 0.0);
    CHECK(uht::test::Near(back(true, true, 1440), 10, 1e-4));
}

void HeadSection() {
    const std::string tick = "[script]\ntick = \"NET\"\n";
    const std::string head = "[head]\nplayer = \"NET\"\nlook = \"NET\"\nclear = \"NET\"\nflags = 2048\npriority = 3\n";
    const profile::Profile on = profile::Parse(std::string(kMinimal) + head + tick, "head");
    CHECK(on.headLook && on.headLook->look == "NET" && on.headLook->flags == 2048 && on.headLook->priority == 3);
    CHECK(!profile::Parse(kMinimal, "minimal").headLook);
    CHECK(uht::test::Throws([&] { profile::Parse(std::string(kMinimal) + head, "head with no tick"); }));
    std::string noClear = head;
    noClear.replace(noClear.find("clear = \"NET\"\n"), 14, "");
    CHECK(uht::test::Throws([&] { profile::Parse(std::string(kMinimal) + noClear + tick, "head with no clear"); }));
    std::string noFlags = head;
    noFlags.replace(noFlags.find("flags = 2048\n"), 13, "");
    CHECK(uht::test::Throws([&] { profile::Parse(std::string(kMinimal) + noFlags + tick, "head with no flags"); }));
    std::string noPriority = head;
    noPriority.replace(noPriority.find("priority = 3\n"), 13, "");
    CHECK(uht::test::Throws([&] { profile::Parse(std::string(kMinimal) + noPriority + tick, "head with no priority"); }));
    std::string noPlayer = head;
    noPlayer.replace(noPlayer.find("player = \"NET\"\n"), 15, "");
    CHECK(uht::test::Throws([&] { profile::Parse(std::string(kMinimal) + noPlayer + tick, "head with no player"); }));
    std::string unnamed = head;
    unnamed.replace(unnamed.find("look = \"NET\""), 12, "look = \"NOPE\"");
    CHECK(uht::test::Throws([&] { profile::Parse(std::string(kMinimal) + unnamed + tick, "head unnamed native"); }));
}

void ProfileRefusals() {
    CHECK(profile::Parse(kMinimal, "minimal").online == std::vector<std::string>{"NET"});
    std::string noOnline = kMinimal;
    noOnline.resize(noOnline.find("[online]"));
    CHECK(uht::test::Throws([&] { profile::Parse(noOnline, "no online"); }));
    std::string unnamed = kMinimal;
    unnamed.replace(unnamed.find("while_true = \"NET\""), 18, "while_true = \"NOPE\"");
    CHECK(uht::test::Throws([&] { profile::Parse(unnamed, "unnamed native"); }));
    std::string badHash = kMinimal;
    badHash.replace(badHash.find("0x10FAB35428CCC9D7"), 18, "10FAB35428CCC9D7xx");
    CHECK(uht::test::Throws([&] { profile::Parse(badHash, "bad hash"); }));
    // A hash is up to 16 hex digits and nothing else, and the refusal names the native.
    for (const char* bad : {"0x-0FAB35428CCC9D7", "0x10FAB35428CCC9D7A", "0xzz"}) {
        std::string hash = kMinimal;
        hash.replace(hash.find("0x10FAB35428CCC9D7"), 18, bad);
        std::string said = "(parsed)";
        try {
            profile::Parse(hash, "hash");
        } catch (const std::exception& e) {
            said = e.what();
        }
        CHECK(said.find("[natives] NET") != std::string::npos);
    }
    CHECK(uht::test::Throws([&] { profile::Parse(std::string(kMinimal) + "[view]\nspeling = 1\n", "unknown key"); }));
    // The render viewport's offsets are read from the game's code, so a profile gives none.
    CHECK(uht::test::Throws([&] { profile::Parse(std::string(kMinimal) + "[viewport]\ncamera = 0xc0\n", "viewport"); }));
    std::string noProbe = kMinimal;
    noProbe.replace(noProbe.find("enabled = false"), 15, "radius_cm = 15");
    CHECK(uht::test::Throws([&] { profile::Parse(noProbe, "collision with no probe"); }));
    std::string halfProbe = kMinimal;
    halfProbe.replace(halfProbe.find("enabled = false"), 15, "player = \"NET\"");
    CHECK(uht::test::Throws([&] { profile::Parse(halfProbe, "collision with half a probe"); }));
    CHECK(uht::test::Throws([&] { profile::Parse(std::string(kMinimal) + "[zoom]\nbase = \"NET\"\n", "zoom base"); }));
    CHECK(!profile::Parse(std::string(kMinimal) + "[zoom]\nenabled = false\n", "zoom off").zoom.enabled);
}

// Registration code as the loaded image holds it: lea rdx,[rip+d]; mov rcx,imm64; call rel32.
void NativeShapeIsFound() {
    std::vector<std::uint8_t> image(0x4000, 0xCC);
    const std::uint64_t hashes[3] = {0x1111, 0x2222, 0x3333};
    for (int k = 0; k < 3; ++k) {
        const std::size_t at = 0x100 + k * 0x20;
        std::uint8_t* p = image.data() + at;
        const std::int32_t toHandler = static_cast<std::int32_t>(0x2000 + k * 0x10 - (at + 7));
        const std::int32_t toRegister = static_cast<std::int32_t>(0x3000 - (at + 7 + 15));
        p[0] = 0x48, p[1] = 0x8D, p[2] = 0x15;
        std::memcpy(p + 3, &toHandler, 4);
        p[7] = 0x48, p[8] = 0xB9;
        std::memcpy(p + 9, &hashes[k], 8);
        p[17] = 0xE8;
        std::memcpy(p + 18, &toRegister, 4);
    }
    // The last one in a registration function: add rsp,20h; pop rbx; jmp rel32.
    {
        const std::size_t at = 0x200;
        std::uint8_t* p = image.data() + at;
        const std::uint64_t hash = 0x4444;
        const std::int32_t toHandler = static_cast<std::int32_t>(0x2100 - (at + 7));
        const std::int32_t toRegister = static_cast<std::int32_t>(0x3000 - (at + 7 + 10 + 5 + 5));
        p[0] = 0x48, p[1] = 0x8D, p[2] = 0x15;
        std::memcpy(p + 3, &toHandler, 4);
        p[7] = 0x48, p[8] = 0xB9;
        std::memcpy(p + 9, &hash, 8);
        p[17] = 0x48, p[18] = 0x83, p[19] = 0xC4, p[20] = 0x20, p[21] = 0x5B, p[22] = 0xE9;
        std::memcpy(p + 23, &toRegister, 4);
    }
    const auto base = reinterpret_cast<std::uintptr_t>(image.data());
    std::string why;
    const auto table = FindNatives(base, image.size(), 4, why);
    CHECK(table.has_value());
    if (!table) return;
    CHECK(table->registrar == base + 0x3000);
    CHECK(table->handlers.size() == 4);
    CHECK(table->handlers.at(0x2222) == base + 0x2010);
    CHECK(table->handlers.count(0x4444) && table->handlers.at(0x4444) == base + 0x2100);
    CHECK(!FindNatives(base, image.size(), 5, why).has_value() && !why.empty());
}

// An epilogue's pops running to the last byte of a readable range, with the
// next page unreadable.
void NativeShapeStopsAtTheRangesEnd() {
    constexpr std::size_t kPage = 0x1000;
    auto* pages = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, 2 * kPage, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    CHECK(pages != nullptr);
    if (!pages) return;
    std::memset(pages, 0xCC, kPage);
    std::uint8_t* p = pages + kPage - 0x40;
    p[0] = 0x48, p[1] = 0x8D, p[2] = 0x15;
    p[7] = 0x48, p[8] = 0xB9;
    p[17] = 0x48, p[18] = 0x83, p[19] = 0xC4, p[20] = 0x20;
    std::memset(p + 21, 0x5B, 0x40 - 21);
    DWORD old = 0;
    CHECK(VirtualProtect(pages + kPage, kPage, PAGE_NOACCESS, &old) != 0);
    std::string why;
    CHECK(!FindNatives(reinterpret_cast<std::uintptr_t>(pages), 2 * kPage, 1, why).has_value());
    VirtualFree(pages, 0, MEM_RELEASE);
}

// A camera read from RDR2 in story mode: rows right, up, back, position.
const float kLive[16] = {-0.2320f, -0.9727f, 0.0f, 0.0f, 0.1077f, -0.0257f, 0.9939f, 0.0f,
                         -0.9667f, 0.2306f, 0.1107f, 0.0f, 2719.4197f, 1486.5105f, 110.4270f, 1.0f};

bool Near(float a, float b) { return std::fabs(a - b) < 2e-3f; }

void TurnBetweenCameras() {
    float a[16], b[16];
    std::memcpy(a, kLive, sizeof(a));
    SharedView v = FromMatrix(kLive);
    ToMatrix(v, a);
    std::memcpy(b, a, sizeof(b));
    CHECK(std::fabs(TurnDeg(a, b)) < 0.05);
    v.rotation.yaw += 10.0;
    ToMatrix(v, b);
    const double pitch = v.rotation.pitch * 3.14159265358979323846 / 180.0;
    const double expected = std::acos(std::sin(pitch) * std::sin(pitch) + std::cos(pitch) * std::cos(pitch) * std::cos(10.0 * 3.14159265358979323846 / 180.0)) * 180.0 / 3.14159265358979323846;
    CHECK(std::fabs(TurnDeg(a, b) - expected) < 0.01);
    v.rotation.yaw -= 10.0;
    v.rotation.pitch += 20.0;
    ToMatrix(v, b);
    CHECK(std::fabs(TurnDeg(a, b) - 20.0) < 0.01);
}

void CameraMatrixRoundTrip() {
    const SharedView v = FromMatrix(kLive);
    CHECK(std::fabs(v.location.x - 271941.97) < 1.0 && std::fabs(v.location.y + 148651.05) < 1.0);
    CHECK(std::fabs(v.rotation.pitch + 6.36) < 0.05);  // the forward axis points 0.1107 down
    float m[16];
    std::memcpy(m, kLive, sizeof(m));
    m[0] = m[1] = m[2] = m[12] = 0;
    ToMatrix(v, m);
    bool same = true;
    for (int i = 0; i < 16; ++i) same = same && Near(m[i], kLive[i]);
    CHECK(same);
    // A head turned right carries the view toward its right axis.
    SharedView turned = v;
    turned.rotation.yaw += 20;
    ToMatrix(turned, m);
    const float forwardOnRight = -(m[8] * kLive[0] + m[9] * kLive[1] + m[10] * kLive[2]);
    CHECK(std::fabs(forwardOnRight - std::sin(20 * 3.14159265f / 180)) < 0.01f);
}

void Put(std::vector<std::uint8_t>& image, std::size_t at, std::initializer_list<std::uint8_t> bytes) {
    std::copy(bytes.begin(), bytes.end(), image.begin() + static_cast<std::ptrdiff_t>(at));
}

void Call(std::vector<std::uint8_t>& image, std::size_t at, std::size_t to) {
    image[at] = 0xE8;
    const auto rel = static_cast<std::int32_t>(to - (at + 5));
    std::memcpy(image.data() + at + 1, &rel, 4);
}

// Bytes laid down one after another, as a function's code.
struct Code {
    std::vector<std::uint8_t>& image;
    std::size_t at;
    Code& operator()(std::initializer_list<std::uint8_t> bytes) {
        Put(image, at, bytes);
        at += bytes.size();
        return *this;
    }
    Code& U32(std::uint32_t v) {
        std::memcpy(image.data() + at, &v, 4);
        at += 4;
        return *this;
    }
    // jmp (E9) or call (E8) to `to`.
    Code& Branch(std::uint8_t op, std::size_t to) {
        Call(image, at, to);
        image[at] = op;
        at += 5;
        return *this;
    }
};

// movups xmm2/xmm3/xmm5/xmm6, [arg + row * 16], arg r8 or rdx.
void LoadRows(Code& c, bool r8) {
    const std::uint8_t modrm[4] = {0x10, 0x58, 0x68, 0x70};
    for (int row = 0; row < 4; ++row) {
        if (r8) c({0x41});
        const auto m = static_cast<std::uint8_t>(modrm[row] | (r8 ? 0 : 2));
        if (row == 0) c({0x0F, 0x10, m});
        else c({0x0F, 0x10, m, static_cast<std::uint8_t>(row * 16)});
    }
}

// movups [rcx + offset + row * 16], xmm2/xmm3/xmm5/xmm6.
void StoreRows(Code& c, std::uint32_t offset) {
    const std::uint8_t modrm[4] = {0x91, 0x99, 0xA9, 0xB1};
    for (std::uint32_t row = 0; row < 4; ++row) c({0x0F, 0x11, modrm[row]}).U32(offset + row * 16);
}

// movss [base + o], [base + o + 0x14] (from xmm10), [base + o + 0x28], [base + o + 0x38];
// mov dword [base + o + 0x2c], -1.0. `rex` 0 for rbx, 1 for r11 (REX.B).
void Perspective(Code& c, std::uint32_t o, std::uint8_t rex) {
    const auto movss = [&](std::uint8_t r, std::uint8_t modrm, std::uint32_t d) {
        const auto x = static_cast<std::uint8_t>(0x40 | r | rex);
        if (x != 0x40) c({0xF3, x, 0x0F, 0x11, modrm}).U32(d);
        else c({0xF3, 0x0F, 0x11, modrm}).U32(d);
    };
    movss(0, 0x83, o);
    movss(4, 0x93, o + 0x14);
    movss(0, 0x83, o + 0x28);
    if (rex) c({static_cast<std::uint8_t>(0x40 | rex)});
    c({0xC7, 0x83}).U32(o + 0x2c).U32(0xBF800000u);
    movss(0, 0x8B, o + 0x38);
}

// A viewport's setter pair in RDR2's shape. 0x100 loads the previous camera
// through r8, clears w on its first row (shufps xmm2, xmm0, 0x84), stores it at
// 0x1c0, stores four rows it made itself (xorps) at 0x140 and jumps to 0x400,
// which loads the camera through rdx, stores it at 0xc0, calls the rebuild at
// 0x800 and returns. The rebuild loads four rows through rcx at each of
// `rebuildReads` (disp8 below 0x80), then xor ecx, ecx, then four rows at each
// of `afterRcx`. 0xc00 builds perspectives at +0x80 through rbx and +0x180
// through r11, and calls the rebuild. `clobber` overwrites the previous
// camera's first row (xorps xmm2, xmm2; nop) where the shufps was; `twoPairs`
// puts a second pair at 0x1000 and 0x1400.
struct SetterImage {
    std::vector<std::uint8_t> image = std::vector<std::uint8_t>(0x2000, 0xCC);
    std::uintptr_t base = reinterpret_cast<std::uintptr_t>(image.data());
    std::vector<FunctionRange> functions;
    std::size_t jump = 0;

    void Pair(std::size_t previous, std::size_t current, bool clobber) {
        Code c{image, previous};
        LoadRows(c, true);
        if (clobber) c({0x0F, 0x57, 0xD2, 0x90});
        else c({0x0F, 0xC6, 0xD0, 0x84});
        StoreRows(c, 0x1c0);
        c({0x0F, 0x57, 0xD2, 0x0F, 0x57, 0xDB, 0x0F, 0x57, 0xED, 0x0F, 0x57, 0xF6});
        StoreRows(c, 0x140);
        jump = c.at;
        c.Branch(0xE9, current);
        functions.push_back({base + previous, base + c.at});
        c.at = current;
        LoadRows(c, false);
        StoreRows(c, 0xc0);
        c.Branch(0xE8, 0x800)({0xC3});
        functions.push_back({base + current, base + c.at});
    }

    explicit SetterImage(const std::vector<std::uint32_t>& rebuildReads = {0x40, 0x80},
                         const std::vector<std::uint32_t>& afterRcx = {}, bool clobber = false, bool twoPairs = false) {
        if (twoPairs) Pair(0x1000, 0x1400, false);
        Pair(0x100, 0x400, clobber);
        Code c{image, 0x800};
        const auto load = [&](std::uint32_t d) {
            if (d < 0x80) c({0x0F, 0x10, 0x41, static_cast<std::uint8_t>(d)});
            else c({0x0F, 0x10, 0x81}).U32(d);
        };
        for (std::uint32_t o : rebuildReads)
            for (std::uint32_t row = 0; row < 4; ++row) load(o + row * 16);
        c({0x33, 0xC9});
        for (std::uint32_t o : afterRcx)
            for (std::uint32_t row = 0; row < 4; ++row) load(o + row * 16);
        c({0xC3});
        functions.push_back({base + 0x800, base + c.at});
        c.at = 0xc00;
        c({0x48, 0x8B, 0xD9});
        Perspective(c, 0x80, 0);
        Perspective(c, 0x180, 1);
        c.Branch(0xE8, 0x800)({0xC3});
        functions.push_back({base + 0xc00, base + c.at});
        std::sort(functions.begin(), functions.end(), [](const FunctionRange& a, const FunctionRange& b) { return a.begin < b.begin; });
    }
};

void CameraSetterIsFound() {
    SetterImage s;
    std::string why;
    const auto found = FindCameraSetter(s.base, s.image.size(), s.functions, why);
    CHECK(found.has_value());
    if (!found) {
        std::printf("FindCameraSetter: %s\n", why.c_str());
        return;
    }
    CHECK(found->withPrevious == s.base + 0x100 && found->current == s.base + 0x400);
    CHECK(found->camera == 0xc0 && found->previousCamera == 0x1c0);
    const auto projection = FindProjection(s.base, s.image.size(), s.functions, *found, why);
    CHECK(projection == std::optional<std::uint32_t>(0x80));
    if (!projection) std::printf("FindProjection: %s\n", why.c_str());

    // A rebuild that reads both perspectives (the one through r11 included), or
    // neither, gives no projection; rows read once rcx has changed do not count.
    for (const auto& [reads, afterRcx, expected] :
         {std::tuple{std::vector<std::uint32_t>{0x40, 0x80, 0x180}, std::vector<std::uint32_t>{}, false},
          std::tuple{std::vector<std::uint32_t>{0x40}, std::vector<std::uint32_t>{}, false},
          std::tuple{std::vector<std::uint32_t>{0x40, 0x80}, std::vector<std::uint32_t>{0x180}, true}}) {
        SetterImage t(reads, afterRcx);
        const auto setter = FindCameraSetter(t.base, t.image.size(), t.functions, why);
        CHECK(setter.has_value());
        if (!setter) continue;
        const auto p = FindProjection(t.base, t.image.size(), t.functions, *setter, why);
        CHECK(expected ? p == std::optional<std::uint32_t>(0x80) : !p.has_value() && !why.empty());
    }
    SetterImage clobbered({0x40, 0x80}, {}, true);
    CHECK(!FindCameraSetter(clobbered.base, clobbered.image.size(), clobbered.functions, why).has_value() && !why.empty());
    SetterImage twoPairs({0x40, 0x80}, {}, false, true);
    CHECK(!FindCameraSetter(twoPairs.base, twoPairs.image.size(), twoPairs.functions, why).has_value() && !why.empty());
    s.image[s.jump] = 0xCC;
    CHECK(!FindCameraSetter(s.base, s.image.size(), s.functions, why).has_value() && !why.empty());
}

// A reticle function in the shape reticle::Find matches: a getter pair, 0.5
// into a point, the UI's size through its vtable, the offset stored through
// r12. The filler between them, the point's offset and the vtable slot are this
// test's own.
void ReticleIsFound() {
    std::vector<std::uint8_t> image(0x2000, 0xCC);
    const auto base = reinterpret_cast<std::uintptr_t>(image.data());
    Call(image, 0x110, 0x900);
    Put(image, 0x115, {0x48, 0x8B, 0xC8});  // mov rcx, rax
    Call(image, 0x118, 0xA00);
    Put(image, 0x11D, {0xB9, 0x00, 0x00, 0x00, 0x3F,              // mov ecx, 0x3f000000
                       0x90,                                      // nop
                       0x90,                                      // nop
                       0x49, 0x8D, 0x9D, 0xA4, 0x02, 0x00, 0x00,  // lea rbx, [r13 + 0x2a4]
                       0x89, 0x0B,                                // mov [rbx], ecx
                       0x31, 0xD2,                                // xor edx, edx
                       0x89, 0x4B, 0x04});                        // mov [rbx + 4], ecx
    Put(image, 0x300, {0x48, 0x8B, 0x01,    // mov rax, [rcx]
                       0x90,                // nop
                       0xFF, 0x50, 0x48,    // call [rax + 0x48]
                       0x31, 0xD2});        // xor edx, edx
    Put(image, 0x309, {0xB9, 0x00, 0x00, 0x80, 0x7F,                // mov ecx, 0x7f800000
                       0x90,                                        // nop
                       0xF3, 0x41, 0x0F, 0x11, 0x34, 0x24,          // movss [r12], xmm6
                       0xF3, 0x41, 0x0F, 0x11, 0x7C, 0x24, 0x04});  // movss [r12 + 4], xmm7
    // Elsewhere: a function that centres a point and stores no offset.
    Put(image, 0x60D, {0xB9, 0x00, 0x00, 0x00, 0x3F,              // mov ecx, 0x3f000000
                       0x49, 0x8D, 0x9D, 0xA4, 0x02, 0x00, 0x00,  // lea rbx, [r13 + 0x2a4]
                       0x89, 0x0B,                                // mov [rbx], ecx
                       0x89, 0x4B, 0x04});                        // mov [rbx + 4], ecx
    // The same offset stored on a second path through the function: still one function.
    Put(image, 0x340, {0xB9, 0x00, 0x00, 0x80, 0x7F,                // mov ecx, 0x7f800000
                       0xF3, 0x41, 0x0F, 0x11, 0x34, 0x24,          // movss [r12], xmm6
                       0xF3, 0x41, 0x0F, 0x11, 0x7C, 0x24, 0x04});  // movss [r12 + 4], xmm7
    Call(image, 0x800, 0x100);  // the reticle update calls it
    const std::vector<FunctionRange> functions = {{base + 0x100, base + 0x400}, {base + 0x600, base + 0x700},
                                                  {base + 0x800, base + 0x880}, {base + 0x900, base + 0x910},
                                                  {base + 0xA00, base + 0xA10}};
    std::string why;
    const auto found = reticle::Find(base, image.size(), functions, why);
    CHECK(found.has_value());
    if (found)
        CHECK(found->function == base + 0x100 && found->point == 0x2A4 && found->uiOwner == base + 0x900 &&
              found->ui == base + 0xA00 && found->sizeSlot == 0x48);
    // Nothing calls it: a piece of a function, not one to hook.
    image[0x800] = 0xCC;
    CHECK(!reticle::Find(base, image.size(), functions, why).has_value() && why.find("calls") != std::string::npos);
    image[0x800] = 0xE8;
    // A getter is a leaf with no pdata of its own, but not the middle of another function.
    const std::vector<FunctionRange> leaf = {functions[0], functions[1], functions[2], functions[3]};
    CHECK(reticle::Find(base, image.size(), leaf, why).has_value());
    const std::vector<FunctionRange> inside = {functions[0], functions[1], functions[2], functions[3], {base + 0x9F0, base + 0xA10}};
    CHECK(!reticle::Find(base, image.size(), inside, why).has_value() && why.find("inside another function") != std::string::npos);
    // No mov rax, [rcx] before the size call.
    image[0x302] = 0x02;
    CHECK(!reticle::Find(base, image.size(), functions, why).has_value() && why.find("size") != std::string::npos);
    image[0x302] = 0x01;
    // A second function with both shapes: not exactly one.
    Put(image, 0x60D + 17, {0xB9, 0x00, 0x00, 0x80, 0x7F,                // mov ecx, 0x7f800000
                            0xF3, 0x41, 0x0F, 0x11, 0x34, 0x24,          // movss [r12], xmm6
                            0xF3, 0x41, 0x0F, 0x11, 0x7C, 0x24, 0x04});  // movss [r12 + 4], xmm7
    CHECK(!reticle::Find(base, image.size(), functions, why).has_value() && why.rfind("2 functions", 0) == 0);
}

// Rows right, up, back, position for a camera at `eye` looking along +y turned `yawDeg` to the right.
void Camera(float m[16], double yawDeg, const double eye[3]) {
    const double a = yawDeg * 3.14159265358979323846 / 180;
    const float rows[16] = {static_cast<float>(std::cos(a)), static_cast<float>(-std::sin(a)), 0, 0,
                            0, 0, 1, 0,
                            static_cast<float>(-std::sin(a)), static_cast<float>(-std::cos(a)), 0, 0,
                            static_cast<float>(eye[0]), static_cast<float>(eye[1]), static_cast<float>(eye[2]), 1};
    std::memcpy(m, rows, sizeof(rows));
}

void ReticlePointMoves() {
    const double origin[3] = {0, 0, 0}, aside[3] = {0.5, 0, 0};
    float clean[16], turned[16], leaning[16];
    Camera(clean, 0, origin);
    Camera(turned, 20, origin);
    Camera(leaning, 0, aside);
    const reticle::Lens c{clean, 1.0, 0.5625};
    // The head turned right: the aim lands left of the drawn centre, level.
    const auto t = reticle::Moved(c, {turned, 1.0, 0.5625}, {0.5, 0.5}, 100);
    CHECK(t && std::fabs(t->x - (0.5 - 0.5 * std::tan(20 * 3.14159265358979323846 / 180))) < 1e-6 && std::fabs(t->y - 0.5) < 1e-6);
    // A lean of half a metre right, the aim 10 m out: 0.05 left of the centre, half of that on screen.
    const auto l = reticle::Moved(c, {leaning, 1.0, 0.5625}, {0.5, 0.5}, 10);
    CHECK(l && std::fabs(l->x - 0.475) < 1e-6 && std::fabs(l->y - 0.5) < 1e-6);
    // A point above the centre stays above it through a turn.
    const auto up = reticle::Moved(c, {turned, 1.0, 0.5625}, {0.5, 0.25}, 100);
    CHECK(up && up->y < 0.5);
    // An aim the turned view has behind it is nowhere on screen.
    float around[16];
    Camera(around, 180, origin);
    CHECK(!reticle::Moved(c, {around, 1.0, 0.5625}, {0.5, 0.5}, 100).has_value());
}

// What the hooked setter was handed last.
float g_set[16], g_setPrevious[16];
__declspec(noinline) void __fastcall FakeSetter(void*, const float* current, const float* previous) {
    std::memcpy(g_set, current, sizeof(g_set));
    std::memcpy(g_setPrevious, previous, sizeof(g_setPrevious));
}

// The whole way through the hook: the game's camera in, the drawn one out, and
// the crosshair between them.
void TheHookDrawsFirstPersonFurtherBack() {
    namespace hooks = cameraunlock::hooks;
    CHECK(hooks::HookManager::Instance().Initialize() == hooks::HookStatus::Ok);
    uht::view::SetTrackingEnabled(false);
    static cameraunlock::UdpReceiver receiver;
    static uht::view::Session session(receiver);
    static bool firstPerson = false;
    static std::string held, online;
    CameraSetter setter{};
    setter.withPrevious = reinterpret_cast<std::uintptr_t>(&FakeSetter);
    view::Install(setter, {0x80}, session, [] { return held; }, [] { return online; }, {}, {&Wall, nullptr}, true,
                  [] { return firstPerson; }, 10);
    static std::uint8_t viewport[0x100] = {};
    const float across = 1.0f, up = 1.7777f;
    std::memcpy(viewport + 0x80, &across, 4);
    std::memcpy(viewport + 0x80 + kProjectionScaleUp, &up, 4);
    void(__fastcall * volatile set)(void*, const float*, const float*) = &FakeSetter;
    const auto draw = [&](const double (&eye)[3]) {
        float m[16];
        Camera(m, 0, eye);
        set(viewport, m, m);
        return m[13] - g_set[13];  // how far back along +y, the look, it was drawn
    };
    const double outside[3] = {0, -8, 1}, eyes[3] = {0, 0, 1.7};
    g_wallCm = 0;
    CHECK(draw(outside) == 0.0f);
    firstPerson = true;
    CHECK(uht::test::Near(draw(eyes), 0.1, 1e-5));
    // The previous camera is the one drawn last frame, the step included.
    float now[16], was[16];
    Camera(now, 0, eyes);
    std::memcpy(was, now, sizeof(was));
    set(viewport, now, was);
    CHECK(uht::test::Near(eyes[1] - g_setPrevious[13], 0.1, 1e-5));
    // Two metres in a frame is fast travel, not a cut: first person goes by easing.
    const double riding[3] = {0, 2, 1.7};
    firstPerson = false;
    CHECK(draw(riding) > 0.0f);
    firstPerson = true;
    draw(outside);
    draw(eyes);
    // The wall test reaches the step through the hook.
    g_wallCm = 4;
    CHECK(uht::test::Near(draw(eyes), 0.04, 1e-5));
    g_wallCm = 0;
    draw(outside);
    // A gate takes the head pose away, not the place the eye is drawn from.
    held = "the pause menu is up";
    CHECK(uht::test::Near(draw(eyes), 0.1, 1e-5));
    held.clear();
    // The shot still lands under the crosshair: the eye moved along the look, near or far.
    const auto f = view::LastFrame();
    CHECK(f && Posed(*f));
    for (const double m : {1.0, 100.0}) {
        const auto p = reticle::Moved({f->clean, f->tanX, f->tanY}, {f->drawn, f->tanX, f->tanY}, {0.5, 0.5}, m);
        CHECK(p && std::fabs(p->x - 0.5) < 1e-6 && std::fabs(p->y - 0.5) < 1e-6);
    }
    online = "NET";
    CHECK(draw(eyes) == 0.0f);
    online.clear();
    firstPerson = false;
    CHECK(draw(outside) == 0.0f);
    CHECK(hooks::HookManager::Instance().DisableAllHooks() == hooks::HookStatus::Ok);
}

// Natives that read what the test sets, by handler.
std::map<std::uintptr_t, std::uint32_t> g_reads;
std::uint32_t FakeRead(std::uintptr_t handler) { return g_reads.at(handler); }

Gate MakeGate(Gate::Kind kind, const char* path, const char* reason, double value = 0) {
    Gate g;
    g.kind = kind;
    g.path = path;
    g.reason = reason;
    g.value = value;
    return g;
}

void GatesHoldAsTheirKindSays() {
    const std::map<std::string, std::uintptr_t> handlers = {{"A", 1}, {"B", 2}, {"U1", 3}, {"U2", 4}, {"ANY", 5}};
    const auto handler = [&](const std::string& name) { return handlers.at(name); };
    std::vector<Gate> gates = {MakeGate(Gate::Kind::WhileTrue, "A", "a is true"),
                               MakeGate(Gate::Kind::WhileEquals, "B", "b is 3", 3),
                               MakeGate(Gate::Kind::UnlessEquals, "B", "b is not 0", 0),
                               MakeGate(Gate::Kind::WhileAbove, "B", "b above 5", 5),
                               MakeGate(Gate::Kind::WhileBelow, "B", "b below -1", -1),
                               MakeGate(Gate::Kind::WhileFalse, "A", "a is false")};
    gates[0].unless = {"U1", "U2"};
    gates[0].unlessAny = {"ANY"};
    const NativeGates held(gates, handler, &FakeRead);
    g_reads = {{1, 1}, {2, 0}, {3, 0}, {4, 0}, {5, 0}};
    CHECK(held.Held() == "a is true");
    // unless stands the gate aside only while every one reads true.
    g_reads[3] = 1;
    CHECK(held.Held() == "a is true");
    g_reads[4] = 1;
    CHECK(held.Held().empty());
    g_reads[3] = g_reads[4] = 0;
    g_reads[5] = 1;
    CHECK(held.Held().empty());
    g_reads[5] = 0;
    // The first gate that holds gives its reason, in the profile's order.
    g_reads[1] = 0;
    CHECK(held.Held() == "a is false");
    g_reads[2] = 3;
    CHECK(held.Held() == "b is 3");
    g_reads[2] = 6;
    CHECK(held.Held() == "b is not 0");
    // A value is the low four bytes as a signed int.
    g_reads[2] = 0xFFFFFFFE;
    std::vector<Gate> below = {MakeGate(Gate::Kind::WhileBelow, "B", "b below -1", -1),
                               MakeGate(Gate::Kind::WhileAbove, "B", "b above 5", 5)};
    const NativeGates signedGates(below, handler, &FakeRead);
    CHECK(signedGates.Held() == "b below -1");
    g_reads[2] = 6;
    CHECK(signedGates.Held() == "b above 5");
    g_reads[2] = 5;
    CHECK(signedGates.Held().empty());
}

void OnlineReadsTheLowByte() {
    g_reads = {{1, 0}, {2, 0x100}, {3, 1}};
    const online::Guard guard{{{"OFF", 1}, {"HIGH", 2}, {"ON", 3}}, &FakeRead};
    CHECK(guard.Online() == "ON");
    g_reads[3] = 0;
    CHECK(guard.Online().empty());
    g_reads[1] = 0x01;
    CHECK(guard.Online() == "OFF");
}

void FrameAgeAndPose() {
    Frame f{};
    f.tick = 1000;
    CHECK(Fresh(f, 1000) && Fresh(f, 1200) && !Fresh(f, 1201));
    // Stored by the render thread after the reader took the time.
    CHECK(Fresh(f, 999));
    CHECK(!Posed(f));
    f.drawn[12] = 0.5f;
    CHECK(Posed(f));
}

void HeadLooksAlongTheDrawnView() {
    CHECK(HeadLookThresholdDeg(false) == 3.0 && HeadLookThresholdDeg(true) == 2.0);
    Frame f{};
    // Back along -y, so the view looks down +y, from (1, 2, 3).
    f.drawn[9] = -1.0f;
    f.drawn[12] = 1.0f, f.drawn[13] = 2.0f, f.drawn[14] = 3.0f;
    float at[3];
    HeadLookPoint(f, at);
    CHECK(at[0] == 1.0f && at[1] == 102.0f && at[2] == 3.0f);
}

void ProjectionGivesTheFieldOfView() {
    alignas(16) std::uint8_t viewport[0x100] = {};
    const float across = 1.0f, up = 1.7320508f;
    std::memcpy(viewport + 0x80, &across, 4);
    std::memcpy(viewport + 0x80 + kProjectionScaleUp, &up, 4);
    CHECK(ProjectionScale(viewport, 0x80, 0) == 1.0f);
    CHECK(uht::test::Near(VerticalFovDeg(ProjectionScale(viewport, 0x80, kProjectionScaleUp)), 60.0, 1e-4));
    CHECK(kRadToDeg == 57.29577951308232);
}

void ContainingFindsTheFunction() {
    const std::vector<FunctionRange> functions = {{0x100, 0x200}, {0x200, 0x280}, {0x400, 0x500}};
    CHECK(Containing(functions, 0x0FF) == nullptr);
    CHECK(Containing(functions, 0x100) == &functions[0]);
    CHECK(Containing(functions, 0x1FF) == &functions[0]);
    CHECK(Containing(functions, 0x200) == &functions[1]);
    CHECK(Containing(functions, 0x300) == nullptr);
    CHECK(Containing(functions, 0x4FF) == &functions[2]);
    CHECK(Containing(functions, 0x500) == nullptr);
}

}  // namespace

int main() {
    uht::test::Run("ShippedProfilesParse", [] { ShippedProfilesParse(); });
    uht::test::Run("ProfileRefusals", [] { ProfileRefusals(); });
    uht::test::Run("FirstPersonSections", [] { FirstPersonSections(); });
    uht::test::Run("TheEyeStepsBackAlongTheLook", [] { TheEyeStepsBackAlongTheLook(); });
    uht::test::Run("TheStepBackEases", [] { TheStepBackEases(); });
    uht::test::Run("HeadSection", [] { HeadSection(); });
    uht::test::Run("NativeShapeIsFound", [] { NativeShapeIsFound(); });
    uht::test::Run("NativeShapeStopsAtTheRangesEnd", [] { NativeShapeStopsAtTheRangesEnd(); });
    uht::test::Run("CameraMatrixRoundTrip", [] { CameraMatrixRoundTrip(); });
    uht::test::Run("TurnBetweenCameras", [] { TurnBetweenCameras(); });
    uht::test::Run("CameraSetterIsFound", [] { CameraSetterIsFound(); });
    uht::test::Run("ReticleIsFound", [] { ReticleIsFound(); });
    uht::test::Run("ReticlePointMoves", [] { ReticlePointMoves(); });
    uht::test::Run("TheHookDrawsFirstPersonFurtherBack", [] { TheHookDrawsFirstPersonFurtherBack(); });
    uht::test::Run("GatesHoldAsTheirKindSays", [] { GatesHoldAsTheirKindSays(); });
    uht::test::Run("OnlineReadsTheLowByte", [] { OnlineReadsTheLowByte(); });
    uht::test::Run("FrameAgeAndPose", [] { FrameAgeAndPose(); });
    uht::test::Run("HeadLooksAlongTheDrawnView", [] { HeadLooksAlongTheDrawnView(); });
    uht::test::Run("ProjectionGivesTheFieldOfView", [] { ProjectionGivesTheFieldOfView(); });
    uht::test::Run("ContainingFindsTheFunction", [] { ContainingFindsTheFunction(); });
    return uht::test::Tally();
}
