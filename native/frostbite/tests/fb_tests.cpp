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
#include "check.h"
#include "discover.h"
#include "fb_math.h"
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

std::vector<std::uint8_t> ShapedLikeDeadSpace(bool secondQueue, bool seventhArg = false) {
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
    CHECK(ThrowsWith(kGame + "[collision]\nradius_cm = 12\n", "has none"));
    CHECK(ThrowsWith(kGame + "[[gate]]\nkind = \"while_true\"\npath = \"pawn.dead\"\nreason = \"dead\"\n", "reads nothing by name"));
    CHECK(ThrowsWith(kGame + "[ads]\naiming = \"pawn.aiming\"\n", "reads nothing by name"));
    CHECK(ThrowsWith(kGame + "[absent]\nswoop = \"x\"\n", "is not a feature [absent] can name here"));
    CHECK(ThrowsWith(kGame + "[first_person]\n[absent]\nfirst-person = \"none\"\n", "give one or the other"));
    CHECK(ThrowsWith("schema = 1\n[game]\nname = \"X\"\nexe = \"x.exe\"\nengine = \"unreal\"\n", "this is the frostbite backend"));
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
     {0xC0, 0xD8}},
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
        bool known = false;
        for (const Build& b : kBuilds) {
            if (b.timeDateStamp != nt->FileHeader.TimeDateStamp) continue;
            known = true;
            const found::Found& e = b.expected;
            CHECK(f.queueCall == e.queueCall && f.setupView == e.setupView && f.blockBytes == e.blockBytes && f.secondTransform == e.secondTransform);
            CHECK(f.descFovY == e.descFovY && f.fovSetter == e.fovSetter && f.clock == e.clock && f.setupCallers == e.setupCallers);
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

// The eye is followed through head readings that are of the frame drawn or of the one after, by turns.
void TheEyeWalksEvenlyThroughReadingsAFrameAhead() {
    constexpr double frameMs = 1000.0 / 60, walk = 1.5 / 1000;  // metres a millisecond
    Followed f{};
    double lastAt = 0, leastStep = 1, mostStep = 0, leastLead = 1, mostLead = -1;
    for (int i = 0; i < 600; ++i) {
        const double drawn = walk * frameMs * i;
        const double reading = drawn + (i % 2 ? walk * frameMs : 0);
        f = Follow(f, {0, 0, reading}, i ? frameMs : 0, 30);
        if (i >= 300) {
            leastStep = std::fmin(leastStep, f.at.z - lastAt);
            mostStep = std::fmax(mostStep, f.at.z - lastAt);
            leastLead = std::fmin(leastLead, f.at.z - drawn);
            mostLead = std::fmax(mostLead, f.at.z - drawn);
        }
        lastAt = f.at.z;
    }
    // Read straight, the eye would step 0 and 5 cm by turns; followed, it steps 1.9 to 3.1 cm, about half a frame's
    // walk ahead of the frame drawn, with no lag behind it.
    CHECK(leastStep > 0.018 && mostStep < 0.032);
    CHECK(leastLead > 0.009 && mostLead < 0.016);
    // A steady walk read evenly is followed onto it, and a still head stays where it is.
    Followed even{};
    for (int i = 0; i < 600; ++i) even = Follow(even, {walk * frameMs * i, 0, 0}, i ? frameMs : 0, 30);
    CHECK(Near(even.at.x, walk * frameMs * 599, 1e-6));
    Followed still{{1, 2, 3}, {}};
    for (int i = 0; i < 10; ++i) still = Follow(still, {1, 2, 3}, frameMs, 30);
    CHECK(NearV(still.at, {1, 2, 3}, 1e-12) && NearV(still.velocity, {0, 0, 0}, 1e-12));
    // A second reading in the same instant changes nothing.
    const Followed again = Follow(still, {5, 5, 5}, 0, 30);
    CHECK(NearV(again.at, still.at, 1e-15) && NearV(again.velocity, still.velocity, 1e-15));
}

// The eye steps by the smoothed time between readings, so a head walking a frame's step each reading is followed evenly
// however unevenly the job threads' calls come.
void TheEyeStepsByTheFrameNotTheCallsClock() {
    constexpr double frameMs = 1000.0 / 60, walk = 1.5 / 1000;
    Followed byGap{}, byFrame{};
    double smoothed = 0, lastGap = 0, lastFrame = 0, gapSpread = 0, frameSpread = 0;
    for (int i = 0; i < 600; ++i) {
        const double gap = frameMs + ((i * 7919) % 9 - 4);  // the call lands up to 4 ms either side of the frame
        const V3 reading{0, 0, walk * frameMs * i};
        if (i) smoothed = NextFrameMs(smoothed, gap);
        byGap = Follow(byGap, reading, i ? gap : 0, 30);
        byFrame = Follow(byFrame, reading, i ? StepMs(smoothed, gap) : 0, 30);
        if (i >= 300) {
            gapSpread = std::fmax(gapSpread, std::fabs(byGap.at.z - lastGap - walk * frameMs));
            frameSpread = std::fmax(frameSpread, std::fabs(byFrame.at.z - lastFrame - walk * frameMs));
        }
        lastGap = byGap.at.z;
        lastFrame = byFrame.at.z;
    }
    // Followed over each call's own gap, the eye's step strays from the walk's by millimetres; by the smoothed frame,
    // by a fraction of one.
    CHECK(gapSpread > 0.005);
    CHECK(frameSpread < 0.001 && frameSpread < gapSpread / 5);
    CHECK(Near(smoothed, frameMs, 0.5));
    // The first gap is taken within 20 to 250 frames a second; later ones move the smoothed time a tenth of the way,
    // and no more than to half or twice it.
    CHECK(Near(NextFrameMs(0, 1), kFirstFrameMs, 1e-12) && Near(NextFrameMs(0, 500), kLastFrameMs, 1e-12));
    CHECK(Near(NextFrameMs(16, 20), 16.4, 1e-12));
    CHECK(Near(NextFrameMs(16, 200), 17.6, 1e-12) && Near(NextFrameMs(16, 0), 15.2, 1e-12));
    // A gap steps the whole number of frames nearest it.
    CHECK(Near(StepMs(16, 20), 16, 1e-12) && Near(StepMs(16, 11), 16, 1e-12) && Near(StepMs(16, 33), 32, 1e-12));
    CHECK(Near(StepMs(16, 100), 96, 1e-12) && StepMs(16, 2) == 0);
}

// A frame the game takes three frames' time over moves the head three frames' walk, and the eye stays on the walk
// through it, where stepping one smoothed frame would leave it centimetres behind.
void TheEyeKeepsUpThroughAHitch() {
    constexpr double frameMs = 1000.0 / 60, walk = 1.5 / 1000;
    Followed byStep{}, byOne{};
    double smoothed = 0, gameMs = 0, worstStep = 0, worstOne = 0;
    for (int i = 0; i < 300; ++i) {
        const double gap = i == 200 ? frameMs * 3 : frameMs;
        gameMs += i ? gap : 0;
        const V3 reading{0, 0, walk * gameMs};
        if (i) smoothed = NextFrameMs(smoothed, gap);
        byStep = Follow(byStep, reading, i ? StepMs(smoothed, gap) : 0, 30);
        byOne = Follow(byOne, reading, i ? smoothed : 0, 30);
        if (i >= 200) {
            worstStep = std::fmax(worstStep, std::fabs(byStep.at.z - reading.z));
            worstOne = std::fmax(worstOne, std::fabs(byOne.at.z - reading.z));
        }
    }
    CHECK(worstStep < 0.002);
    CHECK(worstOne > 0.01);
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

#ifdef UHT_PRERELEASE_PROFILES_DIR
#include "fb_tests.prerelease.inc"
#endif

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
    Run("TheEyeWalksEvenlyThroughReadingsAFrameAhead", TheEyeWalksEvenlyThroughReadingsAFrameAhead);
    Run("TheEyeStepsByTheFrameNotTheCallsClock", TheEyeStepsByTheFrameNotTheCallsClock);
    Run("TheEyeKeepsUpThroughAHitch", TheEyeKeepsUpThroughAHitch);
    Run("ALeanBackStopsAtTheEye", ALeanBackStopsAtTheEye);
    Run("InstalledBuilds", InstalledBuilds);
#ifdef UHT_PRERELEASE_PROFILES_DIR
    uht::test::Run("PrereleaseTests", [] { PrereleaseTests(); });
#endif
    return uht::test::Tally();
}
