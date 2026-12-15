// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <Windows.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <cameraunlock/effects/follow_turn.h>
#include <cameraunlock/gating/clock_gate.h>

#include "beam.h"
#include "bone_math.h"
#include "check.h"
#include "discover.h"
#include "fb_math.h"
#include "game_state.h"
#include "hud_math.h"
#include "light_parents.h"
#include "profile.h"

using namespace uht::frostbite;
namespace nd = uht::nd;
using cameraunlock::gating::ClockGate;
using cameraunlock::gating::ClockState;
using uht::Rot;
using uht::Vec3;
using uht::test::Near;

namespace {

bool NearV(const V3& a, const V3& b, double tol = 1e-6) { return Near(a.x, b.x, tol) && Near(a.y, b.y, tol) && Near(a.z, b.z, tol); }

// A camera-to-world transform as the engine keeps it: rows right, up, back, eye.
void Transform(float* m, const V3& right, const V3& up, const V3& back, const V3& eye) {
    std::memset(m, 0, 16 * sizeof(float));
    const auto put = [&](int at, const V3& v) {
        m[at] = static_cast<float>(v.x);
        m[at + 1] = static_cast<float>(v.y);
        m[at + 2] = static_cast<float>(v.z);
    };
    put(0, right);
    put(4, up);
    put(8, back);
    put(12, eye);
    m[15] = 1;
}

void ATransformIsReadAsTheCameraItDescribes() {
    float m[16];
    // Looking down -Z, the engine's rest: right +X, up +Y.
    Transform(m, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {2, 3, 4});
    const Camera c = ReadTransform(m);
    CHECK(NearV(c.left, {-1, 0, 0}) && NearV(c.up, {0, 1, 0}) && NearV(c.dir, {0, 0, -1}) && NearV(c.pos, {2, 3, 4}));
    CHECK(NearV(nd::Cross(c.left, c.up), c.dir));
    float back[16];
    std::memcpy(back, m, sizeof(back));
    back[3] = 7.0f;
    WriteTransform(c, back);
    for (int row = 0; row < 4; ++row) CHECK(std::memcmp(back + 4 * row, m + 4 * row, 3 * sizeof(float)) == 0);
    CHECK(back[3] == 7.0f && back[15] == 1.0f);
}

void ATurnRightTurnsTheViewRight() {
    float m[16];
    Transform(m, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {0, 0, 0});
    Vec3 l;
    Rot r;
    nd::ToShared(ReadTransform(m), l, r);
    r.yaw += 30;
    const Camera turned = nd::FromShared(l, r);
    // Turned right, the view looks toward +X, the camera's right.
    CHECK(turned.dir.x > 0.49 && Near(turned.dir.y, 0, 1e-9));
    r.yaw -= 30;
    r.pitch += 20;
    CHECK(nd::FromShared(l, r).dir.y > 0.33);
}

void TheSecondTransformMovesWithTheFirst() {
    const Camera clean{{-1, 0, 0}, {0, 1, 0}, {0, 0, -1}, {10, 1, 0}};
    const double a = 0.4;
    const Camera drawn{{-std::cos(a), 0, -std::sin(a)}, {0, 1, 0}, {std::sin(a), 0, -std::cos(a)}, {10.2, 1, 0}};
    CHECK(NearV(Carry(clean, clean, drawn).dir, drawn.dir, 1e-12) && NearV(Carry(clean, clean, drawn).pos, drawn.pos, 1e-12));
    // A camera a metre behind the clean one stays a metre behind the drawn one.
    const Camera behind{clean.left, clean.up, clean.dir, {10, 1, 1}};
    const Camera moved = Carry(behind, clean, drawn);
    CHECK(Near(nd::Length(moved.pos - drawn.pos), 1, 1e-12) && Near(nd::Dot(moved.pos - drawn.pos, drawn.dir), -1, 1e-12));
}

void TheClockGateHoldsMenusAndLoads() {
    ClockGate g;
    std::uint64_t now = 1000;
    float clock = 50;
    CHECK(g.Update(clock, now) == ClockState::Stopped);
    // The first run after load waits out the long warmup.
    for (int i = 0; i < 10; ++i) {
        now += 100;
        clock += 0.1f;
        CHECK(g.Update(clock, now) == ClockState::Warming);
    }
    now += ClockGate::kLoadWarmupMs;
    clock += ClockGate::kLoadWarmupMs / 1000.0f;
    CHECK(g.Update(clock, now) == ClockState::Running);
    // A frame or two with the clock still is not a pause.
    now += 30;
    CHECK(g.Update(clock, now) == ClockState::Running);
    // Nor is one slow frame that comes before the clock moves (rig run e2), even after quick still calls.
    now += 5;
    CHECK(g.Update(clock, now) == ClockState::Running);
    now += 5;
    CHECK(g.Update(clock, now) == ClockState::Running);
    now += 400;
    CHECK(g.Update(clock, now) == ClockState::Running);
    now += 30;
    clock += 0.43f;
    CHECK(g.Update(clock, now) == ClockState::Running);
    // Many still calls inside kStoppedAfterMs are not a pause either.
    for (int i = 0; i < 10; ++i) {
        now += 10;
        CHECK(g.Update(clock, now) == ClockState::Running);
    }
    // The clock held still over enough calls and time is.
    for (unsigned i = 1; i < ClockGate::kStoppedAfterCalls; ++i) {
        now += ClockGate::kStoppedAfterMs;
        CHECK(g.Update(clock, now) == ClockState::Running);
    }
    now += ClockGate::kStoppedAfterMs;
    CHECK(g.Update(clock, now) == ClockState::Stopped);
    // Picking up where it stopped, as leaving the pause menu does: the short warmup.
    now += 5000;
    clock += 0.016f;
    CHECK(g.Update(clock, now) == ClockState::Warming);
    now += ClockGate::kWarmupMs;
    clock += ClockGate::kWarmupMs / 1000.0f;
    CHECK(g.Update(clock, now) == ClockState::Running);
    // A jump (a save loaded) is a load: the long warmup.
    now += 16;
    clock += 600;
    CHECK(g.Update(clock, now) == ClockState::Warming);
    now += ClockGate::kWarmupMs + 100;
    clock += (ClockGate::kWarmupMs + 100) / 1000.0f;
    CHECK(g.Update(clock, now) == ClockState::Warming);
}

// A hand-assembled image, one instruction per line, holding only what discovery reads and the decoys it
// must pass over.
class Assembler {
public:
    static constexpr std::uint32_t kCode = 0x1000, kRdata = 0x3000, kPdata = 0x3800, kData = 0x4000, kSize = 0x5000;

    Assembler() : img_(kSize, 0) {
        auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(img_.data());
        dos->e_magic = IMAGE_DOS_SIGNATURE;
        dos->e_lfanew = 0x40;
        auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(img_.data() + 0x40);
        nt->Signature = IMAGE_NT_SIGNATURE;
        nt->FileHeader.Machine = IMAGE_FILE_MACHINE_AMD64;
        nt->FileHeader.NumberOfSections = 3;
        nt->FileHeader.SizeOfOptionalHeader = sizeof(IMAGE_OPTIONAL_HEADER64);
        nt->OptionalHeader.Magic = IMAGE_NT_OPTIONAL_HDR64_MAGIC;
        nt->OptionalHeader.SizeOfImage = kSize;
        auto* s = IMAGE_FIRST_SECTION(nt);
        // Section names of the test's own: discovery goes by the flags.
        const auto section = [&](IMAGE_SECTION_HEADER& h, const char* name, std::uint32_t at, std::uint32_t size, DWORD flags) {
            std::memcpy(h.Name, name, std::strlen(name));
            h.VirtualAddress = at;
            h.Misc.VirtualSize = size;
            h.Characteristics = flags;
        };
        section(s[0], ".alpha", kCode, 0x2000, IMAGE_SCN_CNT_CODE | IMAGE_SCN_MEM_EXECUTE | IMAGE_SCN_MEM_READ);
        section(s[1], ".beta", kRdata, 0x1000, IMAGE_SCN_CNT_INITIALIZED_DATA | IMAGE_SCN_MEM_READ);
        section(s[2], ".gamma", kData, 0x1000, IMAGE_SCN_CNT_INITIALIZED_DATA | IMAGE_SCN_MEM_READ | IMAGE_SCN_MEM_WRITE);
        at_ = kCode;
    }

    std::uint32_t String(std::uint32_t at, const char* text) {
        std::memcpy(img_.data() + at, text, std::strlen(text) + 1);
        return at;
    }

    void Org(std::uint32_t at) { at_ = at; }
    std::uint32_t Here() const { return at_; }

    void Op(std::initializer_list<std::uint8_t> bytes) {
        for (const std::uint8_t b : bytes) img_[at_++] = b;
    }
    void Dword(std::int32_t v) {
        std::memcpy(img_.data() + at_, &v, 4);
        at_ += 4;
    }
    // A RIP-relative operand ending the instruction at `to`.
    void Rip(std::uint32_t to) { Dword(static_cast<std::int32_t>(to - (at_ + 4))); }
    void Call(std::uint32_t to) {
        Op({0xE8});
        Rip(to);
    }

    void Function(std::uint32_t begin, std::uint32_t end) { functions_.push_back({begin, end, {0}}); }

    std::vector<std::uint8_t> Finish() {
        auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(img_.data() + 0x40);
        std::memcpy(img_.data() + kPdata, functions_.data(), functions_.size() * sizeof(RUNTIME_FUNCTION));
        nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION] = {kPdata,
                                                                            static_cast<DWORD>(functions_.size() * sizeof(RUNTIME_FUNCTION))};
        return img_;
    }

private:
    std::vector<std::uint8_t> img_;
    std::uint32_t at_;
    std::vector<RUNTIME_FUNCTION> functions_;
};

enum class Manager { One, None, Two };

std::vector<std::uint8_t> ShapedLikeDeadSpace(bool secondQueue, bool seventhArg = false, Manager managers = Manager::One) {
    Assembler a;
    const std::uint32_t viewName = a.String(Assembler::kRdata + 0x11, "UnknownView");
    const std::uint32_t statName = a.String(Assembler::kRdata + 0x41, "impossibleCompletionTime");
    const std::uint32_t longerName = a.String(Assembler::kRdata + 0x80, "NotUnknownView");
    const std::uint32_t clock = Assembler::kData + 0x10, constant = Assembler::kRdata + 0x100;
    const std::uint32_t setup = 0x1200, fovSetter = 0x1300, aspectSetter = 0x1310, other = 0x1320, blockCopy = 0x1340;

    // The queue loop: the request's blocks off rbx, the name into the slot, then the call.
    a.Org(0x1000);
    a.Op({0x48, 0x8D, 0x4B, 0x40});                    // lea rcx, [rbx+0x40]
    a.Op({0x48, 0x8D, 0x05}); a.Rip(viewName);         // lea rax, [rip+"UnknownView"]
    a.Op({0x48, 0x8D, 0x93}); a.Dword(0xF0);           // lea rdx, [rbx+0xF0]
    a.Op({0x48, 0x89, 0x54, 0x24, 0x28});              // mov [rsp+0x28], rdx
    a.Op({0x48, 0x89, 0x4C, 0x24, 0x20});              // mov [rsp+0x20], rcx
    if (seventhArg) a.Op({0x48, 0x89, 0x44, 0x24, 0x30});  // mov [rsp+0x30], rax
    a.Call(setup);                                     // call setup
    a.Op({0xC3});                                      // ret
    a.Function(0x1000, a.Here());

    // Decoys: the name stored, then a call with no blocks handed over; and a longer name ending in it, with
    // the blocks handed over as the queue loop does.
    a.Org(0x1080);
    a.Op({0x48, 0x8D, 0x05}); a.Rip(viewName);         // lea rax, [rip+"UnknownView"]
    a.Call(other);                                     // call other
    a.Op({0x48, 0x8D, 0x4B, 0x40});                    // lea rcx, [rbx+0x40]
    a.Op({0x48, 0x8D, 0x05}); a.Rip(longerName + 3);   // lea rax, [rip+"UnknownView" inside "NotUnknownView"]
    a.Op({0x48, 0x8D, 0x93}); a.Dword(0xF0);           // lea rdx, [rbx+0xF0]
    a.Op({0x48, 0x89, 0x54, 0x24, 0x28});              // mov [rsp+0x28], rdx
    a.Op({0x48, 0x89, 0x4C, 0x24, 0x20});              // mov [rsp+0x20], rcx
    a.Call(other);                                     // call other
    a.Op({0xC3});                                      // ret
    a.Function(0x1080, a.Here());
    // A third: blocks off two bases, then blocks too close together to be two transforms each.
    a.Org(0x10B0);
    a.Op({0x48, 0x8D, 0x05}); a.Rip(viewName);         // lea rax, [rip+"UnknownView"]
    a.Op({0x48, 0x8D, 0x4B, 0x40});                    // lea rcx, [rbx+0x40]
    a.Op({0x48, 0x8D, 0x96}); a.Dword(0xF0);           // lea rdx, [rsi+0xF0]
    a.Op({0x48, 0x89, 0x54, 0x24, 0x28});              // mov [rsp+0x28], rdx
    a.Op({0x48, 0x89, 0x4C, 0x24, 0x20});              // mov [rsp+0x20], rcx
    a.Call(other);                                     // call other
    a.Op({0x48, 0x8D, 0x05}); a.Rip(viewName);         // lea rax, [rip+"UnknownView"]
    a.Op({0x48, 0x8D, 0x4B, 0x40});                    // lea rcx, [rbx+0x40]
    a.Op({0x48, 0x8D, 0x53, 0x70});                    // lea rdx, [rbx+0x70]
    a.Op({0x48, 0x89, 0x54, 0x24, 0x28});              // mov [rsp+0x28], rdx
    a.Op({0x48, 0x89, 0x4C, 0x24, 0x20});              // mov [rsp+0x20], rcx
    a.Call(other);                                     // call other
    a.Op({0xC3});                                      // ret
    a.Function(0x10B0, a.Here());

    if (secondQueue) {
        a.Org(0x1100);
        a.Op({0x48, 0x8D, 0x4B, 0x40});                // lea rcx, [rbx+0x40]
        a.Op({0x48, 0x8D, 0x05}); a.Rip(viewName);     // lea rax, [rip+"UnknownView"]
        a.Op({0x48, 0x8D, 0x93}); a.Dword(0xF0);       // lea rdx, [rbx+0xF0]
        a.Op({0x48, 0x89, 0x54, 0x24, 0x28});          // mov [rsp+0x28], rdx
        a.Op({0x48, 0x89, 0x4C, 0x24, 0x20});          // mov [rsp+0x20], rcx
        a.Call(other);                                 // call other
        a.Op({0xC3});                                  // ret
        a.Function(0x1100, a.Here());
    }

    // The one caller of the queue loop.
    a.Org(0x1180);
    a.Call(0x1000);                                    // call the queue loop
    a.Op({0xC3});                                      // ret
    a.Function(0x1180, a.Here());

    // The view setup: slot and description kept, the FOV setter on the slot and on its second view.
    a.Org(setup);
    a.Op({0x48, 0x8B, 0xF9});                          // mov rdi, rcx
    a.Op({0x49, 0x8B, 0xF1});                          // mov rsi, r9
    a.Op({0xF3, 0x0F, 0x10, 0x8E}); a.Dword(0xA8);     // movss xmm1, [rsi+0xA8]
    a.Op({0x48, 0x8B, 0xCF});                          // mov rcx, rdi
    a.Call(fovSetter);                                 // call fovSetter
    a.Op({0xF3, 0x0F, 0x10, 0x8E}); a.Dword(0x9C);     // movss xmm1, [rsi+0x9C]
    a.Op({0x48, 0x8B, 0xCF});                          // mov rcx, rdi
    a.Call(aspectSetter);                              // call aspectSetter
    a.Op({0x48, 0x8D, 0x8F}); a.Dword(0x1F40);         // lea rcx, [rdi+0x1F40]
    a.Call(fovSetter);                                 // call fovSetter
    a.Op({0x48, 0x8B, 0xCF});                          // mov rcx, rdi
    a.Call(blockCopy);                                 // call blockCopy
    a.Op({0xC3});                                      // ret
    a.Function(setup, a.Here());

    // The view block's copy into the slot: the first transform's rows and the field past both compared, then copied.
    a.Org(blockCopy);
    for (const std::uint8_t row : std::initializer_list<std::uint8_t>{0x00, 0x10, 0x20, 0x30}) {
        a.Op({0x0F, 0x10, 0x42, row});                 // movups xmm0, [rdx+row]
        a.Op({0x0F, 0xC2, 0x41, row, 0x00});           // cmpeqps xmm0, [rcx+row]
    }
    a.Op({0x0F, 0x10, 0x8A}); a.Dword(0x80);           // movups xmm1, [rdx+0x80]
    a.Op({0x0F, 0x10, 0x81}); a.Dword(0x80);           // movups xmm0, [rcx+0x80]
    a.Op({0x0F, 0xC2, 0xC8, 0x00});                    // cmpeqps xmm1, xmm0
    a.Op({0x0F, 0x10, 0x02});                          // movups xmm0, [rdx]
    a.Op({0x0F, 0x11, 0x01});                          // movups [rcx], xmm0
    a.Op({0xC3});                                      // ret
    for (const std::uint32_t leaf : {fovSetter, aspectSetter, other}) {
        a.Org(leaf);
        a.Op({0xC3});                                  // ret
        a.Function(leaf, a.Here());
    }

    // The statistics: the name, the clock beside it, and a read-only constant.
    a.Org(0x1400);
    a.Op({0x48, 0x8D, 0x15}); a.Rip(statName);         // lea rdx, [rip+"impossibleCompletionTime"]
    a.Op({0xF3, 0x0F, 0x10, 0x05}); a.Rip(clock);      // movss xmm0, [rip+clock]
    a.Op({0xF3, 0x0F, 0x10, 0x0D}); a.Rip(constant);   // movss xmm1, [rip+constant]
    a.Op({0xC3});                                      // ret
    a.Function(0x1400, a.Here());

    // The message manager's constructor, and its callers: one that hands it an object it allocated, and the one that
    // hands it the static object.
    const std::uint32_t queueName = a.String(Assembler::kRdata + 0x120, "MessageManagerQueue");
    a.Org(0x1480);
    a.Op({0x4C, 0x8B, 0xF1});                          // mov r14, rcx
    a.Op({0x48, 0x8D, 0x15}); a.Rip(queueName);        // lea rdx, [rip+"MessageManagerQueue"]
    a.Op({0x48, 0x89, 0x6C, 0x24, 0x50});              // mov [rsp+0x50], rbp
    a.Op({0x44, 0x89, 0x7C, 0x24, 0x58});              // mov [rsp+0x58], r15d
    a.Op({0x45, 0x89, 0x7E, 0x70});                    // mov [r14+0x70], r15d
    a.Op({0x4D, 0x89, 0x7E, 0x78});                    // mov [r14+0x78], r15
    a.Op({0xC3});                                      // ret
    a.Function(0x1480, a.Here());
    a.Org(0x14C0);
    a.Op({0x48, 0x8B, 0xC8});                          // mov rcx, rax
    a.Call(0x1480);
    a.Op({0xC3});                                      // ret
    a.Function(0x14C0, a.Here());
    const int statics = managers == Manager::One ? 1 : managers == Manager::Two ? 2 : 0;
    for (int k = 0; k < statics; ++k) {
        const std::uint32_t at = 0x14E0 + 0x20 * k;
        a.Org(at);
        a.Op({0x48, 0x8D, 0x0D}); a.Rip(Assembler::kData + 0x20 + 0x10 * k);  // lea rcx, [rip+object]
        a.Call(0x1480);
        a.Op({0xC3});                                  // ret
        a.Function(at, a.Here());
    }
    return a.Finish();
}

void DiscoveryReadsTheShapes() {
    const std::vector<std::uint8_t> img = ShapedLikeDeadSpace(false);
    const found::Image image(img.data(), img.size(), 0);
    const found::Found f = found::Discover(image);
    CHECK(f.setupView == 0x1200);
    CHECK(f.queueCall == 0x1000 + 4 + 7 + 7 + 5 + 5);
    CHECK(f.blockBytes == 0xB0);
    CHECK(f.secondTransform == 0x40);
    CHECK(f.descFovY == 0xA8 && f.fovSetter == 0x1300);
    CHECK(f.clock == Assembler::kData + 0x10);
    CHECK(f.setupCallers == 1);
    const found::QueueLoop loop = found::DiscoverQueueLoop(image, f.queueCall);
    CHECK(loop.start == 0x1000 && loop.call == 0x1180);
    CHECK(found::DiscoverTickCount(image) == Assembler::kData + 0x90);
    for (const auto& [managers, found] : {std::pair{Manager::None, "found 0"}, std::pair{Manager::Two, "found 2"}}) {
        const std::vector<std::uint8_t> other = ShapedLikeDeadSpace(false, false, managers);
        bool refusedCount = false;
        try {
            found::DiscoverTickCount(found::Image(other.data(), other.size(), 0));
        } catch (const std::runtime_error& e) {
            refusedCount = std::string(e.what()).find(found) != std::string::npos;
        }
        CHECK(refusedCount);
    }
    // A function nothing calls is not taken for the queue loop.
    bool uncalled = false;
    try {
        found::DiscoverQueueLoop(image, 0x1182);
    } catch (const std::runtime_error& e) {
        uncalled = std::string(e.what()).find("found 0") != std::string::npos;
    }
    CHECK(uncalled);
    // Two calls that hand over two blocks after the name: ambiguous, refused.
    const std::vector<std::uint8_t> two = ShapedLikeDeadSpace(true);
    const found::Image twice(two.data(), two.size(), 0);
    bool refused = false;
    try {
        found::Discover(twice);
    } catch (const std::runtime_error& e) {
        refused = std::string(e.what()).find("hands over two blocks off one request, found 2") != std::string::npos;
    }
    CHECK(refused);
    // The queue loop handing the setup a seventh argument: the detour forwards six, so the call is not taken.
    const std::vector<std::uint8_t> seven = ShapedLikeDeadSpace(false, true);
    const found::Image seventh(seven.data(), seven.size(), 0);
    refused = false;
    try {
        found::Discover(seventh);
    } catch (const std::runtime_error& e) {
        refused = std::string(e.what()).find("hands over two blocks off one request, found 0") != std::string::npos;
    }
    CHECK(refused);
}

// A view setup that loads the near and far planes from its description and hands each, from its register, to a slot
// setter, with the aspect ratio loaded straight into xmm1 beside them; `addsFar` puts in the add of the near plane into
// the far one that tells them apart.
std::vector<std::uint8_t> PlanesShapedLikeDeadSpace(bool addsFar) {
    Assembler a;
    const std::uint32_t setup = 0x1200, nearSetter = 0x1300, farSetter = 0x1320, aspectSetter = 0x1340;
    a.Org(setup);
    a.Op({0x48, 0x8B, 0xF9});                          // mov rdi, rcx
    a.Op({0x49, 0x8B, 0xF1});                          // mov rsi, r9
    a.Op({0xF3, 0x0F, 0x10, 0xBE}); a.Dword(0xC0);     // movss xmm7, [rsi+0xC0]
    a.Op({0xF3, 0x0F, 0x10, 0xB6}); a.Dword(0xD8);     // movss xmm6, [rsi+0xD8]
    if (addsFar) a.Op({0xF3, 0x0F, 0x58, 0xF7});       // addss xmm6, xmm7
    a.Op({0x0F, 0x28, 0xCF});                          // movaps xmm1, xmm7
    a.Op({0x48, 0x8B, 0xCF});                          // mov rcx, rdi
    a.Call(nearSetter);                                // call nearSetter
    a.Op({0x0F, 0x28, 0xCE});                          // movaps xmm1, xmm6
    a.Op({0x48, 0x8B, 0xCF});                          // mov rcx, rdi
    a.Call(farSetter);                                 // call farSetter
    a.Op({0xF3, 0x0F, 0x10, 0x8E}); a.Dword(0xBC);     // movss xmm1, [rsi+0xBC]
    a.Op({0x48, 0x8B, 0xCF});                          // mov rcx, rdi
    a.Call(aspectSetter);                              // call aspectSetter
    a.Op({0xC3});                                      // ret
    a.Function(setup, a.Here());
    for (const auto& [at, field] : {std::pair<std::uint32_t, std::int32_t>{nearSetter, 0x110}, {farSetter, 0x114}, {aspectSetter, 0x118}}) {
        a.Org(at);
        a.Op({0x0F, 0x2E, 0x89}); a.Dword(field);      // ucomiss xmm1, [rcx+field]
        a.Op({0x74, 0x0F});                            // je past the store
        a.Op({0x83, 0x89, 0x40, 0x01, 0x00, 0x00, 0x0B});  // or dword [rcx+0x140], 0xB
        a.Op({0xF3, 0x0F, 0x11, 0x89}); a.Dword(field);    // movss [rcx+field], xmm1
        a.Op({0xC3});                                  // ret
        a.Function(at, a.Here());
    }
    return a.Finish();
}

void DiscoveryFindsTheNearAndFarPlanes() {
    const std::vector<std::uint8_t> img = PlanesShapedLikeDeadSpace(true);
    const found::Planes p = found::DiscoverPlanes(found::Image(img.data(), img.size(), 0), 0x1200);
    CHECK(p.descNear == 0xC0 && p.descFar == 0xD8);
    const std::vector<std::uint8_t> unadded = PlanesShapedLikeDeadSpace(false);
    bool refused = false;
    try {
        found::DiscoverPlanes(found::Image(unadded.data(), unadded.size(), 0), 0x1200);
    } catch (const std::runtime_error& e) {
        refused = std::string(e.what()).find("far plane") != std::string::npos;
    }
    CHECK(refused);
}

// PbrSpotLightEntity's type info and table, its transform setter's stub and the thunk to the light manager, with a
// decoy stub that jumps elsewhere; `twice` puts a second setter in the table.
std::vector<std::uint8_t> LightsShapedLikeDeadSpace(bool twice) {
    Assembler a;
    const std::uint32_t name = a.String(Assembler::kRdata + 0x201, "PbrSpotLightEntity");
    const std::uint32_t typeData = Assembler::kData + 0x100, classInfo = Assembler::kData + 0x200, manager = Assembler::kData + 0x300;
    const std::uint32_t table = Assembler::kRdata + 0x400;
    const std::uint32_t getter = 0x1540, decoy = 0x1560, setter = 0x1580, leaf = 0x15A0, thunk = 0x15C0, second = 0x1600,
                        otherThunk = 0x1640;
    std::vector<std::uint8_t> img;
    const auto pointer = [&](std::uint32_t at, std::uint64_t v) { a.Org(at); a.Dword(static_cast<std::int32_t>(v)); a.Dword(0); };

    // The type info's registration: the type data, then its ClassInfo.
    a.Org(0x1500);
    a.Op({0x48, 0x8D, 0x15}); a.Rip(typeData);         // lea rdx, [rip+typeData]
    a.Op({0x48, 0x8D, 0x0D}); a.Rip(classInfo);        // lea rcx, [rip+classInfo]
    a.Op({0xC3});                                      // ret
    a.Function(0x1500, a.Here());
    a.Org(getter);
    a.Op({0x48, 0x8D, 0x05}); a.Rip(classInfo);        // lea rax, [rip+classInfo]
    a.Op({0xC3});                                      // ret
    a.Org(decoy);
    a.Op({0x48, 0x83, 0xC1, 0x60});                    // add rcx, 0x60
    a.Op({0xE9}); a.Rip(leaf);                         // jmp leaf
    for (const auto& [at, to] : {std::pair{setter, thunk}, std::pair{second, otherThunk}}) {
        a.Org(at);
        a.Op({0x48, 0x83, 0xC1, 0x60});                // add rcx, 0x60
        a.Op({0xE9}); a.Rip(to);                       // jmp thunk
    }
    a.Org(leaf);
    a.Op({0xC3});                                      // ret
    a.Org(thunk);
    a.Op({0x4C, 0x8B, 0xC9});                          // mov r9, rcx
    a.Op({0x4C, 0x8B, 0xC2});                          // mov r8, rdx
    a.Op({0x48, 0x8B, 0x0D}); a.Rip(manager);          // mov rcx, [rip+manager]
    a.Op({0x41, 0x8B, 0x11});                          // mov edx, [r9]
    a.Op({0x48, 0x8B, 0x01});                          // mov rax, [rcx]
    a.Op({0xFF, 0x60, 0x20});                          // jmp [rax+0x20]
    a.Org(otherThunk);
    a.Op({0x4C, 0x8B, 0xC9});                          // mov r9, rcx
    a.Op({0x4C, 0x8B, 0xC2});                          // mov r8, rdx
    a.Op({0x48, 0x8B, 0x0D}); a.Rip(manager);          // mov rcx, [rip+manager]
    a.Op({0x41, 0x8B, 0x11});                          // mov edx, [r9]
    a.Op({0x48, 0x8B, 0x01});                          // mov rax, [rcx]
    a.Op({0xFF, 0x60, 0x28});                          // jmp [rax+0x28]

    pointer(typeData, name);
    pointer(table, getter);
    pointer(table + 8, leaf);
    pointer(table + 16, decoy);
    pointer(table + 24, setter);
    if (twice) pointer(table + 32, second);
    return a.Finish();
}

// The light manager's transform setter as Dead Space 1.0 opens it (+2AC91E0), one whose mask does not match its shift,
// and the empty return a table with no lights is filled with.
std::vector<std::uint8_t> HandleSplits() {
    Assembler a;
    a.Org(0x1000);
    a.Op({0x53});                                      // push rbx
    a.Op({0x48, 0x83, 0xEC, 0x20});                    // sub rsp, 0x20
    a.Op({0x8B, 0xC2});                                // mov eax, edx
    a.Op({0x49, 0x8B, 0xD8});                          // mov rbx, r8
    a.Op({0xC1, 0xE8, 0x1D});                          // shr eax, 0x1d
    a.Op({0x81, 0xE2}); a.Dword(0x1FFFFFFF);           // and edx, 0x1fffffff
    a.Op({0xC3});                                      // ret
    a.Function(0x1000, a.Here());
    a.Org(0x1040);
    a.Op({0xC1, 0xE8, 0x1D});                          // shr eax, 0x1d
    a.Op({0x81, 0xE2}); a.Dword(0x0FFFFFFF);           // and edx, 0x0fffffff
    a.Op({0xC3});                                      // ret
    a.Function(0x1040, a.Here());
    a.Org(0x1080);
    a.Op({0xC2, 0x00, 0x00});                          // ret 0
    a.Op({0xC1, 0xE8, 0x1D});                          // shr eax, 0x1d
    a.Op({0x81, 0xE2}); a.Dword(0x1FFFFFFF);           // and edx, 0x1fffffff
    a.Function(0x1080, a.Here());
    return a.Finish();
}

void DiscoveryFindsTheLightManager() {
    const std::vector<std::uint8_t> img = LightsShapedLikeDeadSpace(false);
    const found::LightSetter s = found::DiscoverLightSetter(found::Image(img.data(), img.size(), 0));
    CHECK(s.manager == Assembler::kData + 0x300 && s.slot == 0x20);
    const std::vector<std::uint8_t> two = LightsShapedLikeDeadSpace(true);
    bool refused = false;
    try {
        found::DiscoverLightSetter(found::Image(two.data(), two.size(), 0));
    } catch (const std::runtime_error& e) {
        refused = std::string(e.what()).find("2 slots of PbrSpotLightEntity's table") != std::string::npos;
    }
    CHECK(refused);
    const std::vector<std::uint8_t> splits = HandleSplits();
    const found::Image image(splits.data(), splits.size(), 0);
    CHECK(found::SplitsLightHandle(image, 0x1000));
    CHECK(!found::SplitsLightHandle(image, 0x1040));
    CHECK(!found::SplitsLightHandle(image, 0x1080));
}

// The light manager's table, its transform setter handing on to the transform store, and its maker of lights, which
// hangs a light from its description's parent and makes the light's transform, as Dead Space lays them out.
enum class StoreFault { kNone, kTwoStores, kNoParent, kNoGetter, kHandleDropped };
constexpr std::uint32_t kManagerTable = Assembler::kRdata + 0x500, kStoreSetter = 0x1700;

std::vector<std::uint8_t> LightStoreShapedLikeDeadSpace(StoreFault fault) {
    Assembler a;
    const std::uint32_t store = Assembler::kData + 0x400, other = Assembler::kData + 0x408;
    const std::uint32_t setThunk = 0x1780, parentThunk = 0x17A0, otherThunk = 0x17C0, maker = 0x1800, makeTransform = 0x1880, keep = 0x18C0,
                        leaf = 0x1900, getter = 0x1940;
    const auto thunk = [&](std::uint32_t at, std::uint32_t global, std::uint8_t slot) {
        a.Org(at);
        a.Op({0x4C, 0x8B, 0xC9});                      // mov r9, rcx
        a.Op({0x4C, 0x8B, 0xC2});                      // mov r8, rdx
        a.Op({0x48, 0x8B, 0x0D}); a.Rip(global);       // mov rcx, [rip+global]
        a.Op({0x41, 0x8B, 0x11});                      // mov edx, [r9]
        a.Op({0x48, 0x8B, 0x01});                      // mov rax, [rcx]
        a.Op({0xFF, 0x60, slot});                      // jmp [rax+slot]
    };
    thunk(setThunk, store, 0x38);
    thunk(parentThunk, store, 0x58);
    thunk(otherThunk, other, 0x38);

    a.Org(kStoreSetter);
    for (const std::uint32_t to : {setThunk, fault == StoreFault::kTwoStores ? otherThunk : setThunk}) {
        a.Op({0x48, 0x8B, 0xD3});                      // mov rdx, rbx
        a.Op({0x48, 0x8D, 0x48, 0x14});                // lea rcx, [rax+0x14]
        a.Op({0xE9}); a.Rip(to);                       // jmp thunk
    }
    a.Op({0xC3});                                      // ret
    a.Function(kStoreSetter, a.Here());

    a.Org(maker);
    a.Call(makeTransform);
    a.Call(keep);
    a.Op({0x83, 0x7F, 0x54, 0x00});                    // cmp dword [rdi+0x54], 0
    a.Op({0x48, 0x8D, 0x57, static_cast<std::uint8_t>(fault == StoreFault::kNoParent ? 0x58 : 0x54)});  // lea rdx, [rdi+0x54]
    a.Op({0x74, 0x09});                                // je past the call
    a.Op({0x48, 0x8D, 0x4E, 0x14});                    // lea rcx, [rsi+0x14]
    a.Call(parentThunk);
    a.Op({0xC3});                                      // ret
    a.Function(maker, a.Here());

    a.Org(makeTransform);
    a.Op({0x48, 0x8B, 0x0D}); a.Rip(store);            // mov rcx, [rip+store]
    a.Op({0x48, 0x8B, 0x01});                          // mov rax, [rcx]
    a.Op({0xFF, 0x50, 0x20});                          // call [rax+0x20]
    if (fault != StoreFault::kHandleDropped) a.Op({0x89, 0x07});  // mov [rdi], eax
    a.Op({0x48, 0x8B, 0x0D}); a.Rip(store);            // mov rcx, [rip+store]
    a.Op({0x4C, 0x8B, 0x01});                          // mov r8, [rcx]
    a.Op({0x41, 0xFF, 0x50, 0x18});                    // call [r8+0x18]
    a.Op({0xC3});                                      // ret
    a.Function(makeTransform, a.Here());

    // Takes a share in a transform, and keeps a handle of its own after the call, not the one returned.
    a.Org(keep);
    a.Op({0x48, 0x8B, 0x0D}); a.Rip(store);            // mov rcx, [rip+store]
    a.Op({0x48, 0x8B, 0x01});                          // mov rax, [rcx]
    a.Op({0xFF, 0x50, 0x10});                          // call [rax+0x10]
    a.Op({0x89, 0x3B});                                // mov [rbx], edi
    a.Op({0xC3});                                      // ret
    a.Function(keep, a.Here());
    a.Org(leaf);
    a.Op({0xC3});                                      // ret

    a.Org(getter);
    a.Op({0x48, 0x83, 0xEC, 0x28});                    // sub rsp, 0x28
    a.Op({0x8B, 0xC2});                                // mov eax, edx
    a.Op({0x81, 0xE2}); a.Dword(0x1FFFFFFF);           // and edx, 0x1fffffff
    a.Op({0xC1, 0xE8, 0x1D});                          // shr eax, 0x1d
    a.Op({0x48, 0x83, 0xC0, static_cast<std::uint8_t>(fault == StoreFault::kNoGetter ? 0x18 : 0x14)});  // add rax, 0x14
    a.Op({0x48, 0x83, 0xC4, 0x28});                    // add rsp, 0x28
    a.Op({0xC3});                                      // ret
    a.Function(getter, a.Here());

    std::uint32_t at = kManagerTable;
    for (const std::uint32_t fn : {leaf, leaf, maker, leaf, kStoreSetter, getter}) {
        a.Org(at);
        a.Dword(static_cast<std::int32_t>(fn));
        a.Dword(0);
        at += 8;
    }
    return a.Finish();
}

void DiscoveryFindsWhatLightsHangFrom() {
    const auto read = [](StoreFault fault) {
        const std::vector<std::uint8_t> img = LightStoreShapedLikeDeadSpace(fault);
        return found::DiscoverLightStore(found::Image(img.data(), img.size(), 0), kManagerTable, kStoreSetter);
    };
    const found::LightStore s = read(StoreFault::kNone);
    CHECK(s.store == Assembler::kData + 0x400 && s.set == 0x38 && s.create == 0x10 && s.transformOf == 0x28 && s.setParent == 0x58 && s.createTransform == 0x20);
    const auto refuses = [&](StoreFault fault, const char* needle) {
        try {
            read(fault);
        } catch (const std::runtime_error& e) {
            return std::string(e.what()).find(needle) != std::string::npos;
        }
        return false;
    };
    CHECK(refuses(StoreFault::kTwoStores, "2 stores"));
    CHECK(refuses(StoreFault::kNoParent, "0 of the light manager's functions"));
    CHECK(refuses(StoreFault::kNoGetter, "0 of the light manager's functions return"));
    CHECK(refuses(StoreFault::kHandleDropped, "0 of the transform store's functions"));
}

void ATransformIsALightsParentWhicheverIsMadeFirst() {
    const auto parents = std::make_unique<LightParents>();
    // Dead Space's flashlight beam: its transform is made, then hung, and the light made last (rig run r10).
    parents->Made(0x32F);
    parents->Made(0x1EF5);
    parents->Hung(0x1EF5, 0x32F);
    CHECK(!parents->Has(0x32F));
    parents->LightMade(0x1EF5);
    CHECK(parents->Has(0x32F) && !parents->Has(0x1EF5));
    // Hung once the light is made.
    parents->Made(0x200);
    parents->LightMade(0x200);
    CHECK(!parents->Has(0x201));
    parents->Hung(0x200, 0x201);
    CHECK(parents->Has(0x201));
    // A transform that is no light's, and a light with no parent.
    parents->Made(0x300);
    parents->Hung(0x300, 0x301);
    parents->Made(0x400);
    parents->LightMade(0x400);
    parents->Hung(0x400, 0);
    parents->LightMade(0);
    CHECK(!parents->Has(0x301) && !parents->Has(0));
}

void AParentIsForgottenWhenItsHandleIsGivenOutAgain() {
    const auto parents = std::make_unique<LightParents>();
    parents->Made(0x1D8E);
    parents->Hung(0x1D8E, 0x1E33);
    parents->LightMade(0x1D8E);
    CHECK(parents->Has(0x1E33) && !parents->Has(0x11E33));
    parents->Made(0x11E33);
    CHECK(parents->Has(0x1E33));
    parents->Made(0x1E33);
    CHECK(!parents->Has(0x1E33));
    // The light's own handle given out again: what it hung from, and that it was a light's, are gone with it.
    parents->Made(0x1D8E);
    parents->LightMade(0x1D8E);
    CHECK(!parents->Has(0x1E33));
    parents->Made(0x1D8E);
    parents->Hung(0x1D8E, 0x1E33);
    CHECK(!parents->Has(0x1E33));
}

void AParentStaysOneWhileAnyLightHangsFromIt() {
    const auto parents = std::make_unique<LightParents>();
    for (const std::uint32_t light : {0x10u, 0x11u}) {
        parents->Made(light);
        parents->Hung(light, 0x20);
        parents->LightMade(light);
        parents->LightMade(light);
    }
    parents->Hung(0x10, 0x21);
    CHECK(parents->Has(0x20) && parents->Has(0x21));
    parents->Hung(0x10, 0);
    CHECK(parents->Has(0x20) && !parents->Has(0x21));
    // The last light's handle given out again: nothing hangs from the parent, though its own handle is still in use.
    parents->Made(0x11);
    CHECK(!parents->Has(0x20));
}

// A camera looking along unit `dir` from `at`, its up as near `toward` as `dir` lets it be.
nd::Camera Looking(const V3& dir, const V3& at, const V3& toward = {0, 1, 0}) {
    const V3 left = nd::Cross(toward, dir);
    const V3 l = left * (1.0 / nd::Length(left));
    return {l, nd::Cross(dir, l), dir, at};
}

// A light's transform as the renderer is handed it, its beam along -Z as a camera's is, each axis `scale` long.
void LightRows(float (*rows)[4], const V3& beam, const V3& at, double scale = 1, const V3& toward = {0, 1, 0}) {
    const V3 b = beam * (1.0 / nd::Length(beam));
    const nd::Camera c = Looking(b, at, toward);
    float m[16];
    WriteTransform(c, m);
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) rows[i][j] = m[i * 4 + j] * static_cast<float>(i < 3 ? scale : 1);
}

void TheWeaponLightIsToldFromTheWorldsLamps() {
    const nd::Camera camera = Looking({0, 0, -1}, {0, 1.6, 0});
    const V3 target{0, 1.6, -6};
    float rows[4][4];

    // On the gun, beside and below the camera, aimed where the camera aims: taken up, whatever its axes' length.
    const V3 gun{0.4, 1.2, -0.7};
    LightRows(rows, target - gun, gun, 0.5);
    beam::Fit f = beam::Measure(rows, camera);
    CHECK(f.axis == 2 && f.negative);
    CHECK(Near(f.aheadM, 6, 1e-3) && f.gapM < 1e-3 && Near(f.fromCameraM, std::sqrt(0.16 + 0.16 + 0.49), 1e-3));
    CHECK(beam::Takes(f) && beam::Keeps(f));

    // Aimed along the camera's line of sight from beside it: the two never cross, so it is not the weapon's.
    LightRows(rows, {0, 0, -1}, gun);
    f = beam::Measure(rows, camera);
    CHECK(f.degrees < 1e-3 && Near(f.gapM, std::sqrt(0.16 + 0.16), 1e-3) && !beam::Takes(f) && beam::Keeps(f));

    // A lamp above the floor the camera looks down at: its beam meets the line of sight where the floor does, at 45
    // degrees to it. The lamp's other axes are turned 45 degrees either side of the camera's heading.
    const nd::Camera down = Looking(V3{0, -1, -1} * (1 / std::sqrt(2.0)), {0, 1.6, 0});
    LightRows(rows, {0, -1, 0}, {0, 2.6, -1.6}, 1, {1, 0, 1});
    f = beam::Measure(rows, down);
    CHECK(f.axis == 2 && f.negative && f.gapM < 1e-3 && Near(f.degrees, 45, 1e-3) && !beam::Takes(f));

    // Aimed where the camera aims from further off than the player reaches.
    const V3 distant{3.5, 1.2, -0.7};
    LightRows(rows, target - distant, distant);
    f = beam::Measure(rows, camera);
    CHECK(f.gapM < 1e-3 && !beam::Takes(f) && !beam::Keeps(f));

    // Crossing the line of sight behind the camera, or closer than half a metre ahead of it.
    LightRows(rows, V3{0, 1.6, 1} - gun, gun);
    CHECK(!beam::Takes(beam::Measure(rows, camera)));
    const V3 close{0.15, 1.5, 0.1};
    LightRows(rows, V3{0, 1.6, -0.3} - close, close);
    f = beam::Measure(rows, camera);
    CHECK(Near(f.aheadM, 0.3, 1e-3) && f.gapM < 1e-3 && f.degrees < beam::kTakeDeg && !beam::Takes(f));

    // Taken up, it is kept through a camera turn of 40 degrees it lags behind (36 from its beam), and let go at 55
    // (51 from its beam).
    // Kept, it is measured along the axis it was taken up by: at 55 degrees one of its other axes is nearer the line of
    // sight than its beam.
    LightRows(rows, target - gun, gun);
    const beam::Fit taken = beam::Measure(rows, camera);
    const double turned40 = 40 / nd::kDegPerRad, turned55 = 55 / nd::kDegPerRad;
    const nd::Camera at40 = Looking({-std::sin(turned40), 0, -std::cos(turned40)}, {0, 1.6, 0});
    const nd::Camera at55 = Looking({-std::sin(turned55), 0, -std::cos(turned55)}, {0, 1.6, 0});
    CHECK(!beam::Takes(beam::Measure(rows, at40)) && beam::Keeps(beam::MeasureAlong(rows, at40, taken.axis, taken.negative)));
    f = beam::MeasureAlong(rows, at55, taken.axis, taken.negative);
    CHECK(f.axis == taken.axis && f.negative == taken.negative && !beam::Keeps(f));
    CHECK(beam::Keeps(beam::Measure(rows, at55)));

    // After a slow frame it is held while it points where the aim does, and let go where one set every frame is kept.
    CHECK(beam::StillHeld(taken, false) && beam::StillHeld(taken, true));
    f = beam::MeasureAlong(rows, at40, taken.axis, taken.negative);
    CHECK(beam::StillHeld(f, true) && !beam::StillHeld(f, false));
}

// The weapon light turned through the backend's own rows for the clean and the drawn view (light.cpp): a head turn of
// 20 degrees to the right turns the beam 30 to the right about the light, and leaves its place.
void TheWeaponLightTurnsOneAndAHalfTimesTheHead() {
    const nd::Camera clean = Looking({0, 0, -1}, {0, 1.6, 0});
    const double yaw = 20 / nd::kDegPerRad;
    const nd::Camera drawn = Looking({std::sin(yaw), 0, -std::cos(yaw)}, {0.1, 1.6, 0});
    float c[4][4], d[4][4], rows[4][4];
    WriteTransform(clean, &c[0][0]);
    WriteTransform(drawn, &d[0][0]);
    const V3 gun{0.4, 1.2, -0.7};
    LightRows(rows, {0, 0, -1}, gun);
    cameraunlock::effects::CarryTurn(rows, c, d, 1.5);
    const double lead = 30 / nd::kDegPerRad;
    CHECK(NearV(V3{-rows[2][0], -rows[2][1], -rows[2][2]}, {std::sin(lead), 0, -std::cos(lead)}, 1e-5));
    CHECK(NearV(V3{rows[3][0], rows[3][1], rows[3][2]}, gun, 1e-6));
}

// Dead Space's flashlight beam (rig run r7): the light hangs from a transform 1.4 m from the camera, half a turn about
// up from it, and never moves in it. The parent is told as the weapon's and turned, and the beam, read through it,
// leads a head turn of 20 degrees by 30 from the same place.
void ABeamHungFromAnotherTransformTurnsWithIt() {
    const nd::Camera clean = Looking({0, 0, -1}, {0, 1.6, 0});
    const double yaw = 20 / nd::kDegPerRad, lead = 30 / nd::kDegPerRad;
    const nd::Camera drawn = Looking({std::sin(yaw), 0, -std::cos(yaw)}, {0, 1.6, 0});
    const V3 at{0, 1.6, -1.4};
    float parent[4][4], c[4][4], d[4][4];
    LightRows(parent, {0, 0, 1}, at);
    const float hung[4][4] = {{-1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, -1, 0}, {0, 0, 0, 1}};
    const beam::Fit f = beam::Measure(parent, clean);
    CHECK(beam::Takes(f) && f.axis == 2 && !f.negative);
    WriteTransform(clean, &c[0][0]);
    WriteTransform(drawn, &d[0][0]);
    cameraunlock::effects::CarryTurn(parent, c, d, 1.5);
    V3 beam{0, 0, 0};
    for (int i = 0; i < 3; ++i) beam = beam + V3{parent[i][0], parent[i][1], parent[i][2]} * -static_cast<double>(hung[2][i]);
    CHECK(NearV(beam, {std::sin(lead), 0, -std::cos(lead)}, 1e-5));
    CHECK(NearV(V3{parent[3][0], parent[3][1], parent[3][2]}, at, 1e-6));
}

bool ThrowsWith(const std::string& text, const char* needle) {
    try {
        profile::Parse(text, "test.toml");
    } catch (const std::runtime_error& e) {
        return std::string(e.what()).find(needle) != std::string::npos;
    }
    return false;
}

const std::string kGame = "schema = 1\n[game]\nname = \"X\"\nexe = \"x.exe\"\nengine = \"frostbite\"\n";

void ProfilesNameNoPaths() {
    CHECK(ThrowsWith(kGame + "[[follow]]\ncomponent = \"Torch\"\n", "is a path into the game"));
    CHECK(ThrowsWith(kGame + "[[gate]]\nkind = \"while_true\"\npath = \"pawn.dead\"\nreason = \"dead\"\n", "reads nothing by name"));
    CHECK(ThrowsWith(kGame + "[ads]\naiming = \"pawn.aiming\"\n", "reads nothing by name"));
    CHECK(ThrowsWith(kGame + "[absent]\nswoop = \"x\"\n", "is not a feature [absent] can name here"));
    CHECK(ThrowsWith(kGame + "[first_person]\n[absent]\nfirst-person = \"none\"\n", "give one or the other"));
    CHECK(ThrowsWith("schema = 1\n[game]\nname = \"X\"\nexe = \"x.exe\"\nengine = \"unreal\"\n", "this is the frostbite backend"));
}

void ALeansWallDistanceIsTheProfiles() {
    CHECK(profile::Parse(kGame, "x").collision.enabled && Near(profile::Parse(kGame, "x").collision.radiusCm, 15, 1e-12));
    CHECK(Near(profile::Parse(kGame + "[collision]\nradius_cm = 12\n", "x").collision.radiusCm, 12, 1e-12));
    CHECK(!profile::Parse(kGame + "[collision]\nenabled = false\n", "x").collision.enabled);
    CHECK(ThrowsWith(kGame + "[collision]\nradius_cm = -1\n", "radius_cm"));
    CHECK(ThrowsWith(kGame + "[collision]\nradius = 12\n", "radius"));
}

void FirstPersonTakesAnEyeOffsetAndAKey() {
    const profile::Profile p = profile::Parse(kGame + "[first_person]\neye_offset_m = [0.0, 0.08, 1]\n[hotkeys]\nfirst_person = \"F9\"\n", "test.toml");
    CHECK(p.firstPerson && p.firstPerson->eyeOffsetM[1] == 0.08 && p.firstPerson->eyeOffsetM[2] == 1.0 && p.firstPerson->key == "F9");
    CHECK(ThrowsWith(kGame + "[first_person]\neye_offset_m = [0.0, 0.08]\n", "first_person"));
    CHECK(ThrowsWith(kGame + "[first_person]\neye_offset_m = [0.0, 1.5, 0.1]\n", "first_person"));
    CHECK(ThrowsWith(kGame + "[first_person]\neye_offset_m = [0.0, \"up\", 0.1]\n", "first_person"));
    CHECK(ThrowsWith(kGame + "[hotkeys]\nfirst_person = \"F9\"\n", "first_person"));
}

std::vector<std::uint8_t> MapImage(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot open " + path);
    const std::vector<char> file((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(file.data());
    if (file.size() < sizeof(IMAGE_DOS_HEADER) || dos->e_magic != IMAGE_DOS_SIGNATURE) throw std::runtime_error("not an MZ file");
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(file.data() + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64) throw std::runtime_error("not a 64-bit PE file");
    std::vector<std::uint8_t> image(nt->OptionalHeader.SizeOfImage);
    std::memcpy(image.data(), file.data(), nt->OptionalHeader.SizeOfHeaders);
    const IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++s) {
        if (s->PointerToRawData >= file.size() || s->VirtualAddress >= image.size()) continue;
        std::size_t n = (std::min)(static_cast<std::size_t>(s->SizeOfRawData), file.size() - s->PointerToRawData);
        n = (std::min)(n, image.size() - s->VirtualAddress);
        std::memcpy(image.data() + s->VirtualAddress, file.data() + s->PointerToRawData, n);
    }
    return image;
}

struct Build {
    std::uint32_t timeDateStamp;
    found::Found expected;
    found::Player player;
    found::Fades fades;
    found::LightSetter light;
    // The light manager's function in that slot, which is read only in a running game, and the empty return that fills
    // slots of tables with nothing behind them.
    std::uint32_t lightSetterFn;
    std::uint32_t emptyReturn;
    // The light manager's table, which is read only in a running game too, and what lights hang from.
    std::uint32_t managerTable;
    found::LightStore lightStore;
    found::Planes planes;
    found::QueueLoop queueLoop;
    std::uint32_t tickCount;
    found::Caster caster;
    found::Aim aim;
    found::Bones bones;
    found::Alive alive;
    found::Inputs inputs;
    found::BlockDraw blockDraw;
    std::uint32_t shape;
};

// What discovery found in each build, by the exe's link time. The Steam build 10602756 (linked 63EC479A): the view
// setup, the description's FOV, the block size and the clock are what dead-space-headtracking pinned for it, read
// in game there (src/builds/steam_offsets.cpp:16-25); the queue loop's call and the FOV setter were checked by
// hand against the exe file (2026-11-12), not taken from discovery's output; the single call to the setup is what
// discovery counted.
const Build kBuilds[] = {
    // The first player's character and head bone were read off the exe file by hand (2026-11-24): the four
    // lookups at +9E3CE6, +B61EF6, +C95768 and +EDF28F, and the head bone getters at +B1ED00 and +B1EFB0.
    {0x63EC479A, {0x22256F1, 0x21FE390, 0x90, 0x40, 0xC4, 0x22985F0, 0x52AF7D0, 1},
     {0x55601A0, 0xA8, 0x1A6F4F0, 0x4DB35D0, 0x556F058, 0x17C81C0, 0x1B1CB40, 0x50, 0x554FAF0, 0x20},
     // The fades' updates were read off the exe file by hand (2026-11-25): +FF8000 (ClientChimeraOpacityComponent's
     // vtable slot 39) and +B4D220 (EntityOpacityCameraChimeraDecorator's vtable slot 9).
     {0xFF8056, 0xB4D290},
     // The light manager was read off the exe file by hand (2026-12-05): PbrSpotLightEntity's table at +4658568, slot 26
     // +2D970A0 (add rcx, 0x60; jmp +299C830), the thunk's global +56F2C08 and slot +20; the manager made at +2A87F90 with
     // its table at +4634B78, whose slot 4 is +2AC91E0, and the empty return +32C900.
     {0x56F2C08, 0x20}, 0x2AC91E0, 0x32C900,
     // The transform store was read by hand off the running game's code (2026-12-15): the setter at +2AC91E0 jumps to the
     // thunk +2677CC0 (global +56B5B20, slot +38), the manager's slot 2 is +2A955C0, which hangs a light from its
     // description's parent by the thunk +2677A40 (slot +58), slot 12 is
     // +2AA60A0, which returns a light plus 14, and +26658F0 keeps the handle the store's slot +20 returns.
     0x4634B78, {0x56B5B20, 0x38, 0x10, 0x60, 0x58, 0x20},
     // The near and far planes were read off the exe file by hand (2026-12-06): the view setup loads +C0 into xmm7 and
     // +D8 into xmm6, hands them to +2298710 and +22985D0, which store slot +110 and +114, and on its fallback path
     // adds xmm7 into xmm6.
     {0xC0, 0xD8},
     // The queue loop was read by hand off the running game's code (2026-12-15): it starts at +2225130 and keeps its second
     // argument, the frame's times, in r12; +2248004 is the one call to it.
     {0x2225130, 0x2248004},
     // The message manager's object and count were read by hand off the running game's code (2026-12-15).
     0x53831A0,
     // The rest were read by hand off the running game (2026-12-15): the line cast, which kept a lean off the walls in rig
     // run h1; the gun's state, 1 with the aim button held in runs g0 and g1; the bones, whose neck and head turned in run
     // h1; and the interface's draw, which moved the persistent dot in run h2. The slot's shape is at +118.
     {0x44A7C50, 0x557C4A0, 0x48, 0x20FA410, 0x18},
     {0x690, 0x6F0},
     {0x1DF1000, 0x448, 0x60, 0x38, 0x462, 0x450, 0xE8, 0x3A0, 0x1B230B0, 0x148, 0xE0, 0x8, 0xA8, 0x68, 0x50},
     {0x172A3B0, 0x546B220, 0x228, 0x68},
     {0x1AF2940},
     {0x247BD90, 0x60}, 0xBC},
};

void InstalledBuilds() {
    const char* list = std::getenv("FROSTBITE_GAME_EXES");
    if (!list || !*list) {
        std::printf("FROSTBITE_GAME_EXES is not set; no installed exe is read\n");
        return;
    }
    std::string rest = list;
    while (!rest.empty()) {
        const std::size_t semi = rest.find(';');
        const std::string path = rest.substr(0, semi);
        rest = semi == std::string::npos ? std::string() : rest.substr(semi + 1);
        if (path.empty()) continue;
        const std::vector<std::uint8_t> bytes = MapImage(path);
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(bytes.data() + reinterpret_cast<const IMAGE_DOS_HEADER*>(bytes.data())->e_lfanew);
        found::Found f;
        try {
            f = found::Discover(found::Image(bytes.data(), bytes.size(), nt->OptionalHeader.ImageBase));
        } catch (const std::exception& e) {
            std::printf("FAIL %s: %s\n", path.c_str(), e.what());
            CHECK(false);
            continue;
        }
        std::printf("%s (linked %08X): setup %X called at %X (%u callers), blocks %X, FOV +%X (setter %X), clock %X\n", path.c_str(),
                    static_cast<unsigned>(nt->FileHeader.TimeDateStamp), f.setupView, f.queueCall, f.setupCallers, f.blockBytes, f.descFovY, f.fovSetter,
                    f.clock);
        found::Player p;
        try {
            p = found::DiscoverPlayer(found::Image(bytes.data(), bytes.size(), nt->OptionalHeader.ImageBase));
        } catch (const std::exception& e) {
            std::printf("FAIL %s: the first player: %s\n", path.c_str(), e.what());
            CHECK(false);
        }
        std::printf("  first player: context %X +%X, find %X, shift %X - %X, character %X; head bone %X on +%X, class %X\n", p.context, p.players,
                    p.findPlayer, p.shiftAdd, p.shiftSub, p.character, p.bone, p.boneBase, p.animatable);
        found::Fades fades;
        try {
            fades = found::DiscoverFades(found::Image(bytes.data(), bytes.size(), nt->OptionalHeader.ImageBase));
        } catch (const std::exception& e) {
            std::printf("FAIL %s: the camera fades: %s\n", path.c_str(), e.what());
            CHECK(false);
        }
        std::printf("  camera fades: chimera %X, decorator %X\n", fades.chimera, fades.decorator);
        found::LightSetter light;
        try {
            light = found::DiscoverLightSetter(found::Image(bytes.data(), bytes.size(), nt->OptionalHeader.ImageBase));
        } catch (const std::exception& e) {
            std::printf("FAIL %s: the light manager: %s\n", path.c_str(), e.what());
            CHECK(false);
        }
        std::printf("  light manager: global %X, transform setter in slot +%X\n", light.manager, light.slot);
        found::Planes planes;
        try {
            planes = found::DiscoverPlanes(found::Image(bytes.data(), bytes.size(), nt->OptionalHeader.ImageBase), f.setupView);
        } catch (const std::exception& e) {
            std::printf("FAIL %s: the near and far planes: %s\n", path.c_str(), e.what());
            CHECK(false);
        }
        std::printf("  planes: near +%X, far +%X of the description\n", planes.descNear, planes.descFar);
        CHECK(((f.queueCall + 1) & 7) <= 4);
        found::QueueLoop loop;
        try {
            loop = found::DiscoverQueueLoop(found::Image(bytes.data(), bytes.size(), nt->OptionalHeader.ImageBase), f.queueCall);
        } catch (const std::exception& e) {
            std::printf("FAIL %s: the queue loop: %s\n", path.c_str(), e.what());
            CHECK(false);
        }
        std::printf("  queue loop: %X, called at %X\n", loop.start, loop.call);
        std::uint32_t tickCount = 0;
        try {
            tickCount = found::DiscoverTickCount(found::Image(bytes.data(), bytes.size(), nt->OptionalHeader.ImageBase));
        } catch (const std::exception& e) {
            std::printf("FAIL %s: the tick count: %s\n", path.c_str(), e.what());
            CHECK(false);
        }
        std::printf("  simulation's ticks counted at %X\n", tickCount);
        const found::Image mapped(bytes.data(), bytes.size(), nt->OptionalHeader.ImageBase);
        const auto found = [&](const char* what, auto discover) {
            decltype(discover()) out{};
            try {
                out = discover();
            } catch (const std::exception& e) {
                std::printf("FAIL %s: %s: %s\n", path.c_str(), what, e.what());
                CHECK(false);
            }
            return out;
        };
        const found::Caster caster = found("the ray caster", [&] { return found::DiscoverCaster(mapped); });
        std::printf("  ray caster: table %X, worlds %X, manager +%X\n", caster.table, caster.worlds, caster.manager);
        const found::Aim aim = found("the aim state", [&] { return found::DiscoverAim(mapped); });
        std::printf("  aim: held +%X, state +%X\n", aim.held, aim.state);
        const found::Bones bones = found("the bones", [&] { return found::DiscoverBones(mapped, p.bone); });
        std::printf("  bones: find %X, maps +%X (+%X full, +%X level; byte +%X, int +%X), pose +%X, published +%X by %X, skeleton +%X, locals +%X, "
                    "bones +%X, remap +%X, parents +%X or +%X\n",
                    bones.findBone, bones.maps, bones.mapFull, bones.mapLevel, bones.useFull, bones.level, bones.pose, bones.published, bones.publish,
                    bones.skeleton, bones.locals, bones.bones, bones.remap, bones.parentsLevel, bones.parentsFull);
        const found::Alive alive = found("whether the player is alive", [&] { return found::DiscoverAlive(mapped); });
        std::printf("  alive: find %X, health %X, slot +%X\n", alive.find, alive.health, alive.slot);
        const found::Inputs inputs = found("which inputs the player has", [&] { return found::DiscoverInputs(mapped); });
        std::printf("  inputs: checked by %X\n", inputs.restricted);
        const found::BlockDraw draw = found("what draws the interface", [&] { return found::DiscoverBlockDraw(mapped); });
        const std::uint32_t shape = found("the picture's shape", [&] { return found::DiscoverShape(mapped, f); });
        std::printf("  interface: blocks drawn by %X, place +%X; picture's shape +%X of the description\n", draw.draw, draw.position, shape);
        // The redirect is one store within an aligned 16-byte block.
        CHECK(((loop.call + 1) & 15) <= 12);
        bool known = false;
        for (const Build& b : kBuilds) {
            if (b.timeDateStamp != nt->FileHeader.TimeDateStamp) continue;
            known = true;
            const found::Found& e = b.expected;
            CHECK(f.queueCall == e.queueCall && f.setupView == e.setupView && f.blockBytes == e.blockBytes && f.secondTransform == e.secondTransform);
            CHECK(f.descFovY == e.descFovY && f.fovSetter == e.fovSetter && f.clock == e.clock && f.setupCallers == e.setupCallers);
            CHECK(loop.start == b.queueLoop.start && loop.call == b.queueLoop.call);
            CHECK(tickCount == b.tickCount);
            CHECK(std::memcmp(&caster, &b.caster, sizeof caster) == 0);
            CHECK(std::memcmp(&aim, &b.aim, sizeof aim) == 0);
            CHECK(std::memcmp(&bones, &b.bones, sizeof bones) == 0);
            CHECK(std::memcmp(&alive, &b.alive, sizeof alive) == 0);
            CHECK(inputs.restricted == b.inputs.restricted);
            CHECK(std::memcmp(&draw, &b.blockDraw, sizeof draw) == 0 && shape == b.shape);
            const found::Player& q = b.player;
            CHECK(p.context == q.context && p.players == q.players && p.findPlayer == q.findPlayer && p.shiftAdd == q.shiftAdd &&
                  p.shiftSub == q.shiftSub && p.character == q.character);
            CHECK(p.bone == q.bone && p.boneBase == q.boneBase && p.animatable == q.animatable && p.super == q.super);
            CHECK(fades.chimera == b.fades.chimera && fades.decorator == b.fades.decorator);
            CHECK(light.manager == b.light.manager && light.slot == b.light.slot);
            CHECK(planes.descNear == b.planes.descNear && planes.descFar == b.planes.descFar);
            const found::Image image(bytes.data(), bytes.size(), nt->OptionalHeader.ImageBase);
            CHECK(found::SplitsLightHandle(image, b.lightSetterFn) && !found::SplitsLightHandle(image, b.emptyReturn));
            const found::LightStore s = found::DiscoverLightStore(image, b.managerTable, b.lightSetterFn);
            std::printf("  lights' transforms: store %X, setter in slot +%X, lights made in slot +%X and their transforms read in +%X, transforms hung in slot +%X and made in slot +%X\n",
                        s.store, s.set, s.create, s.transformOf, s.setParent, s.createTransform);
            CHECK(s.store == b.lightStore.store && s.set == b.lightStore.set && s.create == b.lightStore.create &&
                  s.transformOf == b.lightStore.transformOf && s.setParent == b.lightStore.setParent && s.createTransform == b.lightStore.createTransform);
        }
        if (!known) std::printf("  (no values are recorded for this build; discovery ran without a check against them)\n");
    }
}

// A step that throws is one failure, and the steps after it still run.
void Run(const char* name, void (*step)()) {
    try {
        step();
    } catch (const std::exception& e) {
        ++uht::test::g_checks;
        ++uht::test::g_failures;
        std::printf("FAIL %s threw: %s\n", name, e.what());
    }
}

// A walk of 8 cm a tick with a step that changes, as a rig walk read it (2026-12-15).
V3 WalkAt(int tick) { return {0.08 * tick + 0.01 * (tick % 3), 0.02 * (tick % 2), -0.05 * tick}; }
HeadPose HeadAt(int tick) { return {WalkAt(tick), {0, 0, -1}}; }
V3 DrawnAt(int tick, double fraction) { return WalkAt(tick - 1) + (WalkAt(tick) - WalkAt(tick - 1)) * fraction; }

// The head bone jumps once a tick and the body is drawn between the ticks, so an eye on the bone slid against the gun by
// up to a tick's walk (2026-12-15). The eye is where the body is drawn at 240, 60, 45, 30 and 24 frames a second, the
// simulation having run the next tick whenever the next frame needs it, and having counted it but not yet posed the head
// in the first reading of some.
void TheEyeIsWhereTheBodyIsDrawn() {
    for (const double step : {30.0 / 240, 30.0 / 60, 30.0 / 45, 1.0, 30.0 / 24}) {
        HeadTicks ticks;
        double worst = 0, worstRaw = 0;
        int lastCount = 0;
        for (double time = 100.28; time < 160; time += step) {
            const int tick = static_cast<int>(time), count = static_cast<int>(time + step);
            const FrameTimes t{static_cast<std::uint32_t>(tick), static_cast<float>(time - tick)};
            // At a high rate the new tick reads again before it is drawn from.
            const int posed = count != lastCount && step < 0.2 ? count - 1 : count;
            lastCount = count;
            ticks.Take(static_cast<std::uint32_t>(count), HeadAt(posed));
            if (time < 105) continue;
            worst = std::fmax(worst, nd::Length(ticks.Drawn(t).at - DrawnAt(tick, t.fraction)));
            worstRaw = std::fmax(worstRaw, nd::Length(WalkAt(posed) - DrawnAt(tick, t.fraction)));
        }
        // At 24 frames a second one frame in four runs two ticks, and the first of them is never read: its pose is taken
        // from the line about it.
        CHECK(worst < (step > 1 ? 0.03 : 1e-6));
        CHECK(worstRaw > 0.04);
    }
}

// The first pose is held until there are two; a tick with no pose is carried through on the line about it, and past the
// last one the head goes on as it was going; the simulation some ticks ahead leaves the frame's own ticks to be found; an
// earlier tick starts afresh; the count may wrap.
void TheHeadsTicksStartMissAndRunAhead() {
    const V3 ahead{0, 0, -1};
    HeadTicks ticks;
    CHECK(ticks.Empty());
    ticks.Take(7, {{1, 2, 3}, ahead});
    CHECK(NearV(ticks.Drawn({7, 0.75f}).at, {1, 2, 3}, 1e-12));
    ticks.Take(8, {{2, 2, 3}, ahead});
    CHECK(NearV(ticks.Drawn({8, 0.25f}).at, {1.25, 2, 3}, 1e-9));
    CHECK(NearV(ticks.Drawn({7, 0.5f}).at, {1, 2, 3}, 1e-9));
    CHECK(Near(ticks.Missed(9, {3, 2, 3}), 0, 1e-9) && Near(ticks.Missed(9, {2, 2, 3}), 0, 1e-9) && Near(ticks.Missed(10, {7, 2, 3}), 1, 1e-9));
    CHECK(NearV(ticks.Drawn({9, 0.25f}).at, {2.25, 2, 3}, 1e-9));
    // Read half posed, then whole.
    ticks.Take(9, {{2.1, 2, 3}, ahead});
    ticks.Take(9, {{4, 2, 3}, ahead});
    CHECK(NearV(ticks.Drawn({9, 0.5f}).at, {3, 2, 3}, 1e-9));
    // Tick 10 never read; three ticks ahead of the frame.
    ticks.Take(11, {{8, 2, 3}, {-1, 0, 0}});
    ticks.Take(12, {{20, 2, 3}, {-1, 0, 0}});
    CHECK(NearV(ticks.Drawn({9, 0.5f}).at, {3, 2, 3}, 1e-9));
    CHECK(NearV(ticks.Drawn({10, 0.5f}).at, {5, 2, 3}, 1e-9));
    CHECK(Near(nd::Length(ticks.Drawn({10, 0.5f}).ahead), 1, 1e-9));
    CHECK(NearV(ticks.Drawn({12, 0.5f}).at, {14, 2, 3}, 1e-9));
    // More ticks than are kept.
    for (std::uint32_t k = 13; k < 40; ++k) ticks.Take(k, {{static_cast<double>(k), 0, 0}, ahead});
    CHECK(NearV(ticks.Drawn({36, 0.5f}).at, {35.5, 0, 0}, 1e-9));
    ticks.Take(3, {{9, 9, 9}, ahead});
    CHECK(NearV(ticks.Drawn({3, 0.5f}).at, {9, 9, 9}, 1e-12));
    ticks.Forget();
    CHECK(ticks.Empty());
    ticks.Take(0xFFFFFFFF, {{1, 0, 0}, ahead});
    ticks.Take(0, {{2, 0, 0}, ahead});
    CHECK(NearV(ticks.Drawn({0, 0.5f}).at, {1.5, 0, 0}, 1e-9));
}

// A tick read once, before its pose: at 30 frames a second the next reading comes a tick later and nothing reads the first
// again, yet the frames drawn stay on the body. A head that really stopped is left stopped.
void APoseReadBeforeItsTickIsDropped() {
    HeadTicks ticks;
    double worst = 0;
    for (int count = 100; count < 160; ++count) {
        ticks.Take(static_cast<std::uint32_t>(count), HeadAt(count % 10 == 5 ? count - 1 : count));
        if (count > 102) worst = std::fmax(worst, nd::Length(ticks.Drawn({static_cast<std::uint32_t>(count - 1), 0.4f}).at - DrawnAt(count - 1, 0.4)));
    }
    // The dropped tick's place is taken from the line about it, off by the walk's unevenness and not by a tick's walk (9 cm).
    CHECK(worst < 0.03);
    HeadTicks stopping;
    const HeadPose still = HeadAt(3);
    stopping.Take(1, HeadAt(1));
    stopping.Take(2, HeadAt(2));
    for (std::uint32_t k = 3; k < 7; ++k) stopping.Take(k, still);
    stopping.Take(7, HeadAt(7));
    CHECK(NearV(stopping.Drawn({6, 0.5f}).at, still.at, 1e-12));
}

// However fast the player goes, from the first frame, no reading is passed over (2026-12-15: an eye started at a sprint was
// held for 250 ms, let go and held again, 2 m off), also where a tick was read before its pose.
void AFastPlayerIsFollowedFromTheStart() {
    using Reading = HeadWatch::Reading;
    const V3 ahead{0, 0, -1};
    for (const double speed : {1.5, 5.0, 9.5, 15.0})
        for (const double frame : {1000.0 / 240, 1000.0 / 60, 1000.0 / 30, 1000.0 / 24, 50.0}) {
            HeadWatch watch;
            int carried = 0;
            double worst = 0;
            for (double now = 10000; now < 12000; now += frame) {
                const double drawn = now * 0.03;
                const auto tick = static_cast<std::uint32_t>(drawn), count = static_cast<std::uint32_t>((now + frame) * 0.03);
                const FrameTimes t{tick, static_cast<float>(drawn - tick)};
                const double posed = count % 11 == 0 ? count - 1.0 : count;
                const double a = speed / 30;
                if (watch.Read(t, count, {{a * posed, 0, 0}, ahead}, false, now) != Reading::Followed) ++carried;
                if (now > 10200 && frame > 1000.0 / 31) worst = std::fmax(worst, std::fabs(watch.Drawn(t).at.x - a * (drawn - 1)));
            }
            CHECK(carried == 0);
            CHECK(worst < speed / 30 * 1.01);
        }
    // Started in a lift or a fall at 45 m/s.
    HeadWatch lift;
    for (std::uint32_t k = 0; k < 10; ++k) CHECK(lift.Read({k, 0.5f}, k, {{0, 1.5 * k, 0}, ahead}, false, 1000 + 33.0 * k) == Reading::Followed);
}

// Readings that cannot be the head are carried over for 250 ms on the walk the head was on, and then say why; the next good
// one is followed at once. A jump that lasts is where the head now is.
void BadHeadReadingsAreCarriedThenGivenUp() {
    using Reading = HeadWatch::Reading;
    const V3 ahead{0, 0, -1};
    const auto walked = [&](HeadWatch& watch) {
        for (std::uint32_t k = 0; k < 6; ++k) CHECK(watch.Read({100 + k, 0.5f}, 100 + k, {{0.05 * k, 0, 0}, ahead}, false, 5000 + 33.0 * k) == Reading::Followed);
    };
    struct Bad {
        FrameTimes t;
        std::uint32_t tick;
        HeadPose pose;
        bool distant;
        Reading after;
    };
    const float nan = std::nanf("");
    for (const Bad& bad : {Bad{{106, 0.5f}, 106, {{70, 0, 0}, ahead}, true, Reading::Distant}, Bad{{106, 0.5f}, 106, {{0.3, 0, 0}, {0, 0, -0.5}}, false, Reading::Torn},
                           Bad{{106, 0.5f}, 105, {{0.3, 0, 0}, ahead}, false, Reading::Apart}, Bad{{106, 0.5f}, 113, {{0.3, 0, 0}, ahead}, false, Reading::Apart},
                           Bad{{106, 1.5f}, 106, {{0.3, 0, 0}, ahead}, false, Reading::Apart}, Bad{{106, nan}, 106, {{0.3, 0, 0}, ahead}, false, Reading::Apart},
                           Bad{{106, 0.5f}, 106, {{2, 0, 0}, ahead}, false, Reading::Followed}}) {
        HeadWatch watch;
        walked(watch);
        CHECK(watch.Read(bad.t, bad.tick, bad.pose, bad.distant, 5198) == Reading::Carried);
        CHECK(std::fabs(watch.Drawn(bad.t).at.x - 0.275) < 0.03);
        CHECK(watch.Read(bad.t, bad.tick, bad.pose, bad.distant, 5440) == Reading::Carried);
        CHECK(watch.Read(bad.t, bad.tick, bad.pose, bad.distant, 5450) == bad.after);
        HeadWatch once;
        walked(once);
        CHECK(once.Read(bad.t, bad.tick, bad.pose, bad.distant, 5198) == Reading::Carried);
        CHECK(once.Read({107, 0.5f}, 107, {{0.35, 0, 0}, ahead}, false, 5231) == Reading::Followed);
        CHECK(NearV(once.Drawn({107, 0.5f}).at, {0.325, 0, 0}, 1e-6));
    }
    // With nothing kept there is nothing to carry on from.
    HeadWatch fresh;
    CHECK(fresh.Read({1, 0.5f}, 1, {{70, 0, 0}, ahead}, true, 9000) == Reading::Distant);
    CHECK(fresh.Read({2, 0.5f}, 2, {{1, 0, 0}, ahead}, false, 9033) == Reading::Followed);
}

// In first person a lean back stops at the eye; a lean forward or across the way the head faces is left alone, and
// part way through the swoop, that share of the lean back is taken off.
void ALeanBackStopsAtTheEye() {
    const V3 ahead{0, 0, -1};
    CHECK(NearV(NoLeanBack({0, 0, 8}, ahead, 1), {0, 0, 0}));
    CHECK(NearV(NoLeanBack({10, 5, 3}, ahead, 1), {10, 5, 0}));
    CHECK(NearV(NoLeanBack({20, -10, 0}, ahead, 1), {20, -10, 0}));
    CHECK(NearV(NoLeanBack({0, 0, -30}, ahead, 1), {0, 0, -30}));
    CHECK(NearV(NoLeanBack({4, 0, 8}, ahead, 0.25), {4, 0, 6}));
    CHECK(NearV(NoLeanBack({4, 0, 8}, ahead, 0), {4, 0, 8}));
}

}  // namespace

void TheShippedProfileLoads() {
    const std::wstring dir = L"" UHT_FB_PROFILES;
    const std::string source = profile::Load(dir, L"Dead Space.exe").source;
    CHECK(source.rfind("engine defaults", 0) != 0 && source.find("Dead Space.toml") != std::string::npos);
    CHECK(profile::Load(dir, L"Unknown.exe").source.rfind("engine defaults", 0) == 0);
}

// The flat matrix the game draws a `width` by `height` layout through, as read in rig run h2: w is 100 everywhere.
void Flat(float (&m)[16], double width, double height) {
    std::memset(m, 0, sizeof m);
    m[0] = static_cast<float>(200 / width);
    m[5] = static_cast<float>(-200 / height);
    m[12] = -100;
    m[13] = 100;
    m[14] = 0.994f;
    m[15] = 100;
}

void TheCentreDotIsToldFromTheRestOfTheHud() {
    float m[16];
    Flat(m, 1920, 1080);
    // The persistent dot's block: position (954, 538), pivot (6, 2.5).
    const float dot[3] = {954, 538, 0}, half[3] = {6, 2.5f, 0};
    CHECK(hud::IsCentreMark(m, dot, half));
    const float aside[3] = {950, 538, 0}, above[3] = {954, 530, 0};
    CHECK(!hud::IsCentreMark(m, aside, half) && !hud::IsCentreMark(m, above, half));
    // A whole screen's root, whose pivot is its middle; a banner laid out near the middle; a block with no size.
    const float corner[3] = {0, 0, 0}, whole[3] = {960, 540, 0}, banner[3] = {410, 426, 0}, bannerHalf[3] = {550, 114, 0}, centre[3] = {960, 540, 0};
    CHECK(!hud::IsCentreMark(m, corner, whole) && !hud::IsCentreMark(m, banner, bannerHalf) && !hud::IsCentreMark(m, centre, corner));
    // The same numbers on a screen set in the world, whose depth changes across it.
    m[3] = 0.01f;
    CHECK(!hud::IsCentreMark(m, dot, half));
}

// Where a point in the world is in the picture drawn from `c`, worked out apart from the backend's projection.
hud::Place Seen(const V3& point, const Camera& c, const hud::Picture& picture) {
    const V3 to = point - c.pos;
    const double ahead = nd::Dot(to, c.dir), tanY = std::tan(picture.fovY / 2);
    return {-nd::Dot(to, c.left) / ahead / (tanY * picture.shape), nd::Dot(to, c.up) / ahead / tanY};
}

void TheCentreDotStaysOnTheShotAtEveryShape() {
    float m[16];
    Transform(m, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {2, 3, 4});
    const Camera clean = ReadTransform(m);
    const double fovY = 0.9;
    for (const double shape : {16.0 / 9, 1280.0 / 548, 32.0 / 9})
        for (const auto& [yaw, pitch, roll, across, up] : std::initializer_list<std::array<double, 5>>{
                 {25, 0, 0, 0, 0}, {-25, 0, 0, 0, 0}, {0, 15, 0, 0, 0}, {0, 0, 30, 0, 0}, {20, -10, 15, 0.3, -0.1}, {0, 0, 0, 0.3, 0}})
            for (const double distance : {1.5, 20.0}) {
                Vec3 l;
                Rot r;
                nd::ToShared(clean, l, r);
                r.yaw += yaw;
                r.pitch += pitch;
                r.roll += roll;
                Camera drawn = nd::FromShared(l, r);
                drawn.pos = drawn.pos - clean.left * across + clean.up * up;
                const hud::Place at = hud::MarkShift(clean, drawn, {fovY, shape}, distance);
                const hud::Place seen = Seen(clean.pos + clean.dir * distance, drawn, {fovY, shape});
                CHECK(Near(at.x, seen.x, 1e-9) && Near(at.y, seen.y, 1e-9));
                // Whatever layout the HUD has, the dot's middle lands there.
                for (const double width : {1920.0, 2560.0, 3840.0}) {
                    float flat[16], moved[16];
                    Flat(flat, width, 1080);
                    hud::Moved(flat, at, moved);
                    const double x = width / 2, y = 540, w = x * moved[3] + y * moved[7] + moved[15];
                    CHECK(Near((x * moved[0] + y * moved[4] + moved[12]) / w, at.x, 1e-5) && Near((x * moved[1] + y * moved[5] + moved[13]) / w, at.y, 1e-5));
                }
            }
    // Turned right, the dot goes left; turned up, it goes down.
    Vec3 l;
    Rot r;
    nd::ToShared(clean, l, r);
    r.yaw += 20;
    r.pitch += 10;
    const hud::Place p = hud::MarkShift(clean, nd::FromShared(l, r), {fovY, 16.0 / 9}, 10);
    CHECK(p.x < -0.1 && p.y < -0.1);
    // A lean with nothing hit moves no dot, and an aim behind the view is off the screen.
    Camera leant = clean;
    leant.pos = clean.pos - clean.left * 0.3;
    const hud::Place open = hud::MarkShift(clean, leant, {fovY, 16.0 / 9}, std::numeric_limits<double>::infinity());
    CHECK(Near(open.x, 0, 1e-12) && Near(open.y, 0, 1e-12));
    nd::ToShared(clean, l, r);
    r.yaw += 150;
    CHECK(hud::MarkShift(clean, nd::FromShared(l, r), {fovY, 16.0 / 9}, 10).x > 1);
}

void TheCharactersHeadTurnsAsThePlayersDoes() {
    const V3 ahead{0, 0, -1};
    const auto turned = [&](double yaw, double pitch, double roll, double share) {
        const auto t = HeadTurn(ahead, yaw, pitch, roll, share);
        CHECK(t.has_value());
        return *t;
    };
    // Looking down -Z, the right is +X.
    CHECK(InGame(turned(30, 0, 0, 1), ahead).x > 0.49 && InGame(turned(0, 30, 0, 1), ahead).y > 0.49);
    CHECK(Near(InGame(turned(30, 0, 0, 0.5), ahead).x, std::sin(15 / nd::kDegPerRad), 1e-6));
    // Rolled, the head tilts as the view does for the same pose: the view takes the tracked roll negated
    // (PoseApplier::Compute).
    float m[16];
    Transform(m, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {0, 0, 0});
    for (const double roll : {20.0, -20.0}) {
        Vec3 l;
        Rot r;
        nd::ToShared(ReadTransform(m), l, r);
        r.roll -= roll;
        CHECK(NearV(InGame(turned(0, 0, roll, 1), {0, 1, 0}), nd::FromShared(l, r).up, 1e-6) && NearV(InGame(turned(0, 0, roll, 1), ahead), ahead, 1e-6));
    }
    // The neck takes some of it, and the head ends turned by all of it, whatever the bones above were doing.
    const cu::FQuat4d above = cu::QuatNormalized({0.1, 0.7, -0.2, 0.6});
    const NeckAndHead posed{cu::QuatNormalized({0.2, 0.1, 0, 1}), cu::QuatNormalized({0, -0.3, 0.1, 1})};
    const cu::FQuat4d turn = turned(40, -20, 10, 1);
    const NeckAndHead left = TurnNeckAndHead(above, posed, turn);
    for (const V3& axis : {V3{1, 0, 0}, V3{0, 1, 0}, V3{0, 0, 1}}) {
        const V3 was = InGame(cu::QuatMul(cu::QuatMul(above, posed.neck), posed.head), axis);
        const V3 is = InGame(cu::QuatMul(cu::QuatMul(above, left.neck), left.head), axis);
        CHECK(NearV(is, InGame(turn, was), 1e-6));
    }
    // A face straight up has no heading to turn from.
    CHECK(!HeadTurn({0, 1, 0}, 30, 0, 0, 1));
}

// A pose the game hands over again without posing it anew is turned from the game's own turn, and one it did pose, or
// one kept elsewhere, is taken as it is.
void AHeadIsNotTurnedTwice() {
    const Quat posed{0, 0, 0, 1}, left{0, 0.5f, 0, 0.8660254f}, anew{0.5f, 0, 0, 0.8660254f};
    const Written kept{0x1000, posed, left};
    CHECK(Same(PosedTurn(kept, 0x1000, left), posed));
    CHECK(Same(PosedTurn(kept, 0x1000, anew), anew));
    CHECK(Same(PosedTurn(kept, 0x2000, left), left));
    CHECK(Same(PosedTurn(Written{}, 0x1000, left), left));
}

void OnlyACutsceneIsLiftedByItsSetting() {
    using game_state::Holds;
    using game_state::Playing;
    const auto held = [](Playing playing, bool cutscenes) { return *Holds(playing, cutscenes) != 0; };
    CHECK(!held(Playing::Yes, false) && !held(Playing::Yes, true));
    CHECK(held(Playing::Cutscene, false) && !held(Playing::Cutscene, true));
    CHECK(held(Playing::Dead, false) && held(Playing::Dead, true));
    CHECK(held(Playing::NoCharacter, false) && held(Playing::NoCharacter, true));
}

void AnInputActionsNumberIsItsNamesHash() {
    // As the running game's own table has them (rig run i2, 2026-12-15).
    CHECK(found::InputAction("EIAYaw") == -1921408025 && found::InputAction("EIAPitch") == -754024050);
}

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    Run("ATransformIsReadAsTheCameraItDescribes", ATransformIsReadAsTheCameraItDescribes);
    Run("ATurnRightTurnsTheViewRight", ATurnRightTurnsTheViewRight);
    Run("TheSecondTransformMovesWithTheFirst", TheSecondTransformMovesWithTheFirst);
    Run("TheClockGateHoldsMenusAndLoads", TheClockGateHoldsMenusAndLoads);
    Run("DiscoveryReadsTheShapes", DiscoveryReadsTheShapes);
    Run("DiscoveryFindsTheLightManager", DiscoveryFindsTheLightManager);
    Run("DiscoveryFindsWhatLightsHangFrom", DiscoveryFindsWhatLightsHangFrom);
    Run("ATransformIsALightsParentWhicheverIsMadeFirst", ATransformIsALightsParentWhicheverIsMadeFirst);
    Run("AParentStaysOneWhileAnyLightHangsFromIt", AParentStaysOneWhileAnyLightHangsFromIt);
    Run("AParentIsForgottenWhenItsHandleIsGivenOutAgain", AParentIsForgottenWhenItsHandleIsGivenOutAgain);
    Run("DiscoveryFindsTheNearAndFarPlanes", DiscoveryFindsTheNearAndFarPlanes);
    Run("TheWeaponLightIsToldFromTheWorldsLamps", TheWeaponLightIsToldFromTheWorldsLamps);
    Run("TheWeaponLightTurnsOneAndAHalfTimesTheHead", TheWeaponLightTurnsOneAndAHalfTimesTheHead);
    Run("ABeamHungFromAnotherTransformTurnsWithIt", ABeamHungFromAnotherTransformTurnsWithIt);
    Run("ProfilesNameNoPaths", ProfilesNameNoPaths);
    Run("FirstPersonTakesAnEyeOffsetAndAKey", FirstPersonTakesAnEyeOffsetAndAKey);
    Run("TheEyeIsWhereTheBodyIsDrawn", TheEyeIsWhereTheBodyIsDrawn);
    Run("TheHeadsTicksStartMissAndRunAhead", TheHeadsTicksStartMissAndRunAhead);
    Run("APoseReadBeforeItsTickIsDropped", APoseReadBeforeItsTickIsDropped);
    Run("AFastPlayerIsFollowedFromTheStart", AFastPlayerIsFollowedFromTheStart);
    Run("BadHeadReadingsAreCarriedThenGivenUp", BadHeadReadingsAreCarriedThenGivenUp);
    Run("ALeanBackStopsAtTheEye", ALeanBackStopsAtTheEye);
    Run("ALeansWallDistanceIsTheProfiles", ALeansWallDistanceIsTheProfiles);
    Run("TheCentreDotIsToldFromTheRestOfTheHud", TheCentreDotIsToldFromTheRestOfTheHud);
    Run("TheCentreDotStaysOnTheShotAtEveryShape", TheCentreDotStaysOnTheShotAtEveryShape);
    Run("TheCharactersHeadTurnsAsThePlayersDoes", TheCharactersHeadTurnsAsThePlayersDoes);
    Run("AHeadIsNotTurnedTwice", AHeadIsNotTurnedTwice);
    Run("OnlyACutsceneIsLiftedByItsSetting", OnlyACutsceneIsLiftedByItsSetting);
    Run("AnInputActionsNumberIsItsNamesHash", AnInputActionsNumberIsItsNamesHash);
    Run("TheShippedProfileLoads", TheShippedProfileLoads);
    Run("InstalledBuilds", InstalledBuilds);
    return uht::test::Tally();
}
