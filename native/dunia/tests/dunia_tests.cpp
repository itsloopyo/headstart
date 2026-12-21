// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include <Windows.h>

#include "check.h"
#include "dunia_discovery.h"
#include "dunia_eye_tracker.h"
#include "dunia_frame.h"
#include "dunia_lean_answer.h"
#include "dunia_magma_discovery.h"
#include "dunia_magma_place.h"
#include "dunia_pawn_camera_discovery.h"
#include "dunia_profile.h"
#include "dunia_ray_discovery.h"
#include "dunia_reticle_discovery.h"
#include "dunia_reticle_math.h"
#include "dunia_sights_discovery.h"
#include "dunia_state_discovery.h"
#include "dunia_update.h"
#include "dunia_vehicle_camera_discovery.h"
#include "dunia_vehicle_lean.h"
#include "dunia_view_frame.h"
#include "dunia_weapon_view.h"
#include "pose.h"
#include "../../common/tests/profile_dirs.h"

namespace {

using namespace uht;
using test::Near;
using test::Throws;
using Bytes = std::vector<std::uint8_t>;

// A module standing in for a game's: code filled with int3, then data. Each
// function is its own unwind entry.
class Image final : public cameraunlock::memory::Memory, public cameraunlock::memory::CodeMap {
public:
    static constexpr std::uintptr_t kBase = 0x180000000ull;
    static constexpr std::size_t kCode = 0x4000, kData = 0x1000;

    // `base`: below 4 GB for a 32-bit module, whose code holds absolute
    // addresses 32 bits wide; such a module keeps the last 0x100 bytes of its
    // data read-only, as constant data (a vtable).
    explicit Image(std::uintptr_t base = kBase) : bytes_(kCode + kData, 0xCC), base_(base), cursor_(base + 0x10) {
        module.base = base_;
        module.end = base_ + bytes_.size();
        module.code.push_back({base_, base_ + kCode});
        if (base_ < 0x100000000ull) {
            module.writable.push_back({base_ + kCode, base_ + bytes_.size() - 0x100});
            module.readonly.push_back({base_ + bytes_.size() - 0x100, base_ + bytes_.size()});
        } else {
            module.writable.push_back({base_ + kCode, base_ + bytes_.size()});
        }
    }

    bool Read(std::uintptr_t addr, void* out, std::size_t size) const override {
        if (addr < base_ || addr + size > base_ + bytes_.size()) return false;
        std::memcpy(out, bytes_.data() + (addr - base_), size);
        return true;
    }

    // Where the next function will go.
    std::uintptr_t Next() const { return cursor_; }

    // A function at the next 16-byte boundary, int3 padding before it.
    std::uintptr_t Function(const Bytes& body) {
        const std::uintptr_t at = cursor_;
        std::memcpy(bytes_.data() + (at - base_), body.data(), body.size());
        cursor_ += (body.size() + 15 + 16) & ~std::size_t{15};
        functions_.push_back({at, at + body.size()});
        return at;
    }

    cameraunlock::memory::Range PartAt(std::uintptr_t at) const override {
        for (const cameraunlock::memory::Range& r : functions_)
            if (at >= r.begin && at < r.end) return r;
        return {};
    }
    std::uintptr_t RootOf(std::uintptr_t at) const override { return PartAt(at).begin; }
    std::vector<cameraunlock::memory::Range> Parts(std::uintptr_t root) const override {
        for (const cameraunlock::memory::Range& r : functions_)
            if (r.begin == root) return {r};
        return {};
    }

    void Put(std::uintptr_t at, const Bytes& b) { std::memcpy(bytes_.data() + (at - base_), b.data(), b.size()); }

    cameraunlock::memory::ModuleMap module;

private:
    Bytes bytes_;
    std::uintptr_t base_;
    std::uintptr_t cursor_;
    std::vector<cameraunlock::memory::Range> functions_;
};

Bytes Cat(std::initializer_list<Bytes> parts) {
    Bytes out;
    for (const Bytes& p : parts) out.insert(out.end(), p.begin(), p.end());
    return out;
}

Bytes Disp32(std::uint32_t v) { return {std::uint8_t(v), std::uint8_t(v >> 8), std::uint8_t(v >> 16), std::uint8_t(v >> 24)}; }

const Bytes kCall = {0xE8, 0, 0, 0, 0};
const Bytes kAnchor = {
    0x0F, 0x95, 0xC0,  // setne al
    0x89, 0x42, 0x20,  // mov [rdx+0x20], eax
};

// The two builder shapes below are written by hand from what ReadBuilder
// reads: the copies of the two arguments, the kind's compare and the anchor,
// the eye's load and its store, the writes that drop a register, and the two
// leas handed to a setter, a leaf after the builder's ret that reads the
// vector it is given. They hold nothing else.

// `body` with `setter` laid out after it, each `call` (E8 00 00 00 00) in it
// sent there.
Bytes WithLeaf(Bytes body, const Bytes& leaf) {
    const std::size_t leafAt = body.size();
    for (std::size_t i = 0; i + 5 <= leafAt; ++i) {
        if (!std::equal(kCall.begin(), kCall.end(), body.begin() + static_cast<std::ptrdiff_t>(i))) continue;
        const Bytes rel = Disp32(static_cast<std::uint32_t>(leafAt - (i + 5)));
        std::copy(rel.begin(), rel.end(), body.begin() + static_cast<std::ptrdiff_t>(i + 1));
        i += 4;
    }
    body.insert(body.end(), leaf.begin(), leaf.end());
    return body;
}
const Bytes kSetter = {0xF2, 0x0F, 0x10, 0x02,  // movsd xmm0, [rdx]
                       0x8B, 0x42, 0x08,        // mov eax, [rdx+8]
                       0xC3};                   // ret

// The Far Cry 6 layout: the source camera kept in rdi, the render camera in
// rbx, the eye copied as a qword through xmm0.
Bytes Fc6Shape(std::uint32_t eye, std::uint32_t fwd, std::uint32_t up) {
    return WithLeaf(Cat({{0x33, 0xC0},                                      // xor eax, eax
                         {0x48, 0x8B, 0xDA},                                // mov rbx, rdx
                         {0x39, 0x01},                                      // cmp [rcx], eax
                         {0x48, 0x8B, 0xF9},                                // mov rdi, rcx
                         kAnchor,
                         {0xF2, 0x0F, 0x10, 0x81}, Disp32(eye),             // movsd xmm0, [rcx+eye]
                         {0xF2, 0x0F, 0x11, 0x82, 0xF0, 0x01, 0x00, 0x00},  // movsd [rdx+0x1f0], xmm0
                         {0x48, 0x8B, 0xCB},                                // mov rcx, rbx
                         {0x33, 0xD2},                                      // xor edx, edx
                         {0x48, 0x8D, 0x97}, Disp32(fwd),                   // lea rdx, [rdi+fwd]
                         {0x48, 0x8B, 0xCB},                                // mov rcx, rbx
                         kCall,                                             // call setter
                         {0x48, 0x8D, 0x97}, Disp32(up),                    // lea rdx, [rdi+up]
                         {0x48, 0x8B, 0xCB},                                // mov rcx, rbx
                         kCall,                                             // call setter
                         {0xC3}}),                                          // ret
                    kSetter);
}
// How many bytes of Fc6Shape come before its anchor.
constexpr std::ptrdiff_t kFc6BeforeAnchor = 10;

// The Far Cry 4 layout: rdi the render camera, rbx the source, the eye copied
// a dword at a time through eax with an unrelated instruction in between.
Bytes Fc4Shape(std::uint8_t eye, std::uint8_t fwd, std::uint8_t up) {
    return WithLeaf(Cat({{0x33, 0xC0},                          // xor eax, eax
                         {0x48, 0x8B, 0xFA},                    // mov rdi, rdx
                         {0x39, 0x01},                          // cmp [rcx], eax
                         {0x48, 0x8B, 0xD9},                    // mov rbx, rcx
                         kAnchor,
                         {0x8B, 0x43, eye},                     // mov eax, [rbx+eye]
                         {0x33, 0xD2},                          // xor edx, edx
                         {0x89, 0x87, 0xF0, 0x01, 0x00, 0x00},  // mov [rdi+0x1f0], eax
                         {0x48, 0x8D, 0x53, fwd},               // lea rdx, [rbx+fwd]
                         {0x48, 0x8B, 0xCF},                    // mov rcx, rdi
                         kCall,                                 // call setter
                         {0x48, 0x8D, 0x53, up},                // lea rdx, [rbx+up]
                         {0x48, 0x8B, 0xCF},                    // mov rcx, rdi
                         kCall,                                 // call setter
                         {0xC3}}),                              // ret
                    kSetter);
}

void Discovery() {
    {
        Image img;
        const std::uintptr_t at = img.Function(Fc6Shape(0x74, 0x8c, 0x98));
        const dunia::Result r = dunia::Discover(img, img.module);
        CHECK(r.found && r.found->builder == at && r.found->layout.eye == 0x74);
        CHECK(r.found && r.found->layout.kind == 0 && r.found->layout.size() == 0xa4);
    }
    {
        Image img;
        const std::uintptr_t at = img.Function(Fc4Shape(0x4c, 0x64, 0x70));
        const dunia::Result r = dunia::Discover(img, img.module);
        CHECK(r.found && r.found->builder == at && r.found->layout.eye == 0x4c);
        CHECK(r.found && r.found->layout.forward() == 0x64 && r.found->layout.up() == 0x70 && r.found->layout.size() == 0x7c);
    }
    {
        // The kind is the field the compare before setne reads, and the copy
        // reaches past what a getter handed the source camera reads.
        Image img;
        Bytes body = Fc6Shape(0x74, 0x8c, 0x98);
        body[kFc6BeforeAnchor - 4] = 0x41;  // cmp [rcx+8], eax
        body.insert(body.begin() + kFc6BeforeAnchor - 3, 0x08);
        const Bytes getter = {0xF3, 0x0F, 0x10, 0x81, 0xC0, 0x00, 0x00, 0x00,  // movss xmm0, [rcx+0xc0]
                              0xC3};                                          // ret
        const std::uintptr_t getterAt = img.Function(getter);
        const std::uintptr_t at = img.Next();
        // mov rcx, rdi; call getter, after the eye's store and before the
        // setter calls, which keep their way to the setter.
        const Bytes eyeStore = {0xF2, 0x0F, 0x11, 0x82};
        const auto after = std::search(body.begin(), body.end(), eyeStore.begin(), eyeStore.end()) + 8;
        const std::size_t callAt = static_cast<std::size_t>(after - body.begin()) + 3;
        body.insert(after, {0x48, 0x8B, 0xCF});
        const Bytes call = Cat({{0xE8}, Disp32(static_cast<std::uint32_t>(getterAt - (at + callAt + 5)))});
        body.insert(body.begin() + static_cast<std::ptrdiff_t>(callAt), call.begin(), call.end());
        img.Function(body);
        const dunia::Result r = dunia::Discover(img, img.module);
        CHECK(r.found && r.found->builder == at && r.found->layout.kind == 8 && r.found->layout.size() == 0xc4);
        // A getter that is no leaf may read anything: nothing is found.
        img.Put(getterAt + 8, {0xE8, 0, 0, 0, 0});  // call
        CHECK(!dunia::Discover(img, img.module).found);
    }
    {
        // Three-byte opcodes, which hde64 does not decode, are walked over:
        // Far Cry 6's builder blends with blendvps.
        Image img;
        Bytes body = Fc6Shape(0x74, 0x8c, 0x98);
        const Bytes eyeStore = {0xF2, 0x0F, 0x11, 0x82};
        const auto after = std::search(body.begin(), body.end(), eyeStore.begin(), eyeStore.end()) + 8;
        body.insert(after, {0x66, 0x0F, 0x38, 0x14, 0xD9,                // blendvps xmm3, xmm1
                            0x66, 0x0F, 0x3A, 0x0C, 0x87, 0xA0, 0x00, 0x00, 0x00, 0x01});  // blendps xmm0, [rdi+0xa0], 1
        const std::uintptr_t at = img.Function(body);
        const dunia::Result r = dunia::Discover(img, img.module);
        CHECK(r.found && r.found->builder == at && r.found->layout.size() == 0xb0);
    }
    // Fc6Shape with `extra` after the eye's store, before the setter calls.
    const auto fc6With = [](const Bytes& extra) {
        Bytes body = Fc6Shape(0x74, 0x8c, 0x98);
        const Bytes eyeStore = {0xF2, 0x0F, 0x11, 0x82};
        const auto after = std::search(body.begin(), body.end(), eyeStore.begin(), eyeStore.end()) + 8;
        body.insert(after, extra.begin(), extra.end());
        return body;
    };
    const Bytes readC0 = {0xF3, 0x0F, 0x10, 0x87, 0xC0, 0x00, 0x00, 0x00};  // movss xmm0, [rdi+0xc0]
    {
        // A read on one side of a branch counts, and a test of al leaves rdi the source.
        Image img;
        const std::uintptr_t at = img.Function(fc6With(Cat({{0xA8, 0x01,    // test al, 1
                                                              0x74, 0x08},  // je +8
                                                             readC0})));
        const dunia::Result r = dunia::Discover(img, img.module);
        CHECK(r.found && r.found->builder == at && r.found->layout.size() == 0xc4);
    }
    {
        // An early ret jumped over does not end the walk.
        Image img;
        const std::uintptr_t at = img.Function(fc6With(Cat({{0x74, 0x01,  // je +1
                                                              0xC3},       // ret
                                                             readC0})));
        const dunia::Result r = dunia::Discover(img, img.module);
        CHECK(r.found && r.found->builder == at && r.found->layout.size() == 0xc4);
    }
    {
        // add rdi, 8 moves the source pointer along.
        Image img;
        const std::uintptr_t at = img.Function(fc6With({0x48, 0x83, 0xC7, 0x08}));
        const dunia::Result r = dunia::Discover(img, img.module);
        CHECK(r.found && r.found->builder == at && r.found->layout.forward() == 0x94 && r.found->layout.size() == 0xac);
    }
    {
        // An indexed read through the source has no size known here; nor has
        // the source worked into another register.
        Image img;
        img.Function(fc6With({0xF3, 0x0F, 0x10, 0x04, 0x87}));  // movss xmm0, [rdi+rax*4]
        CHECK(!dunia::Discover(img, img.module).found);
        Image other;
        other.Function(fc6With({0x48, 0x03, 0xC7}));  // add rax, rdi
        CHECK(!dunia::Discover(other, other.module).found);
    }
    {
        // An instruction setting the flags between the compare and setne
        // leaves setne no compare of the source to read.
        Image img;
        Bytes body = Fc4Shape(0x4c, 0x64, 0x70);
        const auto anchor = std::search(body.begin(), body.end(), kAnchor.begin(), kAnchor.end());
        body.insert(anchor, {0x83, 0xC0, 0x01});  // add eax, 1
        img.Function(body);
        CHECK(!dunia::Discover(img, img.module).found);
    }
    {
        // The source camera stored to memory is not the shape.
        Image img;
        Bytes body = Fc4Shape(0x4c, 0x64, 0x70);
        const Bytes rdiSetup = {0x48, 0x8B, 0xFA};
        const auto it = std::search(body.begin(), body.end(), rdiSetup.begin(), rdiSetup.end());
        body.insert(it + 3, {0x48, 0x89, 0x4C, 0x24, 0x08});  // mov [rsp+8], rcx
        img.Function(body);
        CHECK(!dunia::Discover(img, img.module).found);
    }
    {
        // The New Dawn layout: setne written with reg field 2 (0F 95 D0), and
        // the function laid out after a multi-byte nop that follows data, not
        // int3s.
        Image img;
        Bytes body = Fc6Shape(0x74, 0x8c, 0x98);
        const auto anchor = std::search(body.begin(), body.end(), kAnchor.begin(), kAnchor.end());
        anchor[2] = 0xD0;
        const std::uintptr_t at = img.Function(body);
        img.Put(at - 16, {0x01, 0x02, 0x03,                                                                // three made-up bytes for the data
                          0x66, 0x66, 0x66, 0x66, 0x2E, 0x0F, 0x1F, 0x84, 0x00, 0x00, 0x00, 0x00, 0x00});  // nop word cs:[rax+rax*1+0]
        const dunia::Result r = dunia::Discover(img, img.module);
        CHECK(r.found && r.found->builder == at && r.found->layout.eye == 0x74);
        // A setne of another register is not the anchor.
        img.Put(at + static_cast<std::uintptr_t>(anchor - body.begin()) + 2, {0xC1});
        CHECK(!dunia::Discover(img, img.module).found);
    }
    {
        // int3 filler further back than the nop: an earlier function whose
        // bytes decode straight through the nop to the anchor. The start is
        // the one after the nop, the closer one.
        Image img;
        img.Function({0xC3});  // ret
        const std::uintptr_t at = img.Function(Fc6Shape(0x74, 0x8c, 0x98));
        img.Put(at - 16, {0x48, 0x89, 0xC8,                                   // mov rax, rcx
                          0x48, 0x89, 0xC8,                                   // mov rax, rcx
                          0x90,                                               // nop
                          0x66, 0x0F, 0x1F, 0x84, 0x00, 0x00, 0x00, 0x00, 0x00});  // nop word [rax+rax*1+0]
        const dunia::Result r = dunia::Discover(img, img.module);
        CHECK(r.found && r.found->builder == at && r.found->layout.eye == 0x74);
    }
    {
        // A prologue instruction ending in 0x90 just before a 16-byte
        // boundary inside the function (lea rbp, [rsp-0x70]) reads like a nop
        // before a start. From there the source camera's copy into rdi is
        // missed and the shape fails, so the start after the int3s is taken.
        Image img;
        const Bytes shape = Fc6Shape(0x74, 0x8c, 0x98);
        Bytes body = {0x48, 0x8B, 0xF9,                    // mov rdi, rcx
                      0x0F, 0x1F, 0x44, 0x00, 0x00,        // nop dword [rax+rax*1+0]
                      0x48, 0x8B, 0xDA,                    // mov rbx, rdx
                      0x48, 0x8D, 0x6C, 0x24, 0x90,        // lea rbp, [rsp-0x70]
                      0x33, 0xC0,                          // xor eax, eax
                      0x39, 0x01};                         // cmp [rcx], eax
        body.insert(body.end(), shape.begin() + kFc6BeforeAnchor, shape.end());
        const std::uintptr_t at = img.Function(body);
        CHECK(dunia::StartAfterNopBefore(img, at + 20, 0x100) == at + 16);
        const dunia::Result r = dunia::Discover(img, img.module);
        CHECK(r.found && r.found->builder == at && r.found->layout.eye == 0x74);
    }
    {
        // The anchor with forward and up somewhere else is not the builder.
        Image img;
        img.Function(Fc6Shape(0x74, 0x90, 0x98));
        img.Function(Fc6Shape(0x74, 0x8c, 0x9c));
        const dunia::Result r = dunia::Discover(img, img.module);
        CHECK(!r.found && r.why.find("none with its shape") != std::string::npos);
    }
    {
        // The builder among a decoy is found; two builders are refused.
        Image img;
        img.Function(Fc6Shape(0x74, 0x90, 0x98));
        const std::uintptr_t at = img.Function(Fc4Shape(0x4c, 0x64, 0x70));
        CHECK(dunia::Discover(img, img.module).found && dunia::Discover(img, img.module).found->builder == at);
        img.Function(Fc6Shape(0x74, 0x8c, 0x98));
        const dunia::Result two = dunia::Discover(img, img.module);
        CHECK(!two.found && two.why.find("2 functions") != std::string::npos);
    }
    {
        // An eye store before any load from the source camera is not the shape.
        Image img;
        Bytes body = Fc4Shape(0x4c, 0x64, 0x70);
        const Bytes load = {0x8B, 0x43, 0x4C};
        const auto it = std::search(body.begin(), body.end(), load.begin(), load.end());
        std::fill(it, it + 3, std::uint8_t{0x90});
        img.Function(body);
        CHECK(!dunia::Discover(img, img.module).found);
    }
    {
        // No padding within reach before the anchor: no function start, nothing found.
        Image img;
        Bytes body(0x120, 0x90);
        body.insert(body.end(), kAnchor.begin(), kAnchor.end());
        body.push_back(0xC3);
        img.Function(body);
        CHECK(!dunia::Discover(img, img.module).found);
    }
    {
        // A code range whose second page does not read: the builder in the first page, the
        // last that reads, is still found.
        Image img;
        img.Function(Bytes(0x3FF0, 0xCC));
        const std::uintptr_t at = img.Function(Fc6Shape(0x74, 0x8c, 0x98));
        CHECK(at == Image::kBase + Image::kCode + 0x10);
        img.module.code = {{Image::kBase + Image::kCode, Image::kBase + Image::kCode + 0x2000}};
        const dunia::Result r = dunia::Discover(img, img.module);
        CHECK(r.found && r.found->builder == at);
    }
    {
        // A 10-byte nop before the function instead of int3s. The start is
        // found from an instruction in it.
        Image img;
        const Bytes body = {0x48, 0x89, 0x5C, 0x24, 0x10,               // mov [rsp+0x10], rbx
                            0x57,                                       // push rdi
                            0x48, 0x83, 0xEC, 0x60,                     // sub rsp, 0x60
                            0x48, 0x8B, 0x9B, 0x80, 0x0A, 0x00, 0x00};  // mov rbx, [rbx+0xa80]
        const std::uintptr_t start = img.Function(body);
        CHECK(dunia::StartAfterNopBefore(img, start + 10, 0x100) == 0);
        img.Put(start - 10, {0x66, 0x2E, 0x0F, 0x1F, 0x84, 0x00, 0x00, 0x00, 0x00, 0x00});  // nop word cs:[rax+rax*1+0]
        CHECK(dunia::StartAfterNopBefore(img, start + 10, 0x100) == start);
        // Not from inside an instruction, nor from the start itself.
        CHECK(dunia::StartAfterNopBefore(img, start + 11, 0x100) == 0);
        CHECK(dunia::StartAfterNopBefore(img, start, 0x100) == 0);
    }
}

// The 32-bit builds' builder, cdecl with its arguments on the stack. The three
// shapes below are written by hand from what ReadBuilderX86 reads, which
// follows the stack and the frame to tell the arguments apart.
// The Far Cry 3 Blood Dragon layout: an ebp frame, the source camera in esi
// from the first argument, the render camera in edi from the second, a float
// viewport from the third.
Bytes Fc3Shape(std::uint8_t eye, std::uint8_t fwd, std::uint8_t up, std::uint8_t fov) {
    return Cat({{0x55},                          // push ebp
                {0x8B, 0xEC},                    // mov ebp, esp
                {0x56},                          // push esi
                {0x8B, 0x75, 0x08},              // mov esi, [ebp+8]
                {0x33, 0xC0},                    // xor eax, eax
                {0x39, 0x06},                    // cmp [esi], eax
                {0x57},                          // push edi
                {0x8B, 0x7D, 0x0C},              // mov edi, [ebp+0xc]
                {0x0F, 0x95, 0xC0},              // setne al
                {0x51},                          // push ecx
                {0x51},                          // push ecx
                {0x89, 0x47, 0x20},              // mov [edi+0x20], eax
                {0x8B, 0x45, 0x10},              // mov eax, [ebp+0x10]
                {0xF3, 0x0F, 0x10, 0x00},        // movss xmm0, [eax]
                {0xF3, 0x0F, 0x5E, 0x40, 0x04},  // divss xmm0, [eax+4]
                {0xF3, 0x0F, 0x10, 0x4E, 0x30},  // movss xmm1, [esi+0x30]: a source float loaded before the leas, which is not the FOV
                kCall,                                 // call
                {0xD9, 0x46, eye},                     // fld [esi+eye]
                {0x59},                                // pop ecx
                {0xD9, 0x9F, 0xF0, 0x01, 0x00, 0x00},  // fstp [edi+0x1f0]
                {0x59},                                // pop ecx
                {0x8B, 0xCF},                          // mov ecx, edi
                kCall,                                 // call
                {0x8D, 0x46, fwd},                     // lea eax, [esi+fwd]
                {0x50},                                // push eax
                {0x8B, 0xCF},                          // mov ecx, edi
                kCall,                                 // call
                {0x8D, 0x46, up},                      // lea eax, [esi+up]
                {0x50},                                // push eax
                {0x8B, 0xCF},                          // mov ecx, edi
                kCall,                                 // call
                {0xF3, 0x0F, 0x10, 0x46, fov},         // movss xmm0, [esi+fov]
                {0x8B, 0xCF},                          // mov ecx, edi
                kCall,                                 // call
                {0x8B, 0xCF},                          // mov ecx, edi
                {0x5F},                                // pop edi
                {0x5E},                                // pop esi
                {0x5D},                                // pop ebp
                {0xE9, 0, 0, 0, 0}});                  // jmp (the render camera's rebuild)
}

// The Far Cry 2 layout of the builder that draws through a float viewport: no
// frame, arguments read through esp, the render camera second.
Bytes Fc2Shape(std::uint8_t eye, std::uint8_t fwd, std::uint8_t up, std::uint8_t fov) {
    return Cat({{0x56},                          // push esi
                {0x8B, 0x74, 0x24, 0x0C},        // mov esi, [esp+0xc]: the second argument
                {0x33, 0xC0},                    // xor eax, eax
                {0x57},                          // push edi
                {0x8B, 0x7C, 0x24, 0x0C},        // mov edi, [esp+0xc]: the first
                {0x39, 0x07},                    // cmp [edi], eax
                {0x6A, 0x00},                    // push 0
                {0x0F, 0x95, 0xC0},              // setne al
                {0x8B, 0xCE},                    // mov ecx, esi
                {0x89, 0x46, 0x20},              // mov [esi+0x20], eax
                {0xD9, 0x47, eye},               // fld [edi+eye]
                {0x8B, 0x44, 0x24, 0x18},        // mov eax, [esp+0x18]: the third
                {0xF3, 0x0F, 0x10, 0x00},        // movss xmm0, [eax]
                {0xF3, 0x0F, 0x5E, 0x40, 0x04},  // divss xmm0, [eax+4]
                {0xD9, 0x9E, 0xF0, 0x01, 0x00, 0x00},  // fstp [esi+0x1f0]
                kCall,                                 // call
                {0x8D, 0x4F, fwd},                     // lea ecx, [edi+fwd]
                {0x51},                                // push ecx
                {0x8B, 0xCE},                          // mov ecx, esi
                kCall,                                 // call
                {0x8D, 0x57, up},                      // lea edx, [edi+up]
                {0x52},                                // push edx
                {0x8B, 0xCE},                          // mov ecx, esi
                kCall,                                 // call
                {0xF3, 0x0F, 0x10, 0x47, fov},         // movss xmm0, [edi+fov]
                kCall,                                 // call
                {0x5F},                                // pop edi
                {0x5E},                                // pop esi
                {0x8B, 0xCE},                          // mov ecx, esi
                {0xE9, 0, 0, 0, 0}});                  // jmp
}

// The Far Cry 2 layout of the other builder: the render camera first, the
// source second with its kind at +4, and the viewport in whole pixels.
Bytes Fc2IntShape(std::uint8_t eye, std::uint8_t fwd, std::uint8_t up, std::uint8_t fov) {
    return Cat({{0x56},                          // push esi
                {0x8B, 0x74, 0x24, 0x08},        // mov esi, [esp+8]: the first argument
                {0x33, 0xC0},                    // xor eax, eax
                {0x57},                          // push edi
                {0x8B, 0x7C, 0x24, 0x10},        // mov edi, [esp+0x10]: the second
                {0x39, 0x47, 0x04},              // cmp [edi+4], eax
                {0x6A, 0x00},                    // push 0
                {0x0F, 0x95, 0xC0},              // setne al
                {0x8B, 0xCE},                    // mov ecx, esi
                {0x89, 0x46, 0x20},              // mov [esi+0x20], eax
                {0xD9, 0x47, eye},               // fld [edi+eye]
                {0x8B, 0x44, 0x24, 0x18},        // mov eax, [esp+0x18]: the third
                {0xF3, 0x0F, 0x2A, 0x00},        // cvtsi2ss xmm0, [eax]
                {0xF3, 0x0F, 0x2A, 0x48, 0x04},  // cvtsi2ss xmm1, [eax+4]
                {0xD9, 0x9E, 0xF0, 0x01, 0x00, 0x00},  // fstp [esi+0x1f0]
                kCall,                                 // call
                {0x8D, 0x4F, fwd},                     // lea ecx, [edi+fwd]
                {0x51},                                // push ecx
                {0x8B, 0xCE},                          // mov ecx, esi
                kCall,                                 // call
                {0x8D, 0x57, up},                      // lea edx, [edi+up]
                {0x52},                                // push edx
                {0x8B, 0xCE},                          // mov ecx, esi
                kCall,                                 // call
                {0xF3, 0x0F, 0x10, 0x47, fov},         // movss xmm0, [edi+fov]
                kCall,                                 // call
                {0x5F},                                // pop edi
                {0x5E},                                // pop esi
                {0xC3}});                              // ret
}

// A 32-bit function that calls `target` and clears `clear` bytes of
// arguments after it (0: leaves them, as a call to a callee-pop function does).
std::uintptr_t CallerX86(Image& img, std::uintptr_t target, std::uint8_t clear = 0x14) {
    const std::uintptr_t at = img.Next();
    Bytes body = Cat({{0xE8}, Disp32(static_cast<std::uint32_t>(target - (at + 5)))});  // call target
    if (clear) body = Cat({body, {0x83, 0xC4, clear}});  // add esp, clear
    body.push_back(0xC3);                                // ret
    return img.Function(body);
}

void DiscoveryX86() {
    {
        // Laid end to end after another function's `leave; ret`, no int3s
        // between.
        Image img;
        const std::uintptr_t at = img.Function(Fc3Shape(0x04, 0x64, 0x70, 0x5c));
        img.Put(at - 2, {0xC9,    // leave
                         0xC3});  // ret
        CallerX86(img, at);
        const dunia::ResultX86 r = dunia::DiscoverX86(img, img.module);
        CHECK(r.found.size() == 1);
        if (r.found.size() == 1) {
            const dunia::Discovery& d = r.found.front();
            CHECK(d.builder == at && d.x86);
            CHECK(d.layout.kind == 0 && d.layout.eye == 4 && d.layout.forward() == 0x64 && d.layout.up() == 0x70 && d.layout.fov == 0x5c);
            CHECK(d.layout.size() == 0x7c);
            CHECK(d.args.source == 0 && d.args.render == 1 && d.args.viewport == 2 && !d.args.viewportInts);
        }
    }
    {
        // Both Far Cry 2 layouts in one module: both found, each with its own
        // arguments and layout.
        Image img;
        const std::uintptr_t a = img.Function(Fc2Shape(0x04, 0x44, 0x50, 0x3c));
        const std::uintptr_t b = img.Function(Fc2IntShape(0x08, 0x48, 0x54, 0x40));
        CallerX86(img, a, 0x10);
        CallerX86(img, a, 0x18);
        CallerX86(img, b, 0x0c);
        const dunia::ResultX86 r = dunia::DiscoverX86(img, img.module);
        CHECK(r.found.size() == 2);
        for (const dunia::Discovery& d : r.found) {
            if (d.builder == a) {
                CHECK(d.layout.kind == 0 && d.layout.eye == 4 && d.layout.forward() == 0x44 && d.layout.up() == 0x50 && d.layout.fov == 0x3c);
                CHECK(d.args.source == 0 && d.args.render == 1 && d.args.viewport == 2 && !d.args.viewportInts);
            } else {
                CHECK(d.builder == b);
                CHECK(d.layout.kind == 4 && d.layout.eye == 8 && d.layout.forward() == 0x48 && d.layout.up() == 0x54 && d.layout.fov == 0x40);
                CHECK(d.args.source == 1 && d.args.render == 0 && d.args.viewport == 2 && d.args.viewportInts);
                CHECK(d.layout.size() == 0x60);
            }
        }
    }
    {
        // Forward and up not 0xc apart: not the builder.
        Image img;
        CallerX86(img, img.Function(Fc2Shape(0x04, 0x44, 0x54, 0x3c)));
        const dunia::ResultX86 r = dunia::DiscoverX86(img, img.module);
        CHECK(r.found.empty() && r.why.find("none with its shape") != std::string::npos);
    }
    {
        // A builder that pops its own arguments is not one the cdecl hook can call.
        Image img;
        Bytes body = Fc2IntShape(0x08, 0x48, 0x54, 0x40);
        body.back() = 0xC2;  // ret 0x10 in place of ret
        body.push_back(0x10);
        body.push_back(0x00);
        CallerX86(img, img.Function(body));
        CHECK(dunia::DiscoverX86(img, img.module).found.empty());
    }
    {
        // The right shape that nothing calls, or that its one caller does not
        // clear the arguments after: no proof it starts there or is cdecl.
        Image img;
        img.Function(Fc3Shape(0x04, 0x64, 0x70, 0x5c));
        const dunia::ResultX86 none = dunia::DiscoverX86(img, img.module);
        CHECK(none.found.empty() && none.why.find("call") != std::string::npos);
        Image popped;
        CallerX86(popped, popped.Function(Fc3Shape(0x04, 0x64, 0x70, 0x5c)), 0);
        CHECK(dunia::DiscoverX86(popped, popped.module).found.empty());
    }
    {
        // The 64-bit search finds nothing in 32-bit code, and the 32-bit one
        // nothing in 64-bit code.
        Image img;
        CallerX86(img, img.Function(Fc3Shape(0x04, 0x64, 0x70, 0x5c)));
        CHECK(!dunia::Discover(img, img.module).found);
        Image img64;
        img64.Function(Fc6Shape(0x74, 0x8c, 0x98));
        CHECK(dunia::DiscoverX86(img64, img64.module).found.empty());
    }
}

void Frame() {
    using dunia::frame::V3;
    Vec3 location;
    Rot rotation;
    // Dunia's identity: forward +Y, up +Z, in metres.
    dunia::frame::FromCamera({1, 2, 3}, {0, 1, 0}, {0, 0, 1}, location, rotation);
    CHECK(Near(location.x, 200) && Near(location.y, 100) && Near(location.z, 300));
    CHECK(Near(rotation.pitch, 0) && Near(rotation.yaw, 0) && Near(rotation.roll, 0));
    // Facing +X (to the right of +Y) is a yaw to the right.
    dunia::frame::FromCamera({0, 0, 0}, {1, 0, 0}, {0, 0, 1}, location, rotation);
    CHECK(Near(rotation.yaw, 90, 1e-4) && Near(rotation.pitch, 0, 1e-4));
    // Looking up.
    const float s = std::sqrt(0.5f);
    dunia::frame::FromCamera({0, 0, 0}, {0, s, s}, {0, -s, s}, location, rotation);
    CHECK(Near(rotation.pitch, 45, 1e-3) && Near(rotation.yaw, 0, 1e-3));
    // Round trips.
    for (const Rot r : {Rot{10, 20, 30}, Rot{-40, 170, -15}, Rot{80, -95, 5}, Rot{0, 0, 0}}) {
        V3 eye, f, u;
        dunia::frame::ToCamera({123, -45, 67}, r, eye, f, u);
        CHECK(dunia::frame::Orthonormal(f, u));
        dunia::frame::FromCamera(eye, f, u, location, rotation);
        CHECK(Near(location.x, 123, 1e-3) && Near(location.y, -45, 1e-3) && Near(location.z, 67, 1e-3));
        CHECK(Near(rotation.pitch, r.pitch, 1e-3) && Near(rotation.yaw, r.yaw, 1e-3) && Near(rotation.roll, r.roll, 1e-3));
    }
    CHECK(!dunia::frame::Orthonormal({0, 1, 0}, {0, 1, 0}));
    CHECK(!dunia::frame::Orthonormal({0, 2, 0}, {0, 0, 1}));

    // A view the pose code gave back unchanged is the game's camera bit for
    // bit, where the way through the angles and back moves some of these.
    const auto same = [](const V3& a, const V3& b) { return std::memcmp(&a, &b, sizeof(V3)) == 0; };
    bool anglesMoveOne = false;
    for (const Rot r : {Rot{10, 20, 30}, Rot{-40, 170, -15}, Rot{80, -95, 5}, Rot{33.3, 71.7, -2.1}}) {
        V3 eye, f, u;
        dunia::frame::ToCamera({123.4, -45.6, 67.8}, r, eye, f, u);
        dunia::frame::FromCamera(eye, f, u, location, rotation);
        V3 eyeBack, fBack, uBack;
        dunia::frame::ToCamera(location, rotation, eyeBack, fBack, uBack);
        anglesMoveOne |= !same(eyeBack, eye) || !same(fBack, f) || !same(uBack, u);
        V3 eyeKept = eye, fKept = f, uKept = u;
        dunia::frame::ToCamera(location, rotation, location, rotation, eyeKept, fKept, uKept);
        CHECK(same(eyeKept, eye) && same(fKept, f) && same(uKept, u));
        const Rot turned{rotation.pitch, rotation.yaw + 10, rotation.roll};
        dunia::frame::ToCamera(location, rotation, location, turned, eyeKept, fKept, uKept);
        CHECK(same(eyeKept, eyeBack) && !same(fKept, f));
    }
    CHECK(anglesMoveOne);

    // Far Cry 2's view near straight up and down: its camera turned a degree
    // either way about its own up after the pitch, and past
    // the pole by a twentieth of a degree. Read as angles and turned on the
    // axes with the head tipped 10 degrees back toward the horizon, the drawn
    // forwards stay as close as the camera's own, where adding to the angles
    // threw them apart.
    namespace ue = ::cameraunlock::unreal;
    const auto camera = [](double body, double pitch, double twist, V3& f, V3& u) {
        const ue::FQuat4d q = ue::QuatMul(ue::QuatFromEulerDeg(pitch, body, 0), ue::QuatFromEulerDeg(0, twist, 0));
        const ue::FRotator r = ue::QuatToRotator(q);
        V3 eye;
        dunia::frame::ToCamera({0, 0, 0}, {r.Pitch, r.Yaw, r.Roll}, eye, f, u);
    };
    const auto apart = [](const V3& a, const V3& b) {
        return std::acos(std::clamp(double(a.x) * b.x + double(a.y) * b.y + double(a.z) * b.z, -1.0, 1.0)) * 180.0 / 3.14159265358979323846;
    };
    const auto drawn = [&](const V3& f, const V3& u, float headPitch, bool onAxes) {
        Vec3 at;
        Rot clean;
        dunia::frame::FromCamera({0, 0, 0}, f, u, at, clean);
        pose::HeadPose head;
        head.pitch = headPitch;
        const Rot r = onAxes ? pose::ApplyRotationOnAxes(clean, head, true) : pose::ApplyRotation(clean, head, true);
        V3 eye, df, du;
        dunia::frame::ToCamera(at, r, eye, df, du);
        return df;
    };
    struct Sway {
        double body, pitch0, twist0, pitch1, twist1;
        float head;
    };
    for (const Sway& sway : {Sway{30, 85, -1, 85, 1, -10}, Sway{-120, -85, -1, -85, 1, 10}, Sway{50, 89.95, 0, 90.05, 0, -10}}) {
        V3 f0, u0, f1, u1;
        camera(sway.body, sway.pitch0, sway.twist0, f0, u0);
        camera(sway.body, sway.pitch1, sway.twist1, f1, u1);
        const double cameraApart = apart(f0, f1);
        CHECK(apart(drawn(f0, u0, sway.head, false), drawn(f1, u1, sway.head, false)) > 2.5 * cameraApart + 0.5);
        CHECK(apart(drawn(f0, u0, sway.head, true), drawn(f1, u1, sway.head, true)) < 1.01 * cameraApart + 0.1);
    }
}

// Far Cry 5's cutscene, as traced: the game thread's +0x24a4cd7 builds the
// next frame's camera 1.5 ms after the last frame's builds, then the render
// thread's +0x69a37f7 and the game thread's +0xe76502 build it again about
// 5 ms later. One pose a frame, worked out by the first.
void ViewFrame() {
    using dunia::viewframe::ComputesPose;
    CHECK(ComputesPose(false, false, 1.5));
    CHECK(!ComputesPose(true, false, 4.8));
    CHECK(!ComputesPose(true, false, 4.9));
    // A still camera: the call site that led works it out again a frame on,
    // the others take its copy.
    CHECK(ComputesPose(true, true, 6.5));
    CHECK(!ComputesPose(true, true, 0.1));
    CHECK(!ComputesPose(true, false, 50));
    // The site that led stopped building: any other takes over.
    CHECK(ComputesPose(true, false, 100));
}

std::string ReadText(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::ostringstream os;
    os << in.rdbuf();
    return os.str();
}

void Profiles() {
    const std::wstring kProfiles = std::filesystem::path(UHT_PROFILES_DIR).wstring();
    namespace pr = dunia::profile;
    for (const auto& e : ShippedProfiles(UHT_PROFILES_DIR)) {
        if (e.path().extension() != ".toml") continue;
        const pr::Profile p = pr::Parse(ReadText(e.path()), e.path().string());
        CHECK(!p.name.empty() && !p.exes.empty());
        // Each file is named for its first executable, as Load looks it up.
        CHECK(!p.exes.empty() && std::filesystem::path(p.exes[0]).stem() == e.path().stem());
    }
    CHECK(std::distance(std::filesystem::directory_iterator(UHT_PROFILES_DIR), {}) == 2);
    const pr::Profile fc5 = pr::Load(kProfiles, L"FarCry5.exe");
    CHECK(fc5.ads && fc5.ads->aiming[0] == pr::Path::Sights);
    CHECK(fc5.reticle && Near(fc5.reticle->distanceCm, 50000.0, 1e-6));
    // Head tracking is off in menus and loads and in Arcade PvP, and the PvP gate
    // holds because no anti-cheat list lifts it.
    CHECK(fc5.gates.size() == 2 && fc5.gates[0].path == pr::Path::PlayerOrVehicleCamera && fc5.gates[1].path == pr::Path::PvpRound && fc5.gates[1].pvp);
    const pr::Profile fc6 = pr::Load(kProfiles, L"FarCry6.exe");
    CHECK(fc6.name == "Far Cry 6" && fc6.hotkeys.toggle == "End, Ctrl+Shift+T" && fc6.hotkeys.yawMode == "PageDown, Ctrl+Shift+N");
    CHECK(pr::Load(kProfiles, L"SomethingElse.exe").source == "engine defaults");
    const std::string head = "schema = 1\n[game]\nname = \"X\"\nexe = \"X.exe\"\n";
    const pr::Profile lamp = pr::Parse(head + "[[follow]]\ncomponent = \"headlight\"\nmultiplier = 2\n", "t");
    CHECK(lamp.follows.size() == 1 && lamp.follows[0].component == pr::Path::Headlight && lamp.lightMultiplier == 2.0);
    CHECK(!pr::Parse(head + "[[follow]]\ncomponent = \"headlight\"\n", "t").lightMultiplier);
    CHECK(Throws([&] { pr::Parse(head + "[[follow]]\ncomponent = \"headlight\"\n[[follow]]\ncomponent = \"headlight\"\n", "t"); }));
    CHECK(Throws([&] { pr::Parse(head + "[[gate]]\nkind = \"while_true\"\npath = \"headlight\"\n", "t"); }));
    CHECK(Throws([&] { pr::Parse(head + "[ads]\naiming = \"headlight\"\n", "t"); }));
    CHECK(Throws([&] { pr::Parse(head + "[[follow]]\ncomponent = \"sights\"\n", "t"); }));
    const pr::Profile sights = pr::Parse(head + "[ads]\naiming = \"sights\"\n", "t");
    CHECK(sights.ads && sights.ads->aiming.size() == 1 && sights.ads->aiming[0] == pr::Path::Sights);
    CHECK(fc6.ads && fc6.ads->aiming[0] == pr::Path::Sights);
    CHECK(Throws([&] { pr::Parse(head + "[zoom]\nbase = \"headlight\"\n", "t"); }));
    CHECK(Throws([&] { pr::Parse(head + "[[gate]]\nkind = \"while_true\"\npath = \"a.b\"\n", "t"); }));
    const pr::Profile gated = pr::Parse(head + "[[gate]]\nkind = \"while_false\"\npath = \"player_camera\"\nreason = \"r\"\n", "t");
    CHECK(gated.gates.size() == 1 && gated.gates[0].path == pr::Path::PlayerCamera && gated.gates[0].reason == "r");
    CHECK(Throws([&] { pr::Parse(head + "[[gate]]\nkind = \"while_true\"\npath = \"player_camera\"\n", "t"); }));
    CHECK(Throws([&] { pr::Parse(head + "[[gate]]\nkind = \"while_false\"\npath = \"sights\"\n", "t"); }));
    CHECK(Throws([&] {
        pr::Parse(head + "[[gate]]\nkind = \"while_false\"\npath = \"player_camera\"\nunless = [\"sights\"]\n", "t");
    }));
    // Far Cry 6 stops the player's camera while a vehicle's is in use.
    CHECK(fc6.gates.size() == 1 && fc6.gates[0].path == pr::Path::PlayerOrVehicleCamera);
    const pr::Profile armed = pr::Parse(head + "[[gate]]\nkind = \"while_false\"\npath = \"player_weapon\"\nreason = \"r\"\n", "t");
    CHECK(armed.gates.size() == 1 && armed.gates[0].path == pr::Path::PlayerWeapon);
    CHECK(Throws([&] { pr::Parse(head + "[[gate]]\nkind = \"while_true\"\npath = \"player_weapon\"\n", "t"); }));
    CHECK(fc6.reticle && Near(fc6.reticle->distanceCm, 50000.0, 1e-6));
    const pr::Profile mark = pr::Parse(head + "[reticle]\n", "t");
    CHECK(mark.reticle && Near(mark.reticle->distanceCm, 10000.0, 1e-6));
    CHECK(Throws([&] { pr::Parse(head + "[reticle]\ndistance_m = 0\n", "t"); }));
    CHECK(Throws([&] { pr::Parse(head + "[reticle]\nsprites = [\"a\"]\n", "t"); }));
    const std::string gate = "[[gate]]\nkind = \"while_false\"\npath = \"player_camera\"\n";
    CHECK(Throws([&] { pr::Parse(head + gate + gate, "t"); }));
    // "single_player" goes beside one gate on play, never alone or twice.
    const std::string single = "[[gate]]\nkind = \"while_false\"\npath = \"single_player\"\n";
    const pr::Profile story = pr::Parse(head + gate + single, "t");
    CHECK(story.gates.size() == 2 && story.gates[1].path == pr::Path::SinglePlayer);
    CHECK(Throws([&] { pr::Parse(head + single, "t"); }));
    CHECK(Throws([&] { pr::Parse(head + gate + single + single, "t"); }));
    CHECK(Throws([&] { pr::Parse(head + "[[gate]]\nkind = \"while_true\"\npath = \"single_player\"\n" + gate, "t"); }));
    CHECK(Throws([&] { pr::Parse(head + gate + "unreadable = \"pass\"\n", "t"); }));
    // "pvp_round" goes beside the gate on play, marked pvp, once.
    CHECK(pr::Parse(head + "[[gate]]\nkind = \"while_false\"\npath = \"player_or_vehicle_camera\"\n", "t").gates[0].path == pr::Path::PlayerOrVehicleCamera);
    CHECK(Throws([&] { pr::Parse(head + gate + "[[gate]]\nkind = \"while_false\"\npath = \"player_or_vehicle_camera\"\n", "t"); }));
    const std::string pvp = "[[gate]]\nkind = \"while_true\"\npath = \"pvp_round\"\n";
    CHECK(pr::Parse(head + gate + pvp + "pvp = true\n", "t").gates.size() == 2);
    CHECK(Throws([&] { pr::Parse(head + gate + pvp, "t"); }));
    // A game known to have no anti-cheat is tracked in PvP; the gate on play stays.
    const pr::Profile lifted = pr::Parse(head + "anticheat = []\n" + gate + pvp + "pvp = true\n", "t");
    CHECK(lifted.gates.size() == 1 && lifted.gates[0].path == pr::Path::PlayerCamera);
    CHECK(Throws([&] { pr::Parse(head + pvp + "pvp = true\n", "t"); }));
    CHECK(Throws([&] { pr::Parse(head + gate + pvp + "pvp = true\n" + pvp + "pvp = true\n", "t"); }));
    CHECK(Throws([&] { pr::Parse(head + gate + pvp + "pvp = true\nunreadable = \"pass\"\n", "t"); }));
    CHECK(Throws([&] { pr::Parse(head + gate + "[[gate]]\nkind = \"while_false\"\npath = \"pvp_round\"\npvp = true\n", "t"); }));
    CHECK(Throws([&] { pr::Parse(head + "[[follow]]\ncomponent = \"a.b\"\n", "t"); }));
    CHECK(Throws([&] { pr::Parse("schema = 1\n[game]\nengine = \"cryengine\"\n", "t"); }));
    CHECK(Throws([&] { pr::Parse(head + "[zoom]\nenable = false\n", "t"); }));
    const pr::Profile off = pr::Parse(head + "[zoom]\nenabled = false\n[view]\nyaw_mode = \"camera\"\n", "t");
    CHECK(!off.zoom.enabled && off.worldSpaceYaw && !*off.worldSpaceYaw);
}

Bytes Rel32(std::uintptr_t next, std::uintptr_t target) { return Disp32(static_cast<std::uint32_t>(target - next)); }

// The camera's own world ray query, written by hand from what
// dunia::ray::Discover reads, in its Far Cry 6 layout: the camera kept from
// rcx, the player's collider found from it, the filter
// built with the layer mask, the world from a global, the query, the count
// read (an unrelated load before its shift), the hit list and the filter
// destroyed.
void Ray() {
    Image img;
    const std::uintptr_t ctor = img.Function({0x89, 0x51, 0x08,        // mov [rcx+8], edx
                                              0x48, 0x89, 0x01,        // mov [rcx], rax
                                              0x44, 0x89, 0x41, 0x0C,  // mov [rcx+0xc], r8d
                                              0xC3});                  // ret
    const std::uintptr_t query = img.Function({0xC3});       // ret
    const std::uintptr_t filterGone = img.Function({0xC3});  // ret
    const std::uintptr_t hitsGone = img.Function({0x48, 0xC7, 0x44, 0x24, 0x40, 0x40, 0, 0, 0,  // mov qword [rsp+0x40], 0x40
                                                  0xC3});                                        // ret
    const std::uintptr_t owner = img.Function({0xC3});     // ret
    const std::uintptr_t body = img.Function({0xC3});      // ret
    const std::uintptr_t collider = img.Function({0xC3});  // ret
    const std::uintptr_t other = img.Function({0xC3});     // ret
    const std::uintptr_t world = Image::kBase + Image::kCode + 0x100;
    const std::uintptr_t at = img.Function(Bytes(0x100, 0xCC));  // int3 padding
    Bytes site;
    const auto here = [&] { return at + site.size(); };
    const auto add = [&](const Bytes& b) { site.insert(site.end(), b.begin(), b.end()); };
    const auto call = [&](std::uintptr_t to) { add(Cat({{0xE8}, Rel32(here() + 5, to)})); };  // call to
    add({0x80, 0x79, 0x1A, 0x00});              // cmp byte [rcx+0x1a], 0
    const std::uintptr_t keep = here();
    add({0x48, 0x8B, 0xF1});                    // mov rsi, rcx
    call(owner);
    const std::uintptr_t keptAt = here();
    add({0x4C, 0x8B, 0xF0});                    // mov r14, rax
    add(Bytes(7, 0x90));                        // nop x7
    const std::uintptr_t sightsAt = here();
    add({0x41, 0x0F, 0xB6, 0x86, 0xFA, 0x2A, 0, 0});  // movzx eax, byte [r14+0x2afa]
    add({0x88, 0x44, 0x24, 0x43});              // mov [rsp+0x43], al
    add({0x84, 0xC0});                          // test al, al
    add({0x74, 0x00});                          // je
    constexpr std::size_t kSightsRoom = 0x40;
    add(Bytes(sightsAt + kSightsRoom - here(), 0x90));  // nop padding
    add({0x48, 0x8B, 0xCE});                    // mov rcx, rsi
    add({0x49, 0x8B, 0xDD});                    // mov rbx, r13
    call(owner);
    add({0x48, 0x8B, 0xC8});                    // mov rcx, rax
    add({0x33, 0xD2});                          // xor edx, edx
    call(body);
    add({0x48, 0x85, 0xC0});                    // test rax, rax
    add({0x74, 0x0B});                          // je past the collider
    add({0x48, 0x8B, 0xC8});                    // mov rcx, rax
    call(collider);
    add({0x48, 0x8B, 0xD8});                    // mov rbx, rax
    add({0x48, 0x8D, 0x4D, 0xE8});              // lea rcx, [rbp-0x18]
    add({0x45, 0x33, 0xC0});                    // xor r8d, r8d
    add({0xBA, 0xBF, 0x2D, 0x00, 0x00});        // mov edx, 0x2dbf
    call(ctor);
    add({0x4C, 0x8D, 0x4D, 0x80});              // lea r9, [rbp-0x80]
    add(Cat({{0x48, 0x8B, 0x0D}, Rel32(here() + 7, world)}));  // mov rcx, [rip+world]
    add({0xC7, 0x44, 0x24, 0x30, 0x13, 0, 0, 0});  // mov dword [rsp+0x30], 0x13
    add({0x48, 0x89, 0x5C, 0x24, 0x28});        // mov [rsp+0x28], rbx
    const std::uintptr_t clearAt = here();
    add({0x4C, 0x89, 0x6D, 0x80});              // mov [rbp-0x80], r13
    add({0x4C, 0x89, 0x6D, 0x88});              // mov [rbp-0x78], r13
    const std::uintptr_t padAt = here();
    for (int i = 0; i < 4; ++i) add({0x0F, 0x1F, 0x40, 0x00});  // nop dword [rax+0]
    call(query);
    const std::uintptr_t ret = here();
    add({0x48, 0x8B, 0x45, 0x88});              // mov rax, [rbp-0x78]
    add({0x4C, 0x8B, 0xB4, 0x24, 0xE0, 0, 0, 0});  // mov r14, [rsp+0xe0]
    add({0x48, 0xC1, 0xE8, 0x20});              // shr rax, 0x20
    add({0xA9, 0xFF, 0xFF, 0xFF, 0x7F});        // test eax, 0x7fffffff
    const std::uintptr_t hitsLea = here();
    add({0x48, 0x8D, 0x4D, 0x80});              // lea rcx, [rbp-0x80]
    call(hitsGone);
    add({0x48, 0x8D, 0x4D, 0xE8});              // lea rcx, [rbp-0x18]
    call(filterGone);
    add({0xC3});                                // ret
    CHECK(site.size() <= 0x100);
    img.Put(at, site);
    const dunia::ray::Result r = dunia::ray::Discover(img, img.module, img);
    CHECK(r.found && r.found->query == query && r.found->filterConstruct == ctor && r.found->filterDestroy == filterGone &&
          r.found->hitsDestroy == hitsGone && r.found->world == world);
    CHECK(r.found && r.found->mask == 0x2dbf && r.found->countAt == 0xc && r.found->stride == 0x40 && r.found->sites.size() == 1 &&
          *r.found->sites.begin() == ret);
    CHECK(r.found && r.found->update == at && r.found->live == 0x1a && r.found->owner == owner && r.found->body == body &&
          r.found->collider == collider && r.found->sights == 0x2afau);
    CHECK(r.found && r.found->filterSize == 0x10 && r.found->hitsSize == 0x10 && r.found->uncastable.empty());
    // The hit list cleared through another base reaches only its first qword,
    // short of the count at +0xc: the update is found and nothing is cast.
    img.Put(clearAt + 4, {0x90, 0x90, 0x90, 0x90});  // nop x4
    const dunia::ray::Result shortList = dunia::ray::Discover(img, img.module, img);
    CHECK(shortList.found && shortList.found->hitsSize == 8 && shortList.found->uncastable.find("short of the count") != std::string::npos);
    // A neighbouring local stored through the same register, past a gap, is
    // not the list.
    img.Put(clearAt + 4, {0x4C, 0x89, 0x6D, 0xC0});  // mov [rbp-0x40], r13
    const dunia::ray::Result gap = dunia::ray::Discover(img, img.module, img);
    CHECK(gap.found && gap.found->hitsSize == 8 && gap.found->uncastable.find("short of the count") != std::string::npos);
    img.Put(clearAt + 4, {0x4C, 0x89, 0x6D, 0x88});  // mov [rbp-0x78], r13
    // A list cleared past the room the cast gives it.
    img.Put(padAt, {0x0F, 0x11, 0x45, 0x90, 0x0F, 0x11, 0x45, 0xA0, 0x0F, 0x11, 0x45, 0xB0,  // movups [rbp-0x70 .. -0x50], xmm0
                    0x0F, 0x11, 0x45, 0xC0});                                                // movups [rbp-0x40], xmm0
    const dunia::ray::Result longList = dunia::ray::Discover(img, img.module, img);
    CHECK(longList.found && longList.found->hitsSize == 0x50 && longList.found->uncastable.find("larger than") != std::string::npos);
    for (int i = 0; i < 4; ++i) img.Put(padAt + 4 * i, {0x0F, 0x1F, 0x40, 0x00});
    // A constructor that calls out is not sized.
    img.Put(ctor, Cat({{0xE8}, Rel32(ctor + 5, other)}));  // call other
    const dunia::ray::Result calls = dunia::ray::Discover(img, img.module, img);
    CHECK(calls.found && calls.found->filterSize == 0 && !calls.found->uncastable.empty());
    img.Put(ctor, {0x89, 0x51, 0x08, 0x48, 0x89});  // mov [rcx+8], edx; and mov [rcx], rax's first two bytes
    // The byte read from the owner's register only.
    img.Put(sightsAt, {0x41, 0x0F, 0xB6, 0x87, 0xFA, 0x2A, 0, 0});  // movzx eax, byte [r15+0x2afa]
    const dunia::ray::Result noSights = dunia::ray::Discover(img, img.module, img);
    CHECK(noSights.found && !noSights.found->sights);
    img.Put(sightsAt, {0x41, 0x0F, 0xB6, 0x86});  // movzx eax, byte [r14+...], its opcode and ModRM put back
    // The Far Cry 5 layout: the byte in esi, a call between the load and the
    // test, which esi outlives.
    // `loadReg` is eax to edi (0 to 7); `rex` is 0x40, or 0x90 (a nop) for the
    // byte forms without a REX prefix, which name ah to bh. `between` goes after
    // the store, `before` ahead of it.
    const auto fc5 = [&](std::uint8_t loadReg, const Bytes& between, std::uint8_t rex = 0x40, const Bytes& je = {0x74, 0x00},
                         const Bytes& before = {}) {
        Bytes b = {0x41, 0x0F, 0xB6, std::uint8_t(0x86 + (loadReg << 3)), 0x79, 0x2A, 0, 0};  // movzx reg, byte [r14+0x2a79]
        b = Cat({b, {0xBA, 0x1C, 0, 0, 0},                // mov edx, 0x1c
                     {0x49, 0x8B, 0x4E, 0x70},           // mov rcx, [r14+0x70]
                     before,
                     {rex, 0x88, std::uint8_t(0x44 + (loadReg << 3)), 0x24, 0x60}}); // mov [rsp+0x60], low byte
        return Cat({b,
                    between,
                    {rex, 0x84, std::uint8_t(0xC0 + (loadReg << 3) + loadReg)},  // test low, low
                    je});                                                        // je
    };
    const auto room = [&](Bytes b) {
        CHECK(b.size() <= kSightsRoom);
        b.resize(kSightsRoom, 0x90);  // nop padding
        return b;
    };
    const auto sights = [&] {
        const dunia::ray::Result r = dunia::ray::Discover(img, img.module, img);
        CHECK(r.found.has_value());
        return r.found ? r.found->sights : decltype(r.found->sights){};
    };
    const Bytes callNext = Cat({{0xE8}, Rel32(sightsAt + 8 + 5 + 4 + 5 + 5, other)});  // call other
    const Bytes fc6Site(site.begin() + (sightsAt - at), site.begin() + (sightsAt - at) + kSightsRoom);
    // The owner stored before it is kept, the Far Cry 5 layout.
    img.Put(keptAt, {0x48, 0x89, 0x85, 0x10, 0x03, 0, 0,  // mov [rbp+0x310], rax
                     0x4C, 0x8B, 0xF0});                  // mov r14, rax
    img.Put(sightsAt, room(fc5(6, Cat({callNext,                               // call
                                       {0x88, 0x85, 0x28, 0x03, 0, 0}}))));  // mov [rbp+0x328], al
    const dunia::ray::Result fc5Found = dunia::ray::Discover(img, img.module, img);
    CHECK(fc5Found.found && fc5Found.found->sights == 0x2a79u);
    // In eax a call between the load and the test may have changed it.
    img.Put(sightsAt, room(fc5(0, Cat({callNext,                               // call
                                       {0x88, 0x85, 0x28, 0x03, 0, 0}}))));  // mov [rbp+0x328], al
    const dunia::ray::Result clobbered = dunia::ray::Discover(img, img.module, img);
    CHECK(clobbered.found && !clobbered.found->sights);
    // Nor across a virtual call, which esi outlives.
    img.Put(sightsAt, room(fc5(0, {0xFF, 0x50, 0x10})));  // call [rax+0x10]
    CHECK(!sights());
    img.Put(sightsAt, room(fc5(6, {0xFF, 0x50, 0x10})));  // call [rax+0x10]
    CHECK(sights() == 0x2a79u);
    // Nor across anything that changes eax without naming it as a destination.
    for (const Bytes& write : {Bytes{0x91},          // xchg eax, ecx
                               Bytes{0x24, 0x01},    // and al, 1
                               Bytes{0xB4, 0x01},    // mov ah, 1
                               Bytes{0xF7, 0xE1},    // mul ecx
                               Bytes{0x0F, 0xA2}}) {  // cpuid
        img.Put(sightsAt, room(fc5(0, write)));
        CHECK(!sights());
    }
    // Nor when the register is written before the test.
    for (const Bytes& write : {Bytes{0x31, 0xF6},              // xor esi, esi
                               Bytes{0x31, 0xC6},              // xor esi, eax
                               Bytes{0x40, 0x0F, 0x94, 0xC6},  // sete sil
                               Bytes{0x40, 0xB6, 0x01},        // mov sil, 1
                               Bytes{0x5E},                    // pop rsi
                               Bytes{0x8D, 0x30},              // lea esi, [rax]
                               Bytes{0x0F, 0x44, 0xF0},        // cmovz esi, eax
                               Bytes{0x96},                    // xchg eax, esi
                               Bytes{0xA4}}) {                 // movsb
        img.Put(sightsAt, room(fc5(6, write)));
        CHECK(!sights());
        img.Put(sightsAt, room(fc5(6, {}, 0x40, {0x74, 0x00}, write)));
        CHECK(!sights());
    }
    // The test is looked for within kSightsReach (8) instructions of the load.
    img.Put(sightsAt, room(fc5(6, Bytes(4, 0x90))));  // nop x4
    CHECK(sights() == 0x2a79u);
    img.Put(sightsAt, room(fc5(6, Bytes(5, 0x90))));  // nop x5
    CHECK(!sights());
    // Two such reads in one update are no answer.
    img.Put(sightsAt, room(Cat({fc5(6, {}), fc5(6, {})})));
    CHECK(!sights());
    // Without a REX prefix the store and test name dh, not sil.
    img.Put(sightsAt, room(fc5(6, {})));
    CHECK(sights() == 0x2a79u);
    img.Put(sightsAt, room(fc5(6, {}, 0x90)));
    CHECK(!sights());
    // The test's jump may be the long je.
    img.Put(sightsAt, room(fc5(6,
                               Cat({callNext,                         // call
                                    {0x88, 0x85, 0x28, 0x03, 0, 0}}),  // mov [rbp+0x328], al
                               0x40,
                               {0x0F, 0x84, 0, 0, 0, 0})));  // je rel32
    CHECK(sights() == 0x2a79u);
    // The game's own eye tracker, tested beside the sights: read from a global
    // into rbx, its active byte, then whether the sights aim at the gaze.
    const std::uintptr_t tracker = Image::kBase + Image::kCode + 0x180;
    const Bytes loadTracker = Cat({{0x48, 0x8B, 0x1D}, Rel32(sightsAt + 7, tracker)});  // mov rbx, [rip+tracker]
    const Bytes testTracker = {0x80, 0x7B, 0x18, 0x00,  // cmp byte [rbx+0x18], 0
                               0x74, 0x06,              // je
                               0x80, 0x7B, 0x31, 0x00,  // cmp byte [rbx+0x31], 0
                               0x74, 0x00};             // je
    const auto eyeTracker = [&](const Bytes& load, const Bytes& between, const Bytes& test) {
        img.Put(sightsAt, room(Cat({load, between, fc5(6, {}, 0x40, {0x74, 0x0C}), test})));  // je past the tracker's tests
        const dunia::ray::Result r = dunia::ray::Discover(img, img.module, img);
        CHECK(r.found && r.found->sights == 0x2a79u);
        return r.found ? r.found->eyeTracker : std::nullopt;
    };
    const auto seen = eyeTracker(loadTracker, {}, testTracker);
    CHECK(seen && seen->global == tracker && seen->active == 0x18);
    // A jump and an SSE load between leave rbx alone.
    CHECK(eyeTracker(loadTracker, {0x75, 0x00, 0xF3, 0x0F, 0x10, 0x43, 0x50}, testTracker));  // jne; movss xmm0, [rbx+0x50]
    // Nor does a call, which rbx outlives and rax does not.
    const Bytes callOther = Cat({{0xE8}, Rel32(sightsAt + 7 + 5, other)});  // call other
    CHECK(eyeTracker(loadTracker, callOther, testTracker));
    CHECK(!eyeTracker(Cat({{0x48, 0x8B, 0x05}, Rel32(sightsAt + 7, tracker)}), callOther,                           // mov rax, [rip+tracker]
                      {0x80, 0x78, 0x18, 0x00, 0x74, 0x06, 0x80, 0x78, 0x31, 0x00, 0x74, 0x00}));                   // the tests of [rax]
    CHECK(!eyeTracker(loadTracker, {0x48, 0x8B, 0xD8}, testTracker));                         // mov rbx, rax
    CHECK(!eyeTracker({}, {}, testTracker));
    CHECK(!eyeTracker(loadTracker, {}, {}));
    CHECK(!eyeTracker(loadTracker, {}, {0x80, 0x7B, 0x18, 0x00, 0x74, 0x06, 0x80, 0x7E, 0x31, 0x00, 0x74, 0x00}));  // the second of [rsi]
    CHECK(!eyeTracker(loadTracker, {}, {0x80, 0x7B, 0x18, 0x01, 0x74, 0x06, 0x80, 0x7B, 0x31, 0x00, 0x74, 0x00}));  // the first against 1
    CHECK(!eyeTracker(loadTracker, {}, {0x80, 0x7B, 0x18, 0x00, 0x75, 0x06, 0x80, 0x7B, 0x31, 0x00, 0x74, 0x00}));  // jne after the first
    CHECK(!eyeTracker(loadTracker, {}, {0x80, 0x7B, 0x18, 0x00, 0x74, 0x05, 0x80, 0x7B, 0x31, 0x00, 0x74, 0x00}));  // the first je elsewhere
    img.Put(sightsAt, fc6Site);
    img.Put(keptAt, Cat({{0x4C, 0x8B, 0xF0},     // mov r14, rax
                         Bytes(7, 0x90)}));      // nop x7
    CHECK(sights() == 0x2afau);

    // The New Dawn layout: the update reads no sights byte, only hands the
    // owner to a component's accessor (through a jmp), and a setter sets the
    // owner's byte beside the component's.
    const std::uintptr_t component = img.Function({0x48, 0x8B, 0x81, 0xD0, 0x2A, 0, 0,  // mov rax, [rcx+0x2ad0]
                                                   0x48, 0x05, 0xA0, 0x01, 0, 0,        // add rax, 0x1a0
                                                   0xC3});                              // ret
    const std::uintptr_t thunk = img.Function(Cat({{0xE9}, Rel32(img.Next() + 5, component)}));  // jmp component
    const auto setter = [&](std::uint8_t v, std::uint32_t owned, std::uint32_t beside = 0x170) {
        const std::uintptr_t fn = img.Next();
        return img.Function(Cat({{0x48, 0x8B, 0x8B, 0x00, 0x02, 0, 0},       // mov rcx, [rbx+0x200]
                                 {0xE8}, Rel32(fn + 12, thunk),              // call thunk
                                 {0xC6, 0x80}, Disp32(beside), {v},          // mov byte [rax+beside], v
                                 {0x48, 0x8B, 0x83, 0x00, 0x02, 0, 0},       // mov rax, [rbx+0x200]
                                 {0xC6, 0x80}, Disp32(owned), {v},           // mov byte [rax+owned], v
                                 {0xC3}}));                                  // ret
    };
    img.Put(sightsAt, room(Cat({{0x49, 0x8B, 0xCE},                    // mov rcx, r14
                                {0xE8}, Rel32(sightsAt + 8, thunk)})));  // call thunk
    const auto setterFound = [&] { return dunia::ray::Discover(img, img.module, img); };
    CHECK(setterFound().found && !setterFound().found->sights);
    setter(1, 0x2ae1);
    // A value set that is not the component's.
    const std::uintptr_t mismatched = img.Next();
    img.Function(Cat({{0x48, 0x8B, 0x8B, 0x00, 0x02, 0, 0},     // mov rcx, [rbx+0x200]
                      {0xE8}, Rel32(mismatched + 12, thunk),    // call thunk
                      {0xC6, 0x80, 0x70, 0x01, 0, 0, 1},        // mov byte [rax+0x170], 1
                      {0x48, 0x8B, 0x83, 0x00, 0x02, 0, 0},     // mov rax, [rbx+0x200]
                      {0xC6, 0x80, 0x00, 0x30, 0, 0, 0},        // mov byte [rax+0x3000], 0
                      {0xC3}}));                                // ret
    setter(0, 0x2ae1);
    // A clear from a register, the Far Cry 5 layout.
    const std::uintptr_t clear = img.Next();
    img.Function(Cat({{0x49, 0x8B, 0xCF},                       // mov rcx, r15
                      {0xE8}, Rel32(clear + 8, component),      // call component
                      {0xC6, 0x80, 0x70, 0x01, 0, 0, 0},        // mov byte [rax+0x170], 0
                      {0x41, 0xC6, 0x87, 0xE1, 0x2A, 0, 0, 0},  // mov byte [r15+0x2ae1], 0
                      {0xC3}}));                                // ret
    // Two flags set on the component itself, from rax, which is not the owner.
    const std::uintptr_t onComponent = img.Next();
    img.Function(Cat({{0x48, 0x8B, 0xC8},                       // mov rcx, rax
                      {0xE8}, Rel32(onComponent + 8, thunk),    // call thunk
                      {0xC6, 0x80, 0x70, 0x01, 0, 0, 1},        // mov byte [rax+0x170], 1
                      {0xC6, 0x80, 0xE2, 0x2A, 0, 0, 1},        // mov byte [rax+0x2ae2], 1
                      {0xC3}}));                                // ret
    const dunia::ray::Result nd = setterFound();
    CHECK(nd.found && nd.found->sights == 0x2ae1u && nd.found->setter && nd.found->setter->component == component &&
          nd.found->setter->beside == 0x170u && nd.found->setter->calls == 3);
    // Calls that disagree are no answer.
    setter(1, 0x2ae2);
    CHECK(setterFound().found && !setterFound().found->sights);
    // A function that does not keep its camera from rcx is not a camera update.
    img.Put(keep, {0x48, 0x8B, 0xF2});  // mov rsi, rdx
    const dunia::ray::Result notUpdate = dunia::ray::Discover(img, img.module, img);
    CHECK(!notUpdate.found && notUpdate.why.find("camera update") != std::string::npos);
    img.Put(keep, {0x48, 0x8B, 0xF1});  // mov rsi, rcx
    // Without the hit list destroyed, the call is not the camera's ray query.
    img.Put(hitsLea, {0x48, 0x8D, 0x4D, 0x90});  // lea rcx, [rbp-0x70]
    const dunia::ray::Result none = dunia::ray::Discover(img, img.module, img);
    CHECK(!none.found && none.why.find("1 calls") != std::string::npos);
}

// The pick of the eye's offset, written by hand from what
// dunia::sights::Discover reads, in the shape seen in Far Cry 4 and, with its
// own byte, in Far Cry Primal: `this` kept in rsi, the pawn asked for and kept
// in rbx, its block's byte tested to choose the weapon's ironsight offset, and
// `this`'s own offset added after.
// `self` is the base the adds read from (6, rsi, the pick's own `this`);
// `jumps` false puts a store after the ironsight's loads in place of the jmp
// to the adds (the getter form); `primal` writes the moves between registers
// in the 0x89 encoding, the one seen in Far Cry Primal.
struct PickImage {
    Image img;
    std::uintptr_t pawn = img.Function({0xC3});       // ret
    std::uintptr_t ironsight = img.Function({0xC3});  // ret
    std::uintptr_t other = img.Function({0xC3});      // ret
    std::uintptr_t block = img.Function({0x48, 0x8B, 0x41, 0x70,              // mov rax, [rcx+0x70]
                                         0x48, 0x05, 0xE0, 0x01, 0x00, 0x00,  // add rax, 0x1e0
                                         0xC3});                              // ret
    std::uintptr_t notBlock = img.Function({0x48, 0x8B, 0x41, 0x70,  // mov rax, [rcx+0x70]
                                            0xC3});                  // ret

    // How far into the pick its test is.
    static constexpr std::size_t kTestAt = 31;

    std::uintptr_t Pick(std::uint32_t byte, std::uint8_t self = 6, bool jumps = true, std::uintptr_t accessor = 0, bool primal = false) {
        const std::uintptr_t at = img.Next();
        Bytes b;
        const auto call = [&](std::uintptr_t to) { b = Cat({b, {0xE8}, Rel32(at + b.size() + 5, to)}); };  // call to
        // mov to, from in either encoding
        const auto mov = [&](std::uint8_t to, std::uint8_t from) {
            return primal ? Bytes{0x48, 0x89, std::uint8_t(0xC0 | (from << 3) | to)} : Bytes{0x48, 0x8B, std::uint8_t(0xC0 | (to << 3) | from)};
        };
        b = mov(6, 1);                                // mov rsi, rcx
        call(pawn);
        b = Cat({b, mov(3, 0)});                      // mov rbx, rax
        call(other);                                  // a call that is neither the pawn's nor the block's
        b = Cat({b, mov(1, 3)});                      // mov rcx, rbx
        call(accessor ? accessor : block);
        b = Cat({b, {0x48, 0x8D, 0x53, 0x18}});       // lea rdx, [rbx+0x18]
        b = Cat({b, mov(2, 3)});                      // mov rdx, rbx
        // The ironsight's loads end in a jmp over a nop to the adds, or in a
        // store with the nop after it.
        const Bytes tail = jumps ? Bytes{0xEB, 0x01}               // jmp to the adds
                                 : Bytes{0xF3, 0x0F, 0x11, 0x03};  // movss [rbx], xmm0
        b = Cat({b, {0x80, 0xB8}, Disp32(byte), {0x00}});          // cmp byte [rax+byte], 0
        b = Cat({b, {0x74, std::uint8_t(5 + 14 + tail.size() + 1)}});  // je to the adds
        call(ironsight);
        b = Cat({b, {0xF3, 0x0F, 0x10, 0x00},         // movss xmm0, [rax]
                    {0xF3, 0x0F, 0x10, 0x48, 0x04},   // movss xmm1, [rax+4]
                    {0xF3, 0x0F, 0x10, 0x50, 0x08},   // movss xmm2, [rax+8]
                    tail,
                    {0x90}});                         // nop
        for (std::uint8_t n = 0; n < 3; ++n)
            b = Cat({b, {0xF3, 0x0F, 0x58, std::uint8_t(0x80 | (n << 3) | self)}, Disp32(0x10c + 4u * n)});  // addss xmm<n>, [self+0x10c+4n]
        b.push_back(0xC3);                            // ret
        return img.Function(b);
    }
};

void SightsPick() {
    namespace si = dunia::sights;
    {
        PickImage p;
        const std::uintptr_t fn = p.Pick(0x17d);
        const si::Result r = si::Discover(p.img, p.img.module, p.img);
        CHECK(r.found && r.found->function == fn && r.found->pawn == p.pawn && r.found->block == p.block && r.found->at == 0x17du &&
              r.found->test == fn + PickImage::kTestAt && r.found->holder == 0x70 && r.found->offset == 0x1e0);
        if (!r.found) std::printf("  sights pick: %s\n", r.why.c_str());
    }
    {
        // Primal's byte, and beside it the getter form, which stores the
        // offset rather than adding `this`'s to it and is not counted.
        PickImage p;
        p.Pick(0x185, 6, false, 0, true);
        const std::uintptr_t fn = p.Pick(0x185, 6, true, 0, true);
        const si::Result r = si::Discover(p.img, p.img.module, p.img);
        CHECK(r.found && r.found->function == fn && r.found->at == 0x185u);
    }
    {
        // The adds read from a register other than the pick's `this`.
        PickImage p;
        p.Pick(0x17d, 7);
        const si::Result r = si::Discover(p.img, p.img.module, p.img);
        CHECK(!r.found && r.why.find("block of the pawn") != std::string::npos);
    }
    {
        // The byte read from what is not an accessor.
        PickImage p;
        p.Pick(0x17d, 6, true, p.notBlock);
        CHECK(!si::Discover(p.img, p.img.module, p.img).found);
    }
    {
        // Two picks: which one is the camera's is not told.
        PickImage p;
        p.Pick(0x17d);
        p.Pick(0x17d);
        const si::Result r = si::Discover(p.img, p.img.module, p.img);
        CHECK(!r.found && r.why.find("2 tests") != std::string::npos);
    }
    {
        PickImage p;
        const si::Result r = si::Discover(p.img, p.img.module, p.img);
        CHECK(!r.found && r.why.find("0 tests") != std::string::npos);
    }
}

// A wall check cast a frame ago, read for the lean asked now.
void LeanAnswer() {
    namespace dl = dunia::lean;
    using V = cameraunlock::math::Vec3;
    const V east(1, 0, 0);
    dl::Answer wall{V(0, 0, 0), east, true, 20.0f, 70.0f};
    // The eye has come 5 cm toward the wall since: 15 cm left.
    auto o = dl::Reuse(wall, V(5, 0, 0), east, 30.0f);
    CHECK(o.queried && o.blocked && Near(o.distance, 15.0, 1e-4));
    // Past the wall's distance: held at the eye, never through it.
    o = dl::Reuse(wall, V(25, 0, 0), east, 30.0f);
    CHECK(o.queried && o.blocked && o.distance == 0.0f);
    // Sideways movement does not change the distance along the way.
    o = dl::Reuse(wall, V(0, 8, 0), east, 30.0f);
    CHECK(o.blocked && Near(o.distance, 20.0, 1e-4));
    // Clear for 70 cm: a 30 cm lean passes, and still after the eye came 30 cm on.
    const dl::Answer clear{V(0, 0, 0), east, false, 0.0f, 70.0f};
    o = dl::Reuse(clear, V(0, 0, 0), east, 30.0f);
    CHECK(o.queried && !o.blocked);
    o = dl::Reuse(clear, V(30, 0, 0), east, 30.0f);
    CHECK(o.queried && !o.blocked);
    // The eye has come further than the margin: only what was checked is allowed.
    o = dl::Reuse(clear, V(50, 0, 0), east, 30.0f);
    CHECK(o.blocked && Near(o.distance, 20.0, 1e-4));
    // A way 45 degrees off still reads the answer; one 90 degrees off holds the lean.
    o = dl::Reuse(wall, V(0, 0, 0), V(0.70710678f, 0.70710678f, 0), 30.0f);
    CHECK(o.blocked && Near(o.distance, 20.0, 1e-4));
    o = dl::Reuse(clear, V(0, 0, 0), V(0, 1, 0), 30.0f);
    CHECK(o.queried && o.blocked && o.distance == 0.0f);
}

// The game's own eye tracking is off while head tracking is on: in Far Cry 5 it
// turned the aim 13 degrees up to the gaze each time the sights came up. After,
// the game sets it from its options.
void EyeTrackerHold() {
    using dunia::eyetracker::Change;
    dunia::eyetracker::Hold hold;
    std::uint8_t tracker[2] = {0, 0};  // active, found
    // The game's own update with a tracker answering.
    const auto game = [&](bool option) {
        if (tracker[1]) return;
        tracker[1] = 1;
        tracker[0] = option;
    };
    CHECK(hold.Update(tracker, false) == Change::None);
    CHECK(hold.Update(tracker, true) == Change::None);
    // Never active: nothing is given back.
    CHECK(hold.Update(tracker, false) == Change::None && tracker[0] == 0);
    // Head tracking off leaves an active one alone.
    tracker[0] = tracker[1] = 1;
    CHECK(hold.Update(tracker, false) == Change::None && tracker[0] == 1);
    CHECK(hold.Update(tracker, true) == Change::Off && tracker[0] == 0 && tracker[1] == 1);
    CHECK(hold.Update(tracker, true) == Change::None && tracker[0] == 0);
    // Found again, the game sets it again: cleared each time, said once.
    tracker[0] = 1;
    CHECK(hold.Update(tracker, true) == Change::None && tracker[0] == 0);
    CHECK(hold.Update(tracker, false) == Change::Back && tracker[0] == 0);
    game(true);
    CHECK(hold.Update(tracker, false) == Change::None && tracker[0] == 1 && tracker[1] == 1);
    // Turned off in the game's options while held: it stays off after.
    CHECK(hold.Update(tracker, true) == Change::Off);
    CHECK(hold.Update(tracker, false) == Change::Back);
    game(false);
    CHECK(hold.Update(tracker, false) == Change::None && tracker[0] == 0 && tracker[1] == 1);
    tracker[0] = 1;
    // Unplugged while held: the game finds it when it is back.
    CHECK(hold.Update(tracker, true) == Change::Off);
    tracker[1] = 0;
    CHECK(hold.Update(tracker, false) == Change::None && tracker[0] == 0);
    game(true);
    CHECK(hold.Update(tracker, false) == Change::None && tracker[0] == 1);
}

}  // namespace

// A weapon's reticle update, written by hand from what ReadSite reads, in the
// shape seen in Far Cry 6: the weapon kept in rdi, the crosshair's place lea'd
// into rbx, and the publish behind a threshold test on the y half.
Bytes ReticleUpdate(std::uint32_t position, std::uint32_t property, bool shortJump, std::uint8_t yHalf) {
    const Bytes publish = Cat({{0x48, 0x8D, 0x8F}, Disp32(property),  // lea rcx, [rdi+property]
                               {0x48, 0x8B, 0xD3},                     // mov rdx, rbx
                               kCall});                                // call
    const Bytes jbe = shortJump ? Bytes{0x76, std::uint8_t(publish.size())}                                      // jbe rel8
                                : Cat({{0x0F, 0x86}, Disp32(static_cast<std::uint32_t>(publish.size()))});  // jbe rel32
    return Cat({{0x48, 0x8B, 0xF9},                    // mov rdi, rcx
                {0x48, 0x8D, 0x9F}, Disp32(position),  // lea rbx, [rdi+position]
                {0xF3, 0x0F, 0x10, 0x43, yHalf},       // movss xmm0, [rbx+y]
                {0xF3, 0x41, 0x0F, 0x5C, 0xC4},        // subss xmm0, xmm12
                {0x0F, 0x54, 0xC7},                    // andps xmm0, xmm7
                {0x41, 0x0F, 0x2F, 0xC0},              // comiss xmm0, xmm8
                jbe,                                   // jbe past the publish
                publish,
                {0xC3}});                              // ret
}

// A weapon's reticle update, written by hand from what ReadCopySite reads, in
// the shape seen in Far Cry 5 and New Dawn: the weapon kept in rdi, and its
// place published on every call as a copy on the stack, at [rbp+0x88] in Far
// Cry 5 and [rsp+0x58] in New Dawn. `yAt` is where the y half is loaded from,
// `swapStores` puts the y half's store first, `crossStores` stores each half at
// the other's place, `r8` keeps the weapon in r8 (the loads take a REX prefix).
Bytes ReticleCopyUpdate(std::uint32_t position, std::uint32_t property, bool rsp, std::uint32_t yAt, bool swapStores,
                        bool crossStores = false, bool r8 = false) {
    const Bytes leaCopy = rsp ? Bytes{0x48, 0x8D, 0x54, 0x24, 0x58}                      // lea rdx, [rsp+0x58]
                              : Cat({{0x48, 0x8D, 0x95}, Disp32(0x88)});                  // lea rdx, [rbp+0x88]
    const std::uint8_t x = crossStores ? 0x0C : 0x04, y = crossStores ? 0x04 : 0x0C;  // the ModRM reg field: xmm0 or xmm1
    const Bytes storeX = rsp ? Bytes{0xF3, 0x0F, 0x11, std::uint8_t(0x40 | x), 0x24, 0x58}           // movss [rsp+0x58], xmm0
                             : Cat({{0xF3, 0x0F, 0x11, std::uint8_t(0x81 | x)}, Disp32(0x88)});       // movss [rbp+0x88], xmm0
    const Bytes storeY = rsp ? Bytes{0xF3, 0x0F, 0x11, std::uint8_t(0x40 | y), 0x24, 0x5C}           // movss [rsp+0x5c], xmm1
                             : Cat({{0xF3, 0x0F, 0x11, std::uint8_t(0x81 | y)}, Disp32(0x8C)});       // movss [rbp+0x8c], xmm1
    const Bytes loadX = r8 ? Cat({{0xF3, 0x41, 0x0F, 0x10, 0x80}, Disp32(position)})   // movss xmm0, [r8+position]
                           : Cat({{0xF3, 0x0F, 0x10, 0x87}, Disp32(position)});        // movss xmm0, [rdi+position]
    const Bytes leaProperty = r8 ? Cat({{0x49, 0x8D, 0x88}, Disp32(property)})         // lea rcx, [r8+property]
                                 : Cat({{0x48, 0x8D, 0x8F}, Disp32(property)});        // lea rcx, [rdi+property]
    const Bytes loadY = r8 ? Cat({{0xF3, 0x41, 0x0F, 0x10, 0x88}, Disp32(yAt)})        // movss xmm1, [r8+y]
                           : Cat({{0xF3, 0x0F, 0x10, 0x8F}, Disp32(yAt)});             // movss xmm1, [rdi+y]
    return Cat({r8 ? Bytes{0x4C, 0x8B, 0xC1} : Bytes{0x48, 0x8B, 0xF9},  // mov r8, rcx / mov rdi, rcx
                loadX,
                leaProperty,
                loadY,
                leaCopy,
                swapStores ? storeY : storeX,
                swapStores ? storeX : storeY,
                kCall,     // call
                {0xC3}});  // ret
}

// A crosshair component update, written by hand from what ReadEventSite
// reads, in the shape seen in Far Cry Primal as it runs: the component kept in
// rdi, its owner asked for on +0x70 and kept in r14, the flag +0x3b4 tested,
// then an event built on the stack at
// [rsp+0x60] (rbp = rsp+0x100) and sent through slot 0x58 of the owner's
// [[+0x10]+0x10]. The globals, the event's vtable and the sign mask live in the
// image's data, at `data`. `negate` false sends y as kept; `mask` is the
// constant y is xor'd with; `twice` sends the same event a second time;
// `slot` is the dispatcher's slot byte; `callAfterEntity` puts a call after the
// entity is loaded into rcx; `zeroOverwritten` writes esi after it is zeroed
// (`setcc` with setne sil); `wideStore` puts a movaps into the event's room;
// `componentReused` writes rdi before the flag's test, `otherInRdi` after it.
struct EventShape {
    bool negate = true;
    std::uint32_t mask = 0x80000000u;
    bool twice = false;
    std::uint8_t slot = 0x58;
    bool callAfterEntity = false;
    bool zeroOverwritten = false;
    bool setcc = false;
    bool wideStore = false;
    bool componentReused = false;  // before the flag's test
    bool otherInRdi = false;       // after it
    bool byteField = false;  // Far Cry 4's mov byte [rsp+0x74], sil
    bool secondLea = false;    // another lea rax, [rip+x] stored off the stack after the vtable's store
    bool ownerChain = false;   // the getter's argument read through [rcx+8] first
    bool chkstk = false;       // the frame sized by a call before `sub rsp, rax`
    bool branchToStore = false;  // a jump from before the xor landing between it and the zero's store
    bool loopAfterZero = false;  // a jump from inside that stretch, landing inside it
    bool testsAccumulator = false;  // test al, 1; test ax, 1; test eax, 1 before the flag's test
    std::uint8_t moffsLoad = 0;  // A0 or A1: mov al or eax, [moffs64] between the vtable's lea and its store
};
std::uintptr_t ReticleEventUpdate(Image& img, std::uintptr_t data, const EventShape& shape = {}, std::uintptr_t* epilogueOut = nullptr) {
    const std::uintptr_t start = img.Next();
    Bytes body;
    // A rip-relative operand: the instruction `head` + disp32 + `tail` reads `target`.
    const auto rip = [&](const Bytes& head, std::uintptr_t target, const Bytes& tail = {}) {
        const std::uintptr_t end = start + body.size() + head.size() + 4 + tail.size();
        const Bytes bytes = Cat({head, Disp32(static_cast<std::uint32_t>(static_cast<std::int64_t>(target) - static_cast<std::int64_t>(end))), tail});
        body.insert(body.end(), bytes.begin(), bytes.end());
    };
    const auto put = [&](const Bytes& b) { body.insert(body.end(), b.begin(), b.end()); };
    const std::uintptr_t g1 = data, g2 = data + 8, vtable = data + 0x10, mask = data + 0x20;
    img.Put(g1, Disp32(0xFFFFFFFFu));
    img.Put(g2, {0x01, 0x00});
    img.Put(mask, Disp32(shape.mask));
    put({0x55,                                            // push rbp
         0x56,                                            // push rsi
         0x57,                                            // push rdi
         0x41, 0x56});                                    // push r14
    put({0x48, 0x8D, 0x6C, 0x24, 0xF8});                  // lea rbp, [rsp-8]
    if (shape.chkstk) {
        put({0xB8, 0x08, 0x01, 0x00, 0x00});              // mov eax, 0x108
        put(kCall);                                       // call __chkstk
        put({0x48, 0x2B, 0xE0});                          // sub rsp, rax
    } else {
        put({0x48, 0x81, 0xEC, 0x08, 0x01, 0x00, 0x00});  // sub rsp, 0x108
    }
    put({0x48, 0x8B, 0xF9});                              // mov rdi, rcx
    if (shape.ownerChain) put({0x48, 0x8B, 0x49, 0x08});  // mov rcx, [rcx+8]
    put({0x48, 0x8B, 0x49, 0x70});                        // mov rcx, [rcx+0x70]
    put(kCall);                                           // call the owner getter
    put({0x4C, 0x8B, 0xF0});                              // mov r14, rax
    if (shape.componentReused) put({0xBF, 0x05, 0x00, 0x00, 0x00});  // mov edi, 5
    if (shape.testsAccumulator) put({0xA8, 0x01, 0x66, 0xA9, 0x01, 0x00, 0xA9, 0x01, 0x00, 0x00, 0x00});  // A8 ib, 66 A9 iw, A9 id
    if (shape.branchToStore) put({0xEB, 0x02});           // jmp over the xor
    put({0x33, 0xF6});                                    // xor esi, esi
    if (shape.zeroOverwritten) put(shape.setcc ? Bytes{0x40, 0x0F, 0x95, 0xC6} : Bytes{0xBE, 0x01, 0x00, 0x00, 0x00});  // setne sil / mov esi, 1
    put({0x80, 0xBF, 0xB4, 0x03, 0x00, 0x00, 0x00});      // cmp byte [rdi+0x3b4], 0
    put({0x0F, 0x84, 0, 0, 0, 0});                        // je epilogue, its offset put in below
    const std::size_t je = body.size();
    rip({0xF3, 0x44, 0x0F, 0x10, 0x25}, mask);            // movss xmm12, [rip+mask]
    if (shape.loopAfterZero) put({0xEB, 0x00});           // jmp to the next instruction, inside the zero's stretch
    for (int send = 0; send < (shape.twice ? 2 : 1); ++send) {
        rip({0x8B, 0x05}, g1);                            // mov eax, [rip+g1]
        put({0x49, 0x8B, 0x4E, 0x10});                    // mov rcx, [r14+0x10]
        if (shape.callAfterEntity) put(kCall);            // call
        if (shape.wideStore) put({0x0F, 0x29, 0x44, 0x24, 0x60});  // movaps [rsp+0x60], xmm0
        put(Cat({{0xF3, 0x0F, 0x10, 0x8F}, Disp32(0x3c4)}));  // movss xmm1, [rdi+0x3c4]
        put(Cat({{0xF3, 0x0F, 0x10, 0x87}, Disp32(0x3c0)}));  // movss xmm0, [rdi+0x3c0]
        put({0x89, 0x44, 0x24, 0x6C});                    // mov [rsp+0x6c], eax
        rip({0x0F, 0xB7, 0x05}, g2);                      // movzx eax, word [rip+g2]
        put({0xF3, 0x0F, 0x11, 0x45, 0x80});              // movss [rbp-0x80], xmm0
        if (shape.negate) put({0x41, 0x0F, 0x57, 0xCC});  // xorps xmm1, xmm12
        put({0xF3, 0x0F, 0x11, 0x4D, 0x84});              // movss [rbp-0x7c], xmm1
        put({0x66, 0x89, 0x44, 0x24, 0x72});              // mov [rsp+0x72], ax
        put({0x48, 0xC7, 0x44, 0x24, 0x78, 0xFF, 0xFF, 0xFF, 0xFF});  // mov qword [rsp+0x78], -1
        put({0x89, 0x74, 0x24, 0x68});                    // mov [rsp+0x68], esi
        put({0x66, 0x89, 0x74, 0x24, 0x70});              // mov [rsp+0x70], si
        if (shape.byteField) put({0x40, 0x88, 0x74, 0x24, 0x74});  // mov [rsp+0x74], sil
        rip({0x48, 0x8D, 0x05}, vtable);                  // lea rax, [rip+vtable]
        put({0x48, 0x8D, 0x54, 0x24, 0x60});              // lea rdx, [rsp+0x60]
        if (shape.moffsLoad) put(Cat({{shape.moffsLoad}, Disp32(static_cast<std::uint32_t>(g1)), Disp32(static_cast<std::uint32_t>(g1 >> 32))}));
        put({0x48, 0x89, 0x44, 0x24, 0x60});              // mov [rsp+0x60], rax
        if (shape.secondLea) {
            rip({0x48, 0x8D, 0x05}, data + 0x30);         // lea rax, [rip+other]
            put({0x48, 0x89, 0x47, 0x18});                // mov [rdi+0x18], rax
        }
        put({0x48, 0x8B, 0x01});                          // mov rax, [rcx]
        put({0x48, 0x89, 0x44, 0x24, 0x78});              // mov [rsp+0x78], rax
        put({0x48, 0x8B, 0x49, 0x10});                    // mov rcx, [rcx+0x10]
        put({0x48, 0x8B, 0x01});                          // mov rax, [rcx]
        put({0xFF, 0x50, shape.slot});                    // call [rax+slot]
        if (shape.otherInRdi) put({0x48, 0x8B, 0x7E, 0x08});  // mov rdi, [rsi+8], as Far Cry 4's scripted path ends
    }
    const std::size_t epilogue = body.size();
    const Bytes rel = Disp32(static_cast<std::uint32_t>(epilogue - je));
    std::copy(rel.begin(), rel.end(), body.begin() + static_cast<std::ptrdiff_t>(je - 4));
    put({0x0F, 0x28, 0xBC, 0x24, 0xE0, 0x00, 0x00, 0x00}); // movaps xmm7, [rsp+0xe0]
    put({0x48, 0x81, 0xC4, 0x08, 0x01, 0x00, 0x00});      // add rsp, 0x108
    put({0x41, 0x5E,                                      // pop r14
         0x5F,                                            // pop rdi
         0x5E,                                            // pop rsi
         0x5D,                                            // pop rbp
         0xC3});                                          // ret
    if (epilogueOut) *epilogueOut = start + epilogue;
    const std::uintptr_t at = img.Function(body);
    CHECK(at == start);
    return at;
}

void Reticle() {
    namespace rt = dunia::reticle;
    const std::uintptr_t data = Image::kBase + Image::kCode;
    {
        // Far Cry Primal: the event form.
        Image img;
        std::uintptr_t epilogue = 0;
        const std::uintptr_t at = ReticleEventUpdate(img, data, {}, &epilogue);
        const rt::Result r = rt::Discover(img, img.module, img);
        CHECK(r.found && r.found->update == at && r.found->position == 0x3c0 && r.found->event);
        CHECK(r.found && r.found->event && r.found->event->done == epilogue && r.found->event->component == 7 &&
              r.found->event->owner == 14 && r.found->event->gate == at + 0x29);
        if (r.found && r.found->event) {
            const rt::Event& e = *r.found->event;
            // kCall's target is the instruction after it, `mov r14, rax`, 0x1d bytes in.
            CHECK(e.flag == 0x3b4 && e.ownerField == 0x70 && e.ownerGetter == at + 0x1d);
            CHECK(e.entity == 0x10 && e.dispatcher == 0x10 && e.dispatchCall == 0x58);
            CHECK(e.vtable == data + 0x10 && e.id == 0x18 && e.xy == 0x20 && e.size == 0x28);
            CHECK(e.fieldCount == 4);
            bool global4 = false, global2 = false, zero4 = false, zero2 = false;
            for (std::size_t i = 0; i < e.fieldCount; ++i) {
                const rt::EventField& f = e.fields[i];
                global4 |= f.at == 0xc && f.size == 4 && f.global == data;
                global2 |= f.at == 0x12 && f.size == 2 && f.global == data + 8;
                zero4 |= f.at == 0x8 && f.size == 4 && !f.global && f.value == 0;
                zero2 |= f.at == 0x10 && f.size == 2 && !f.global && f.value == 0;
            }
            CHECK(global4 && global2 && zero4 && zero2);
        }
    }
    {
        // Far Cry 4's byte field from sil: a fifth field, zero.
        Image img;
        ReticleEventUpdate(img, data, EventShape{.byteField = true});
        const rt::Result r = rt::Discover(img, img.module, img);
        CHECK(r.found && r.found->event && r.found->event->fieldCount == 5);
        if (r.found && r.found->event) {
            bool byte = false;
            for (std::size_t i = 0; i < r.found->event->fieldCount; ++i) {
                const rt::EventField& f = r.found->event->fields[i];
                byte |= f.at == 0x14 && f.size == 1 && !f.global && f.value == 0;
            }
            CHECK(byte);
        }
    }
    for (const std::uint8_t op : {std::uint8_t{0xA0}, std::uint8_t{0xA1}}) {
        // mov al or eax, [moffs64] after the vtable's lea: rax no longer holds
        // the vtable when it is stored, so the event's base is not read.
        Image img;
        ReticleEventUpdate(img, data, EventShape{.moffsLoad = op});
        CHECK(!rt::Discover(img, img.module, img).found);
    }
    {
        // test al/ax/eax, imm between the owner's copy and the flag's test
        // writes no register, so the component is still in rdi: found, with
        // the gate 11 bytes on.
        Image img;
        const std::uintptr_t at = ReticleEventUpdate(img, data, EventShape{.testsAccumulator = true});
        const rt::Result r = rt::Discover(img, img.module, img);
        CHECK(r.found && r.found->update == at && r.found->event && r.found->event->component == 7 && r.found->event->owner == 14 &&
              r.found->event->flag == 0x3b4 && r.found->event->gate == at + 0x29 + 11);
    }
    {
        // The component's register reused after the flag's test: found, the
        // gate before it.
        Image img;
        const std::uintptr_t at = ReticleEventUpdate(img, data, EventShape{.otherInRdi = true});
        const rt::Result r = rt::Discover(img, img.module, img);
        CHECK(r.found && r.found->update == at && r.found->event && r.found->event->gate == at + 0x29);
    }
    {
        // A second lea into rax after the vtable's store: the vtable is the
        // one stored at the event's base.
        Image img;
        ReticleEventUpdate(img, data, EventShape{.secondLea = true});
        const rt::Result r = rt::Discover(img, img.module, img);
        CHECK(r.found && r.found->event && r.found->event->vtable == data + 0x10);
    }
    {
        // A jump inside the stretch between the zeroing and its store (Far
        // Cry 4's loops): the zero holds, found.
        Image img;
        ReticleEventUpdate(img, data, EventShape{.loopAfterZero = true});
        CHECK(rt::Discover(img, img.module, img).found);
    }
    {
        // The getter's argument read through another pointer, a frame sized
        // by __chkstk (the rbp stores cannot be placed), and a jump landing
        // between the zeroing and its store: each refused.
        for (const EventShape shape : {EventShape{.ownerChain = true}, EventShape{.chkstk = true}, EventShape{.branchToStore = true}}) {
            Image img;
            ReticleEventUpdate(img, data, shape);
            CHECK(!rt::Discover(img, img.module, img).found);
        }
    }
    {
        // An update that sends the same event twice is one site.
        Image img;
        const std::uintptr_t at = ReticleEventUpdate(img, data, {true, 0x80000000u, true});
        const rt::Result r = rt::Discover(img, img.module, img);
        CHECK(r.found && r.found->update == at && r.found->event);
    }
    {
        // y sent as kept, not negated: not the crosshair's event.
        Image img;
        ReticleEventUpdate(img, data, {false});
        CHECK(!rt::Discover(img, img.module, img).found);
    }
    {
        // y xor'd with something other than the sign bit (an abs mask): refused.
        Image img;
        ReticleEventUpdate(img, data, {true, 0x7FFFFFFFu});
        CHECK(!rt::Discover(img, img.module, img).found);
    }
    {
        // A negative dispatcher slot, a call that loses the entity in rcx
        // before the send, a zero register written again before its stores,
        // a store the parser does not read into the event, and the
        // component's register reused before the flag's test: each refused.
        for (const EventShape shape : {EventShape{.slot = 0xA8}, EventShape{.callAfterEntity = true}, EventShape{.zeroOverwritten = true},
                                       EventShape{.zeroOverwritten = true, .setcc = true}, EventShape{.wideStore = true},
                                       EventShape{.componentReused = true}}) {
            Image img;
            ReticleEventUpdate(img, data, shape);
            CHECK(!rt::Discover(img, img.module, img).found);
        }
    }
    {
        // An event form beside a copy publish: two, refused.
        Image img;
        ReticleEventUpdate(img, data);
        img.Function(ReticleCopyUpdate(0x4e4, 0x9b0, false, 0x4e8, false));
        const rt::Result r = rt::Discover(img, img.module, img);
        CHECK(!r.found && r.why.find("2 functions") != std::string::npos);
    }
    {
        // Far Cry 5: the copy at [rbp+0x88].
        Image img;
        const std::uintptr_t at = img.Function(ReticleCopyUpdate(0x4e4, 0x9b0, false, 0x4e8, false));
        const rt::Result r = rt::Discover(img, img.module, img);
        CHECK(r.found && r.found->update == at && r.found->position == 0x4e4 && r.found->property == 0x9b0 && r.found->insidePublish);
        // kCall's target is the instruction after it: the ret, the last byte.
        CHECK(!r.found || r.found->publish == at + ReticleCopyUpdate(0x4e4, 0x9b0, false, 0x4e8, false).size() - 1);
    }
    {
        // The weapon in r8: the x half's load is 9 bytes.
        Image img;
        const std::uintptr_t at = img.Function(ReticleCopyUpdate(0x4e4, 0x9b0, false, 0x4e8, false, false, true));
        const rt::Result r = rt::Discover(img, img.module, img);
        CHECK(r.found && r.found->update == at && r.found->position == 0x4e4 && r.found->property == 0x9b0);
    }
    {
        // Each half stored at the other's place is not the crosshair.
        Image img;
        img.Function(ReticleCopyUpdate(0x4e4, 0x9b0, false, 0x4e8, false, true));
        CHECK(!rt::Discover(img, img.module, img).found);
    }
    {
        // New Dawn: the copy at [rsp+0x58], the stores either way round.
        Image img;
        const std::uintptr_t at = img.Function(ReticleCopyUpdate(0x4ec, 0xa28, true, 0x4f0, true));
        const rt::Result r = rt::Discover(img, img.module, img);
        CHECK(r.found && r.found->update == at && r.found->position == 0x4ec && r.found->property == 0xa28 && r.found->insidePublish);
    }
    {
        // A copy of something other than one float2 (y not right after x) is not the crosshair.
        Image img;
        img.Function(ReticleCopyUpdate(0x4e4, 0x9b0, false, 0x4ec, false));
        CHECK(!rt::Discover(img, img.module, img).found);
    }
    {
        // A copy publish beside a threshold publish: two, refused.
        Image img;
        img.Function(ReticleCopyUpdate(0x4e4, 0x9b0, false, 0x4e8, false));
        img.Function(ReticleUpdate(0xb74, 0x1340, true, 4));
        const rt::Result r = rt::Discover(img, img.module, img);
        CHECK(!r.found && r.why.find("2 functions") != std::string::npos);
    }
    {
        Image img;
        const std::uintptr_t at = img.Function(ReticleUpdate(0xb74, 0x1340, true, 4));
        const rt::Result r = rt::Discover(img, img.module, img);
        CHECK(r.found && r.found->update == at && r.found->position == 0xb74 && r.found->property == 0x1340 && !r.found->insidePublish);
        CHECK(!r.found || r.found->publish != 0);
    }
    {
        // The near jbe reads the same.
        Image img;
        const std::uintptr_t at = img.Function(ReticleUpdate(0xb74, 0x1340, false, 4));
        const rt::Result r = rt::Discover(img, img.module, img);
        CHECK(r.found && r.found->update == at);
    }
    {
        // A threshold on the x half (+0) is not the crosshair's publish.
        Image img;
        img.Function(ReticleUpdate(0xb74, 0x1340, true, 0));
        CHECK(!rt::Discover(img, img.module, img).found);
    }
    {
        // Two weapons publishing alike are refused.
        Image img;
        img.Function(ReticleUpdate(0xb74, 0x1340, true, 4));
        img.Function(ReticleUpdate(0xb80, 0x1350, true, 4));
        const rt::Result r = rt::Discover(img, img.module, img);
        CHECK(!r.found && r.why.find("2 functions") != std::string::npos);
    }

    using dunia::frame::V3;
    // Clean and drawn alike: the shot is the middle.
    const rt::View ahead{{1, 2, 3}, {0, 1, 0}, {0, 0, 1}};
    const double t45 = 1.0;  // a 90 degree horizontal view
    auto mid = rt::AimOnDrawn(ahead, ahead, 50, t45, 16.0 / 9.0);
    CHECK(mid && Near((*mid)[0], 0.0, 1e-6) && Near((*mid)[1], 0.0, 1e-6));
    // The head turned 45 degrees right (forward toward +X): the shot, straight
    // on, is at the left edge.
    const float h = static_cast<float>(std::sqrt(0.5));
    const rt::View right{{1, 2, 3}, {h, h, 0}, {0, 0, 1}};
    auto left = rt::AimOnDrawn(ahead, right, 50, t45, 16.0 / 9.0);
    CHECK(left && Near((*left)[0], -1.0, 1e-5) && Near((*left)[1], 0.0, 1e-5));
    // Looking up by atan(0.5): the shot is below the middle, by 0.5 of the
    // half-height's tangent scaled by the aspect.
    const float c = static_cast<float>(1 / std::sqrt(1.25)), sn = static_cast<float>(0.5 / std::sqrt(1.25));
    const rt::View up{{1, 2, 3}, {0, c, sn}, {0, -sn, c}};
    auto below = rt::AimOnDrawn(ahead, up, 50, t45, 2.0);
    CHECK(below && Near((*below)[0], 0.0, 1e-5) && Near((*below)[1], 0.5 * 2.0, 1e-5));
    // An eye moved 0.5 m right, the shot 5 m out: it sits 0.1 of the frame left.
    const rt::View leaned{{1.5f, 2, 3}, {0, 1, 0}, {0, 0, 1}};
    auto beside = rt::AimOnDrawn(ahead, leaned, 5, t45, 1.0);
    CHECK(beside && Near((*beside)[0], -0.1, 1e-5));
    {
        // A render camera holding a view matrix, an orthographic matrix and
        // the inverse of the perspective before the perspective itself: the
        // perspective's x scale says the angle drawn.
        const double aspect = 1024.0 / 576.0, tanH = 0.77;
        std::array<float, 0xf0> cam{};
        const auto put = [&](std::size_t at, std::array<float, 16> m) { std::copy(m.begin(), m.end(), cam.begin() + at); };
        put(4, {1, 0, 0, 0, 0, 0, 1, 0, 0, 1, 0, 0, 5, 6, 7, 1});
        put(20, {float(2 / 1024.0), 0, 0, 0, 0, float(2 / 576.0), 0, 0, 0, 0, 0.001f, 0, 0, 0, 0, 1});
        put(36, {float(tanH), 0, 0, 0, 0, float(tanH / aspect), 0, 0, 0, 0, 0, -9, 0, 0, 1, 1});
        put(60, {float(1 / tanH), 0, 0, 0, 0, float(aspect / tanH), 0, 0, 0, 0, 1.0001f, 1, 0, 0, -0.1f, 0});
        const auto t = rt::ProjectionTanHalf(cam.data(), cam.size(), aspect);
        CHECK(t.found == 1 && t.tanHalf && Near(*t.tanHalf, tanH, 1e-5));
        // Transposed (w from depth in the last row) reads alike.
        std::array<float, 16> tr{float(1 / tanH), 0, 0, 0, 0, float(aspect / tanH), 0, 0, 0, 0, 1.0001f, -0.1f, 0, 0, 1, 0};
        const auto t2 = rt::ProjectionTanHalf(tr.data(), tr.size(), aspect);
        CHECK(t2.tanHalf && Near(*t2.tanHalf, tanH, 1e-5));
        // At another aspect, or with none there, nothing.
        CHECK(!rt::ProjectionTanHalf(cam.data(), cam.size(), 4.0 / 3.0).tanHalf);
        const auto none = rt::ProjectionTanHalf(cam.data(), 60, aspect);
        CHECK(none.found == 0 && !none.tanHalf);
        // A second copy of the same projection agrees; one at another angle
        // leaves the angle unknown.
        put(100, {float(1 / tanH), 0, 0, 0, 0, float(aspect / tanH), 0, 0, 0, 0, 1.0001f, 1, 0, 0, -0.1f, 0});
        const auto twice = rt::ProjectionTanHalf(cam.data(), cam.size(), aspect);
        CHECK(twice.found == 2 && twice.tanHalf && Near(*twice.tanHalf, tanH, 1e-5));
        const double other = 1.2;
        put(140, {float(1 / other), 0, 0, 0, 0, float(aspect / other), 0, 0, 0, 0, 1.0001f, 1, 0, 0, -0.1f, 0});
        const auto differ = rt::ProjectionTanHalf(cam.data(), cam.size(), aspect);
        CHECK(differ.found == 3 && !differ.tanHalf);
    }
    {
        // A 32:9 picture drawn 112.8 degrees across, as Far Cry 6 draws one
        // with 75 degrees in its source camera's field: read off the render
        // camera, its angle puts the shot straight ahead with the head turned
        // 30 degrees tan(30)/tan(56.4) of the half-width left, not the
        // tan(30)/tan(37.5) the source camera's field would say.
        const double wide = 32.0 / 9.0, tanWide = std::tan(112.8 / 2 / 57.29577951308232);
        std::array<float, 64> render{};
        render.fill(7.5f);
        float* m = render.data() + 20;
        std::fill(m, m + 16, 0.0f);
        m[0] = float(1 / tanWide);
        m[5] = float(wide / tanWide);
        m[10] = 0.001f;
        m[11] = 1;
        m[14] = 0.1f;
        const auto read = rt::ProjectionTanHalf(render.data(), render.size(), wide);
        CHECK(read.found == 1 && read.tanHalf && Near(*read.tanHalf, tanWide, 1e-5));
        const float c30 = float(std::cos(30 / 57.29577951308232)), s30 = float(std::sin(30 / 57.29577951308232));
        const rt::View turned{{1, 2, 3}, {s30, c30, 0}, {0, 0, 1}};
        const auto on = rt::AimOnDrawn(ahead, turned, 50, *read.tanHalf, wide);
        CHECK(on && Near((*on)[0], -std::tan(30 / 57.29577951308232) / tanWide, 1e-4));
        const auto byField = rt::AimOnDrawn(ahead, turned, 50, std::tan(37.5 / 57.29577951308232), wide);
        CHECK(byField && (*byField)[0] < (*on)[0] - 0.3);
    }
    // Straight behind the drawn eye: nothing, there is no side to point to.
    const rt::View back{{1, 2, 3}, {0, -1, 0}, {0, 0, 1}};
    CHECK(!rt::AimOnDrawn(ahead, back, 50, t45, 1.0));
    // The head turned 135 degrees right: the shot is behind and to the left,
    // so the crosshair sits on the left edge.
    const rt::View farRight{{1, 2, 3}, {h, -h, 0}, {0, 0, 1}};
    auto edge = rt::AimOnDrawn(ahead, farRight, 50, t45, 16.0 / 9.0);
    CHECK(edge && Near((*edge)[0], -1.0, 1e-5) && Near((*edge)[1], 0.0, 1e-5));
    CHECK(!rt::AimOnDrawn(ahead, ahead, 50, 0, 1.0));

    // Through a point of the picture: the middle is the view itself, and any
    // point projects back onto itself, in a level view and a turned one.
    const auto still = rt::Through(ahead, 0, 0, t45, 2.0);
    CHECK(still && Near(still->forward.x, 0, 1e-6) && Near(still->forward.y, 1, 1e-6) && Near(still->forward.z, 0, 1e-6));
    for (const rt::View& v : {ahead, right, up}) {
        const auto aimed = rt::Through(v, 0.5, -0.25, t45, 2.0);
        CHECK(aimed && aimed->eye.x == v.eye.x && aimed->up.z == v.up.z);
        const auto onto = rt::AimOnDrawn(*aimed, v, 50, t45, 2.0);
        CHECK(onto && Near((*onto)[0], 0.5, 1e-5) && Near((*onto)[1], -0.25, 1e-5));
    }
    // Right of the middle by the half-width is 45 degrees right in a 90
    // degree view; below it is down.
    const auto r45 = rt::Through(ahead, 1, 0, t45, 1.0);
    CHECK(r45 && Near(r45->forward.x, h, 1e-6) && Near(r45->forward.y, h, 1e-6));
    const auto down = rt::Through(ahead, 0, 0.5, t45, 1.0);
    CHECK(down && down->forward.z < 0);
    // A turret's crosshair below the middle, the head turned 45 degrees right:
    // it moves left with the shot, and stays below the middle.
    const auto turret = rt::Through(ahead, 0, 0.3, t45, 16.0 / 9.0);
    const auto turned = turret ? rt::AimOnDrawn(*turret, right, 50, t45, 16.0 / 9.0) : std::nullopt;
    CHECK(turned && (*turned)[0] < -0.9f && (*turned)[1] > 0.3f);
    CHECK(!rt::Through(ahead, 0, 0, 0, 1.0));
}

// A weapon update (dunia_reticle_discovery.h SiteX86), written by hand from
// what ReadSiteX86 reads, in the order seen in Far Cry 3 Blood Dragon: the
// owner fetched and kept, the scripted flag tested, the owner asked whether it
// is a player, the place loaded and its y flipped, the message made and sent,
// the flag cleared, `ret 4`. It holds the 40 instructions ReadSiteX86 asks for
// and one more. `vtable` is the message's; `cleared` false leaves the flag up
// at the end.
Bytes WeaponUpdateShape(std::uint32_t vtable, std::uint32_t mask, bool cleared = true) {
    return Cat({{0x8B, 0xF1},                                      // mov esi, ecx: the weapon
                {0x8B, 0x4E, 0x60},                                // mov ecx, [esi+0x60]
                kCall,                                             // call getter
                {0x89, 0x45, 0xFC},                                // mov [ebp-4], eax: the owner
                {0x85, 0xC0},                                      // test eax, eax
                {0xF3, 0x0F, 0x11, 0x8E, 0xBC, 0x02, 0x00, 0x00},  // movss [esi+0x2bc], xmm1
                {0xF3, 0x0F, 0x11, 0x86, 0xC0, 0x02, 0x00, 0x00},  // movss [esi+0x2c0], xmm0
                {0x80, 0xBE, 0xB0, 0x02, 0x00, 0x00, 0x00},        // cmp byte [esi+0x2b0], 0
                {0x8B, 0x45, 0xFC},                                // mov eax, [ebp-4]
                {0x8B, 0x78, 0x40},                                // mov edi, [eax+0x40]
                {0x85, 0xFF},                                      // test edi, edi
                {0x8B, 0x07},                                      // mov eax, [edi]
                {0x8B, 0xCF},                                      // mov ecx, edi
                {0xFF, 0x50, 0x18},                                // call [eax+0x18]
                {0x8B, 0xC8},                                      // mov ecx, eax
                kCall,                                             // call toCharacter
                {0x50},                                            // push eax
                kCall,                                             // call asPlayer
                {0x59},                                            // pop ecx
                {0xF3, 0x0F, 0x10, 0x86, 0xC0, 0x02, 0x00, 0x00},  // movss xmm0, [esi+0x2c0]
                {0x0F, 0x57, 0x05}, Disp32(mask),                  // xorps xmm0, [mask]
                {0x8D, 0x4D, 0x90},                                // lea ecx, [ebp-0x70]
                {0xF3, 0x0F, 0x11, 0x4D, 0xE8},                    // movss [ebp-0x18], xmm1
                kCall,                                             // call ctor
                {0x8B, 0x45, 0xFC},                                // mov eax, [ebp-4]
                {0x8B, 0x40, 0x04},                                // mov eax, [eax+4]
                {0xF3, 0x0F, 0x11, 0x45, 0xA8},                    // movss [ebp-0x58], xmm0
                {0xC7, 0x45, 0x90}, Disp32(vtable),                // mov [ebp-0x70], vtable
                {0xF3, 0x0F, 0x11, 0x45, 0xAC},                    // movss [ebp-0x54], xmm0
                {0x8B, 0x08},                                      // mov ecx, [eax]
                {0x89, 0x4D, 0xA0},                                // mov [ebp-0x60], ecx
                {0x8B, 0x48, 0x04},                                // mov ecx, [eax+4]
                {0x89, 0x4D, 0xA4},                                // mov [ebp-0x5c], ecx
                {0x8B, 0x40, 0x0C},                                // mov eax, [eax+0xc]
                {0x8B, 0x10},                                      // mov edx, [eax]
                {0x8D, 0x4D, 0x90},                                // lea ecx, [ebp-0x70]
                {0x51},                                            // push ecx
                {0x8B, 0xC8},                                      // mov ecx, eax
                {0xFF, 0x52, 0x28},                                // call [edx+0x28]
                cleared ? Bytes{0xC6, 0x86, 0xB0, 0x02, 0x00, 0x00, 0x00} : Bytes{0x90},  // mov byte [esi+0x2b0], 0
                {0xC2, 0x04, 0x00}});                              // ret 4
}
// Where the update's first call lands: on the instruction after it.
constexpr std::uintptr_t kWeaponUpdateGetter = 10;

// How PlaceUpdate lays out what is around the update.
struct AroundUpdate {
    bool cleared = true;     // the update puts its flag back down
    bool holders = true;     // the slot's and the component's updates call it
    bool inVtable = true;    // the component's update is a vtable entry
    bool ownGetter = true;   // the component asks the update's owner getter
    bool slotKeepsEcx = true;  // the slot hands the update its own `this`
    std::uint8_t componentRet = 8;  // the component's `ret n`
    Bytes ctor = {0x8B, 0xC1,              // mov eax, ecx
                  0x83, 0x60, 0x04, 0x00,  // and dword [eax+4], 0
                  0xC7, 0x00, 0, 0, 0, 0,  // mov dword [eax], 0
                  0x83, 0x48, 0x10, 0xFF,  // or dword [eax+0x10], -1
                  0x83, 0x48, 0x14, 0xFF,  // or dword [eax+0x14], -1
                  0xC3};                   // ret
};

struct PlacedUpdate {
    std::uintptr_t update = 0, slot = 0, component = 0;
};

// The update with the message's constructor it calls and, the arrangement
// seen in Blood Dragon, the weapon slot's update calling it and the weapon
// component's update, a vtable entry, calling that. Both callers are written
// by hand from what ReadHolders reads.
PlacedUpdate PlaceUpdate(Image& img, std::uint32_t vtable, std::uint32_t mask, const AroundUpdate& o = {}) {
    PlacedUpdate p;
    const std::uintptr_t c = img.Function(o.ctor);
    const Bytes body = WeaponUpdateShape(vtable, mask, o.cleared);
    p.update = img.Function(body);
    const Bytes made = {0x8D, 0x4D, 0x90,              // lea ecx, [ebp-0x70]
                        0xF3, 0x0F, 0x11, 0x4D, 0xE8,  // movss [ebp-0x18], xmm1
                        0xE8};                         // call ctor
    const auto hit = std::search(body.begin(), body.end(), made.begin(), made.end());
    const std::uintptr_t call = p.update + static_cast<std::uintptr_t>(hit - body.begin()) + made.size() - 1;
    img.Put(call + 1, Disp32(static_cast<std::uint32_t>(c - (call + 5))));
    if (!o.holders) return p;
    const std::uintptr_t getter = o.ownGetter ? p.update + kWeaponUpdateGetter : c;
    p.slot = img.Next();
    img.Function(Cat({{0x8B, 0xF1},                                                           // mov esi, ecx
                      o.slotKeepsEcx ? Bytes{0x90, 0x90} : Bytes{0x8B, 0xCF},                 // nop x2, or mov ecx, edi
                      {0xE8}, Disp32(static_cast<std::uint32_t>(p.update - (p.slot + 9))),    // call update
                      {0xC2, 0x04, 0x00}}));                                                  // ret 4
    p.component = img.Next();
    img.Function(Cat({{0x8B, 0xF1},                                                              // mov esi, ecx
                      {0x8B, 0x4E, 0x48},                                                        // mov ecx, [esi+0x48]
                      {0xE8}, Disp32(static_cast<std::uint32_t>(p.slot - (p.component + 10))),   // call slot
                      {0x8B, 0xCE},                                                              // mov ecx, esi
                      {0xE8}, Disp32(static_cast<std::uint32_t>(getter - (p.component + 17))),   // call getter
                      {0xC2, o.componentRet, 0x00}}));                                           // ret n
    if (o.inVtable) img.Put(img.module.readonly.front().begin + 0x40, Disp32(static_cast<std::uint32_t>(p.component)));
    return p;
}

void ReticleX86() {
    namespace rt = dunia::reticle;
    constexpr std::uintptr_t kLow = 0x10000000;
    const std::uint32_t vtable = static_cast<std::uint32_t>(kLow + Image::kCode + Image::kData - 0x80);
    const std::uint32_t mask = static_cast<std::uint32_t>(kLow + Image::kCode + 0x40);
    {
        Image img(kLow);
        img.Function({0x90,    // nop
                      0xC3});  // ret
        const PlacedUpdate at = PlaceUpdate(img, vtable, mask);
        const rt::ResultX86 r = rt::DiscoverX86(img, img.module);
        CHECK(r.found.has_value());
        if (r.found) {
            const rt::SiteX86& s = *r.found;
            CHECK(s.update == at.update && s.slotUpdate == at.slot && s.component == at.component && s.slotField == 0x48);
            CHECK(s.ownerGetter == at.update + kWeaponUpdateGetter);
            CHECK(s.flag == 0x2b0 && s.place == 0x2bc && s.ownerField == 0x60);
            CHECK(s.controller == 0x40 && s.controllerCall == 0x18);
            CHECK(s.messageVtable == vtable && s.messageSize == 0x20 && s.messageId == 0x10 && s.messageXy == 0x18);
            CHECK(s.entity == 4 && s.dispatcher == 0xc && s.dispatchCall == 0x28);
            CHECK(img.module.InCode(s.ownerGetter) && img.module.InCode(s.toCharacter) && img.module.InCode(s.asPlayer) &&
                  img.module.InCode(s.messageCtor));
            CHECK(s.ownerGetter != s.toCharacter && s.toCharacter != s.asPlayer && s.asPlayer != s.messageCtor);
        }
    }
    {
        // The message's vtable not in constant data: not the message.
        Image img(kLow);
        PlaceUpdate(img, mask, mask);
        const rt::ResultX86 r = rt::DiscoverX86(img, img.module);
        CHECK(!r.found && r.why.find("1 dispatches") != std::string::npos);
    }
    {
        // The flag left up at the end: not the update.
        Image img(kLow);
        PlaceUpdate(img, vtable, mask, {.cleared = false});
        const rt::ResultX86 r = rt::DiscoverX86(img, img.module);
        CHECK(!r.found && r.why.find("no weapon update sends") != std::string::npos);
    }
    {
        // Two such functions: which one is the weapon's is not known.
        Image img(kLow);
        PlaceUpdate(img, vtable, mask);
        PlaceUpdate(img, vtable, mask);
        const rt::ResultX86 r = rt::DiscoverX86(img, img.module);
        CHECK(!r.found && r.why.find("2 functions") != std::string::npos);
    }
    {
        // Nothing in the module calls it: no proof it starts there.
        Image img(kLow);
        PlaceUpdate(img, vtable, mask, {.holders = false});
        const rt::ResultX86 r = rt::DiscoverX86(img, img.module);
        CHECK(!r.found && r.why.find("no weapon update sends") != std::string::npos);
    }
    {
        // A constructor that writes past the message: not one the hook can
        // make on its own stack.
        Image img(kLow);
        PlaceUpdate(img, vtable, mask, {.ctor = {0x8B, 0xC1,              // mov eax, ecx
                                                 0x83, 0x48, 0x3C, 0xFF,  // or dword [eax+0x3c], -1
                                                 0xC3}});                 // ret
        const rt::ResultX86 r = rt::DiscoverX86(img, img.module);
        CHECK(!r.found && r.why.find("no weapon update sends") != std::string::npos);
    }
    {
        // Called from somewhere besides the weapon slot: which caller runs
        // every frame of play is not known.
        Image img(kLow);
        const PlacedUpdate at = PlaceUpdate(img, vtable, mask);
        CallerX86(img, at.update, 0);
        const rt::ResultX86 r = rt::DiscoverX86(img, img.module);
        CHECK(!r.found && r.why.find("2 calls to the update") != std::string::npos);
    }
    {
        // The component's update in no vtable: not the component's.
        Image img(kLow);
        PlaceUpdate(img, vtable, mask, {.inVtable = false});
        const rt::ResultX86 r = rt::DiscoverX86(img, img.module);
        CHECK(!r.found && r.why.find("vtable") != std::string::npos);
    }
    {
        // The component asking another getter after the slot: its owner is
        // not the one the hook would ask for.
        Image img(kLow);
        PlaceUpdate(img, vtable, mask, {.ownGetter = false});
        const rt::ResultX86 r = rt::DiscoverX86(img, img.module);
        CHECK(!r.found && r.why.find("does not ask its own `this` for the owner") != std::string::npos);
    }
    {
        // The slot changing ecx before the call: the update gets another `this`.
        Image img(kLow);
        PlaceUpdate(img, vtable, mask, {.slotKeepsEcx = false});
        const rt::ResultX86 r = rt::DiscoverX86(img, img.module);
        CHECK(!r.found && r.why.find("its own `this`") != std::string::npos);
    }
    {
        // The component's update taking another number of arguments than
        // the detour passes on.
        for (const std::uint8_t ret : {std::uint8_t{4}, std::uint8_t{0xC}}) {
            Image img(kLow);
            PlaceUpdate(img, vtable, mask, {.componentRet = ret});
            const rt::ResultX86 r = rt::DiscoverX86(img, img.module);
            CHECK(!r.found && r.why.find("`ret 8`") != std::string::npos);
        }
    }
    {
        // The slot's update called from somewhere besides the component.
        Image img(kLow);
        const PlacedUpdate at = PlaceUpdate(img, vtable, mask);
        CallerX86(img, at.slot, 0);
        const rt::ResultX86 r = rt::DiscoverX86(img, img.module);
        CHECK(!r.found && r.why.find("2 calls to the weapon slot's update") != std::string::npos);
    }
    {
        // Nothing of the kind in the 32-bit render camera builder.
        Image img(kLow);
        CallerX86(img, img.Function(Fc3Shape(0x04, 0x64, 0x70, 0x5c)));
        CHECK(!rt::DiscoverX86(img, img.module).found);
    }
}

// A Dunia type getter, instruction for instruction the pattern TypeNameOf
// matches (dunia_pawn_camera_discovery_x86.cpp), which is the shape seen in
// Far Cry 3 Blood Dragon. `jne` is the jump's displacement (0x19 to the
// getter's end).
Bytes TypeGetter(std::uint32_t guard, std::uint32_t info, std::uint32_t name, std::uint8_t jne = 0x19) {
    return Cat({{0xF6, 0x05}, Disp32(guard), {0x01},  // test byte [guard], 1
                {0x56},                               // push esi
                {0xBE}, Disp32(info),                 // mov esi, info
                {0x75, jne},                          // jne done
                {0x83, 0x0D}, Disp32(guard), {0x01},  // or dword [guard], 1
                kCall,                                // call the parent's getter
                {0x50},                               // push eax
                {0x68}, Disp32(name),                 // push name
                {0x8B, 0xCE},                         // mov ecx, esi
                kCall,                                // call register
                {0x8B, 0xC6},                         // done: mov eax, esi
                {0x5E},                               // pop esi
                {0xC3}});                             // ret
}

// A camera update of the shape seen in Far Cry 3 Blood Dragon: a frame, the
// component kept from ecx in a register, its pawn asked for by the very next
// instruction and kept in another, a frame slot, the test and the way out;
// `ret n`. `tested` false leaves out the test of the pawn. The frame and the
// registers are this test's own.
Bytes PawnUpdate(std::uintptr_t at, std::uintptr_t pawn, std::uint16_t ret = 8, bool tested = true) {
    Bytes b = {0x55,              // push ebp
               0x8B, 0xEC,        // mov ebp, esp
               0x83, 0xEC, 0x20,  // sub esp, 0x20
               0x53,              // push ebx
               0x56,              // push esi
               0x8B, 0xD9,        // mov ebx, ecx
               0xE8};             // call pawn
    const Bytes call = Rel32(at + b.size() + 4, pawn);
    b.insert(b.end(), call.begin(), call.end());
    const Bytes rest = tested ? Bytes{0x8B, 0xF0,              // mov esi, eax
                                      0x89, 0x75, 0xF8,        // mov [ebp-8], esi
                                      0x85, 0xF6,              // test esi, esi
                                      0x74, 0x00}              // je
                              : Bytes{0x8B, 0xF0,              // mov esi, eax
                                      0x89, 0x75, 0xF8,        // mov [ebp-8], esi
                                      0x90, 0x90};             // nop x2
    b.insert(b.end(), rest.begin(), rest.end());
    const Bytes out = {0x5E,                                            // pop esi
                       0x5B,                                            // pop ebx
                       0x8B, 0xE5,                                      // mov esp, ebp
                       0x5D,                                            // pop ebp
                       0xC2, std::uint8_t(ret), std::uint8_t(ret >> 8)};  // ret n
    b.insert(b.end(), out.begin(), out.end());
    return b;
}

// The other type getter, instruction for instruction the pattern TypeNameOf2
// matches, which is the shape seen in Far Cry 2. `jne` 0x15 lands on its
// `mov eax, info`.
Bytes TypeGetter2(std::uint32_t info, std::uint32_t name, std::uint8_t jne = 0x15) {
    return Cat({{0x83, 0x3D}, Disp32(info), {0x00},  // cmp dword [info], 0
                {0x75, jne},                         // jne done
                kCall,                               // call the parent's getter
                {0x50},                              // push eax
                {0x68}, Disp32(name),                // push name
                {0xB9}, Disp32(info),                // mov ecx, info
                kCall,                               // call register
                {0xB8}, Disp32(info),                // done: mov eax, info
                {0xC3}});                            // ret
}

// A camera update of the shape seen in Far Cry 2: `this` the second
// interface, the component made `back` bytes from it in a register and put in
// ecx, its pawn asked for and kept in another, tested, kept in a stack slot,
// then with `pick` the component handed to it, and the way out. The stack room
// and the registers are this test's own.
Bytes PawnUpdate2(std::uintptr_t at, std::uintptr_t pawn, std::int8_t back = -4, std::uintptr_t pick = 0) {
    Bytes b = {0x83, 0xEC, 0x30,                // sub esp, 0x30
               0x56,                            // push esi
               0x57,                            // push edi
               0x53,                            // push ebx
               0x8B, 0xF1,                      // mov esi, ecx
               0x8D, 0x7E, std::uint8_t(back),  // lea edi, [esi+back]
               0x8B, 0xCF,                      // mov ecx, edi
               0xE8};                           // call pawn
    const Bytes call = Rel32(at + b.size() + 4, pawn);
    b.insert(b.end(), call.begin(), call.end());
    const Bytes tested = {0x8B, 0xD8,              // mov ebx, eax
                          0x85, 0xDB,              // test ebx, ebx
                          0x89, 0x5C, 0x24, 0x08,  // mov [esp+8], ebx
                          0x74, 0x00};             // je
    b.insert(b.end(), tested.begin(), tested.end());
    if (pick)
        b = Cat({b,
                 {0x8B, 0xCF,                            // mov ecx, edi
                  0xE8}, Rel32(at + b.size() + 7, pick)});  // call pick
    const Bytes out = {0x5B,              // pop ebx
                       0x5F,              // pop edi
                       0x5E,              // pop esi
                       0x83, 0xC4, 0x30,  // add esp, 0x30
                       0xC2, 0x08, 0x00};  // ret 8
    b.insert(b.end(), out.begin(), out.end());
    return b;
}

// The pick of the eye's offset, written by hand from what SightsIn reads, in
// the shape seen in Far Cry 2: the pawn asked for and kept in edi, handed to
// the block's accessor, and one bit of the block's byte +4 tested; with
// `second` the same test of another bit after it.
Bytes SightsPick2(std::uintptr_t at, std::uintptr_t pawn, std::uintptr_t block, std::uint8_t mask, std::uint8_t second = 0) {
    Bytes b = Cat({{0xE8}, Rel32(at + 5, pawn),    // call pawn
                   {0x8B, 0xF8},                   // mov edi, eax
                   {0x8B, 0xCF},                   // mov ecx, edi
                   {0xE8}, Rel32(at + 14, block),  // call block
                   {0xF6, 0x40, 0x04, mask},       // test byte [eax+4], mask
                   {0x74, 0x00}});                 // je
    if (second)
        b = Cat({b, {0x8B, 0xCF},                            // mov ecx, edi
                    {0xE8}, Rel32(at + b.size() + 7, block),  // call block
                    {0xF6, 0x40, 0x04, second},              // test byte [eax+4], second
                    {0x74, 0x00}});                          // je
    return Cat({b, {0xC3}});  // ret
}

// A 32-bit image with the camera's class: its name in constant data, a type
// getter, and a vtable with the getter in slot 1 and the update in slot 5
// (the layout seen in Far Cry 3). `second` is the layout seen in Far Cry 2: the
// destructor in slot 0 stores a second interface's vtable at this + 4, whose
// slot 0 is the update.
struct PawnImage {
    static constexpr std::uintptr_t kLow = 0x10000000;
    Image img{kLow};
    std::uintptr_t ro = kLow + Image::kCode + Image::kData - 0x100;
    std::uintptr_t getter = 0, pawn = 0, update = 0, stub = 0, other = 0, block = 0;
    std::uintptr_t cameraVtable = ro + 0x40, secondVtable = ro + 0xA0;

    struct Options {
        std::uint16_t ret = 8;
        bool tested = true;
        bool thunk = false;
        int names = 1;
        bool second = false;
        bool twoUpdates = false;  // a second function of the update's shape beside it
        std::uint8_t sights = 0;  // with `second`, the bit the update's pick tests
        bool twoSights = false;   // and the pick testing the next bit too
    };

    explicit PawnImage(Options o) {
        const std::uint32_t guard = static_cast<std::uint32_t>(kLow + Image::kCode + 0x10);
        const std::uint32_t info = static_cast<std::uint32_t>(kLow + Image::kCode + 0x20);
        const char name[] = "CCameraPawnComponent";
        img.Put(ro, {0});
        img.Put(ro + 1, Bytes(name, name + sizeof(name)));
        if (o.names > 1) {
            img.Put(ro + 0x80, {0});
            img.Put(ro + 0x81, Bytes(name, name + sizeof(name)));
        }
        stub = img.Function({0xC3});  // ret
        getter = img.Function(o.second ? TypeGetter2(info, static_cast<std::uint32_t>(ro + 1))
                                       : TypeGetter(guard, info, static_cast<std::uint32_t>(ro + 1)));
        pawn = img.Function({0x8B, 0x41, 0x10,  // mov eax, [ecx+0x10]
                             0xC3});            // ret
        block = img.Function({0x8B, 0x41, 0x10,              // mov eax, [ecx+0x10]
                              0x05, 0xD0, 0x02, 0x00, 0x00,  // add eax, 0x2d0
                              0xC3});                        // ret
        std::uintptr_t pick = 0;
        if (o.sights) pick = img.Function(SightsPick2(img.Next(), pawn, block, o.sights, o.twoSights ? std::uint8_t(o.sights << 1) : 0));
        update = img.Function(o.second ? PawnUpdate2(img.Next(), pawn, -4, pick) : PawnUpdate(img.Next(), pawn, o.ret, o.tested));
        if (o.twoUpdates) other = img.Function(o.second ? PawnUpdate2(img.Next(), pawn) : PawnUpdate(img.Next(), pawn, o.ret, o.tested));
        const std::uintptr_t thunkAt = img.Next();
        const std::uintptr_t getterThunk = img.Function(Cat({{0xE9}, Rel32(thunkAt + 5, getter)}));  // jmp getter
        const std::uintptr_t destructor =
            img.Function(Cat({{0x56,                                                        // push esi
                               0x8B, 0xF1,                                                  // mov esi, ecx
                               0xC7, 0x06}, Disp32(static_cast<std::uint32_t>(cameraVtable)),  // mov [esi], vtable
                              {0xC7, 0x46, 0x04}, Disp32(static_cast<std::uint32_t>(secondVtable)),  // mov [esi+4], second
                              {0x5E,                                                        // pop esi
                               0xC2, 0x04, 0x00}}));                                        // ret 4
        const std::uintptr_t firstDestructor =
            img.Function(Cat({{0xC7, 0x01}, Disp32(static_cast<std::uint32_t>(cameraVtable)),  // mov [ecx], vtable
                              {0xC2, 0x04, 0x00}}));                                       // ret 4
        for (int k = 0; k < 6; ++k) {
            std::uintptr_t fn = stub;
            if (k == 0) fn = o.second ? destructor : firstDestructor;
            if (k == 1) fn = o.thunk ? getterThunk : getter;
            if (k == 5 && !o.second) fn = update;
            if (k == 4 && o.twoUpdates && !o.second) fn = other;
            img.Put(cameraVtable + 4 * k, Disp32(static_cast<std::uint32_t>(fn)));
        }
        if (o.second) {
            img.Put(secondVtable, Disp32(static_cast<std::uint32_t>(update)));
            img.Put(secondVtable + 4, Disp32(static_cast<std::uint32_t>(o.twoUpdates ? other : stub)));
        }
    }
};

void PawnCameraX86() {
    namespace pc = dunia::pawn;
    using O = PawnImage::Options;
    {
        PawnImage p(O{});
        CHECK(pc::TypeNameOf(p.img, p.getter) == p.ro + 1);
        CHECK(!pc::TypeNameOf(p.img, p.update));
        const auto call = pc::PawnCallOf(p.img, p.update);
        CHECK(call && call->getter == p.pawn && call->adjust == 0);
        const pc::ResultX86 r = pc::DiscoverX86(p.img, p.img.module);
        CHECK(r.found.has_value());
        if (r.found) {
            CHECK(r.found->getter == p.getter && r.found->vtable == p.cameraVtable && r.found->updateVtable == p.cameraVtable);
            CHECK(r.found->slot == 5 && r.found->update == p.update && r.found->pawn == p.pawn && r.found->adjust == 0);
        } else {
            std::printf("  pawn camera: %s\n", r.why.c_str());
        }
    }
    {
        // The vtable starts at the nearest address before the getter's entry
        // that the code stores into an object, the one a function in its own
        // slots stores back first: a store of the getter's entry itself,
        // which nothing in its slots stores, leaves the getter in slot 1.
        PawnImage p(O{});
        p.img.Function(Cat({{0xC7, 0x01}, Disp32(static_cast<std::uint32_t>(p.cameraVtable + 4)), {0xC3}}));  // mov [ecx], vtable + 4; ret
        const pc::ResultX86 r = pc::DiscoverX86(p.img, p.img.module);
        CHECK(r.found && r.found->vtable == p.cameraVtable && r.found->getterSlot == 1 && r.found->slot == 5);
        // With no destructor storing either, the nearest stored start is taken.
        p.img.Put(p.cameraVtable, Disp32(static_cast<std::uint32_t>(p.stub)));
        const pc::ResultX86 n = pc::DiscoverX86(p.img, p.img.module);
        CHECK(n.found && n.found->vtable == p.cameraVtable + 4 && n.found->getterSlot == 0 && n.found->slot == 4);
    }
    {
        // The getter reached through a jmp in the vtable.
        PawnImage p(O{.thunk = true});
        const pc::ResultX86 r = pc::DiscoverX86(p.img, p.img.module);
        CHECK(r.found && r.found->vtable == p.cameraVtable && r.found->update == p.update);
    }
    {
        // Far Cry 2's layout: the update in the second interface's vtable,
        // its `this` 4 bytes into the component.
        PawnImage p(O{.second = true});
        CHECK(pc::TypeNameOf(p.img, p.getter) == p.ro + 1);
        const auto call = pc::PawnCallOf(p.img, p.update);
        CHECK(call && call->getter == p.pawn && call->adjust == 4);
        const pc::ResultX86 r = pc::DiscoverX86(p.img, p.img.module);
        CHECK(r.found.has_value());
        if (r.found) {
            CHECK(r.found->getter == p.getter && r.found->vtable == p.cameraVtable && r.found->updateVtable == p.secondVtable);
            CHECK(r.found->slot == 0 && r.found->update == p.update && r.found->pawn == p.pawn && r.found->adjust == 4);
        } else {
            std::printf("  pawn camera (second interface): %s\n", r.why.c_str());
        }
    }
    {
        // A getter of either shape whose jne does not land on its end is not one.
        Image img(PawnImage::kLow);
        const std::uintptr_t g2 = img.Function(TypeGetter2(0x10004020, 0x10004f01, 0x14));
        const std::uintptr_t g3 = img.Function(TypeGetter(0x10004010, 0x10004020, 0x10004f01, 0x18));
        CHECK(!pc::TypeNameOf(img, g2));
        CHECK(!pc::TypeNameOf(img, g3));
    }
    {
        // A step back other than 4 from the interface is not the component.
        Image img(PawnImage::kLow);
        const std::uintptr_t pawn = img.Function({0x8B, 0x41, 0x10,  // mov eax, [ecx+0x10]
                                                  0xC3});            // ret
        const std::uintptr_t u = img.Function(PawnUpdate2(img.Next(), pawn, -8));
        CHECK(!pc::PawnCallOf(img, u));
    }
    {
        PawnImage p(O{.names = 2});
        const pc::ResultX86 r = pc::DiscoverX86(p.img, p.img.module);
        CHECK(!r.found && r.why.find("2 times") != std::string::npos);
    }
    {
        // The update does not take dt and a dword.
        PawnImage p(O{.ret = 4});
        const pc::ResultX86 r = pc::DiscoverX86(p.img, p.img.module);
        CHECK(!r.found && r.why.find("ret 8") != std::string::npos);
    }
    {
        // An update that does not leave when there is no pawn.
        PawnImage p(O{.tested = false});
        CHECK(!pc::PawnCallOf(p.img, p.update));
        const pc::ResultX86 r = pc::DiscoverX86(p.img, p.img.module);
        CHECK(!r.found && r.why.find("0 functions") != std::string::npos);
    }
    {
        // Two functions of the update's shape, in either layout: which one
        // runs per frame is not told.
        for (const bool second : {false, true}) {
            PawnImage p(O{.second = second, .twoUpdates = true});
            const pc::ResultX86 r = pc::DiscoverX86(p.img, p.img.module);
            CHECK(!r.found && r.why.find("2 functions") != std::string::npos);
        }
    }
    {
        // Far Cry 2's sights: the update's pick of the eye's offset tests bit 8
        // of byte +4 of the pawn's block.
        PawnImage p(O{.second = true, .sights = 8});
        const pc::ResultX86 r = pc::DiscoverX86(p.img, p.img.module);
        CHECK(r.found && r.found->sights && r.found->sights->block == p.block && r.found->sights->at == 4 && r.found->sights->mask == 8 &&
              r.found->sights->holder == 0x10 && r.found->sights->offset == 0x2d0);
        // No pick, no sights; the camera is still found.
        PawnImage none(O{.second = true});
        const pc::ResultX86 n = pc::DiscoverX86(none.img, none.img.module);
        CHECK(n.found && !n.found->sights);
        // Two bits tested are no answer.
        PawnImage two(O{.second = true, .sights = 8, .twoSights = true});
        const pc::ResultX86 t = pc::DiscoverX86(two.img, two.img.module);
        CHECK(t.found && !t.found->sights);
        // A test of more than one bit is not the sights'.
        PawnImage wide(O{.second = true, .sights = 0x18});
        const pc::ResultX86 w = pc::DiscoverX86(wide.img, wide.img.module);
        CHECK(w.found && !w.found->sights);
    }
}

// A single-player state class in the shape DiscoverSinglePlayerX86 matches:
// its name, CFCXGRStateSingleInGame, a type getter of the second shape, a
// vtable with the getter in slot 1 and, in slot 6, its own next-state query
// (`cmp byte [ecx+0x48], 0`, `je`, `ret 4`); slot 9 a function of the same
// shape another vtable holds too. The slots and the flag's offset are this
// test's own.
struct SingleImage {
    static constexpr std::uintptr_t kLow = 0x10000000;
    Image img{kLow};
    std::uintptr_t ro = kLow + Image::kCode + Image::kData - 0x100;
    std::uintptr_t vtable = ro + 0x40, otherVtable = ro + 0xC0;
    std::uintptr_t getter = 0, query = 0, shared = 0;

    struct Options {
        bool ownQuery = true;     // the class's own query in slot 6
        bool secondOwn = false;   // a second unshared function of that shape
        std::uint16_t ret = 4;
    };

    explicit SingleImage(Options o) {
        const std::uint32_t info = static_cast<std::uint32_t>(kLow + Image::kCode + 0x20);
        const char name[] = "CFCXGRStateSingleInGame";
        img.Put(ro, {0});
        img.Put(ro + 1, Bytes(name, name + sizeof(name)));
        const std::uintptr_t stub = img.Function({0xC3});  // ret
        getter = img.Function(TypeGetter2(info, static_cast<std::uint32_t>(ro + 1)));
        const auto flagQuery = [&](std::uint8_t disp) {
            const std::uint8_t lo = std::uint8_t(o.ret), hi = std::uint8_t(o.ret >> 8);
            return img.Function(Cat({{0x80, 0x79, disp, 0x00},  // cmp byte [ecx+disp], 0
                                     {0x74, 0x05},              // je +5
                                     {0xB0, 0x01},              // mov al, 1
                                     {0xC2, lo, hi},            // ret n
                                     {0x32, 0xC0},              // xor al, al
                                     {0xC2, lo, hi}}));         // ret n
        };
        query = flagQuery(0x48);
        shared = flagQuery(0x48);
        const std::uintptr_t second = flagQuery(0x50);
        const std::uintptr_t destructor =
            img.Function(Cat({{0xC7, 0x01}, Disp32(static_cast<std::uint32_t>(vtable)), {0xC2, 0x04, 0x00}}));  // mov [ecx], vtable; ret 4
        for (int k = 0; k < 14; ++k) {
            std::uintptr_t fn = k == 0 ? destructor : stub;
            if (k == 1) fn = getter;
            if (k == 6 && o.ownQuery) fn = query;
            if (k == 9) fn = shared;
            if (k == 13 && o.secondOwn) fn = second;
            img.Put(vtable + 4 * k, Disp32(static_cast<std::uint32_t>(fn)));
        }
        img.Put(otherVtable, Disp32(static_cast<std::uint32_t>(stub)));
        img.Put(otherVtable + 4, Disp32(static_cast<std::uint32_t>(shared)));
    }
};

// A Magma HUD (dunia_magma_discovery.h), written by hand from what
// dunia::magma::DiscoverX86 reads, in the arrangement seen in Far Cry 2:
// PosState's and AreaInstance's RTTI chains and vtables, CFCXMainHudUI's type
// getter and vtable,
// the lookup of "a_crosshair" storing its instance, the colour update loading
// it, and the HUD's update calling that.
struct MagmaImage {
    static constexpr std::uintptr_t kLow = 0x10000000;
    Image img{kLow};
    std::uintptr_t ro = kLow + Image::kCode + Image::kData - 0x100;
    std::uintptr_t rtti = kLow + Image::kCode + 0x100;
    std::uintptr_t posVtable = ro + 0x38, hudVtable = ro + 0x48, areaVtable = ro + 0x80;
    std::uintptr_t interpolate = 0, hudUpdate = 0;

    struct Options {
        bool pair = true;        // the interpolation writes x and y two bytes apart
        bool hudCalls = true;    // the HUD's update calls the colour update
        bool twoUpdates = false; // a second slot does too
        bool stackPair = false;  // the interpolation also writes a pair of words into its stack frame
        bool secondPair = false; // and a second pair into the state
        bool handOn = true;      // an AreaInstance function hands on to the state's interpolation
        bool twoHandOns = false; // a second one does too, from another field
        bool jmpThrough = false; // it jumps through the vtable entry in memory
        bool chained = false;    // it loads the state from a field of a field
    };

    explicit MagmaImage(Options o) {
        const auto u32 = [](std::uintptr_t v) { return static_cast<std::uint32_t>(v); };
        // Constant data: the two names, PosState's object locator and vtable,
        // the HUD's vtable.
        const char hudName[] = "CFCXMainHudUI";
        const char crosshair[] = "a_crosshair";
        // The HUD's name just after a pointer, at a 4-byte boundary, with no
        // NUL before it (seen in Far Cry 2). The pointer is a made-up value.
        img.Put(ro, Disp32(0x11223344));
        img.Put(ro + 4, Bytes(hudName, hudName + sizeof(hudName)));
        img.Put(ro + 0x14, Bytes(crosshair, crosshair + sizeof(crosshair)));
        // RTTI: the type descriptor in the data, its name 8 bytes in.
        const char rttiName[] = ".?AVPosState@magma@@";
        img.Put(rtti, Cat({Disp32(0), Disp32(0)}));
        img.Put(rtti + 8, Bytes(rttiName, rttiName + sizeof(rttiName)));
        const std::uintptr_t col = ro + 0x20;
        img.Put(col, Cat({Disp32(0), Disp32(0), Disp32(0), Disp32(u32(rtti)), Disp32(0)}));
        img.Put(posVtable - 4, Disp32(u32(col)));
        const char areaName[] = ".?AVAreaInstance@magma@@";
        img.Put(rtti + 0x40, Cat({Disp32(0), Disp32(0)}));
        img.Put(rtti + 0x48, Bytes(areaName, areaName + sizeof(areaName)));
        const std::uintptr_t areaCol = ro + 0x68;
        img.Put(areaCol, Cat({Disp32(0), Disp32(0), Disp32(0), Disp32(u32(rtti + 0x40)), Disp32(0)}));
        img.Put(areaVtable - 4, Disp32(u32(areaCol)));

        const std::uintptr_t stub = img.Function({0xC3});               // ret
        Bytes body{0x66, 0x89, 0x42, 0x24,                                 // mov word [edx+0x24], ax
                   0x66, 0x89, 0x42, std::uint8_t(o.pair ? 0x26 : 0x30)};  // mov word [edx+0x26 or 0x30], ax
        if (o.stackPair)
            body = Cat({body, {0x66, 0x89, 0x45, 0xF0},    // mov word [ebp-0x10], ax
                              {0x66, 0x89, 0x45, 0xF2}});  // mov word [ebp-0xe], ax
        if (o.secondPair)
            body = Cat({body, {0x66, 0x89, 0x42, 0x10},    // mov word [edx+0x10], ax
                              {0x66, 0x89, 0x42, 0x12}});  // mov word [edx+0x12], ax
        interpolate = img.Function(Cat({body, {0xC2, 0x04, 0x00}}));  // ret 4
        const std::uintptr_t single = img.Function({0x66, 0x89, 0x42, 0x30,  // mov word [edx+0x30], ax
                                                    0xC2, 0x04, 0x00});      // ret 4
        img.Put(posVtable, Cat({Disp32(u32(stub)), Disp32(u32(single)), Disp32(u32(interpolate)), Disp32(0)}));

        // AreaInstance: one function hands its keys on to the state at +8,
        // through the state's vtable at the interpolation's slot (2, so +8);
        // another goes through slot 3.
        const auto handOn = [&](std::uint8_t field, std::uint8_t slotDisp) {
            Bytes b{0x8B, 0x49, field};                                  // mov ecx, [ecx+field]
            if (o.chained) b = Cat({b, {0x8B, 0x49, 0x10}});             // mov ecx, [ecx+0x10]
            b = Cat({b, {0x8B, 0x11}});                                  // mov edx, [ecx]
            if (o.jmpThrough) return img.Function(Cat({b, {0xFF, 0x62, slotDisp}}));  // jmp [edx+slotDisp]
            return img.Function(Cat({b, {0x8B, 0x42, slotDisp,           // mov eax, [edx+slotDisp]
                                         0xFF, 0xE0}}));                 // jmp eax
        };
        const std::uintptr_t areaOther = handOn(0x08, 0x0C);
        const std::uintptr_t areaHandOn = o.handOn ? handOn(0x08, 0x08) : stub;
        const std::uintptr_t areaSecond = o.twoHandOns ? handOn(0x10, 0x08) : stub;
        img.Put(areaVtable, Cat({Disp32(u32(stub)), Disp32(u32(areaOther)), Disp32(u32(areaHandOn)), Disp32(u32(areaSecond)), Disp32(0)}));

        // The crosshair's name pushed, and the first store of eax after it.
        img.Function(Cat({{0x68}, Disp32(u32(ro + 0x14)),         // push "a_crosshair"
                          {0x90},                                 // nop
                          {0x89, 0x85, 0x7C, 0x01, 0x00, 0x00},   // mov [ebp+0x17c], eax
                          {0xC3}}));                              // ret
        // The colour update.
        const std::uintptr_t colour = img.Function({0x8B, 0x8E, 0x7C, 0x01, 0x00, 0x00,  // mov ecx, [esi+0x17c]
                                                    0xC3});                              // ret
        const auto caller = [&](bool calls) {
            const std::uintptr_t at = img.Next();
            return img.Function(calls ? Cat({{0xE8}, Rel32(at + 5, colour),  // call colour
                                             {0xC2, 0x04, 0x00}})            // ret 4
                                      : Bytes{0xC2, 0x04, 0x00});            // ret 4
        };
        hudUpdate = caller(o.hudCalls);
        const std::uintptr_t second = caller(o.twoUpdates);
        const std::uint32_t info = u32(kLow + Image::kCode + 0x20);
        const std::uintptr_t getter = img.Function(TypeGetter2(info, u32(ro + 4)));
        const std::uintptr_t destructor = img.Function(Cat({{0xC7, 0x01}, Disp32(u32(hudVtable)), {0xC2, 0x04, 0x00}}));  // mov [ecx], vtable; ret 4
        img.Put(hudVtable, Cat({Disp32(u32(destructor)), Disp32(u32(getter)), Disp32(u32(stub)), Disp32(u32(stub)), Disp32(u32(hudUpdate)),
                                Disp32(u32(second)), Disp32(0)}));
    }
};

void MagmaX86() {
    namespace mg = dunia::magma;
    using O = MagmaImage::Options;
    {
        MagmaImage p(O{});
        const mg::ResultX86 r = mg::DiscoverX86(p.img, p.img.module);
        CHECK(r.found.has_value());
        if (r.found) {
            CHECK(r.found->posVtable == p.posVtable && r.found->interpolateSlot == 2 && r.found->interpolate == p.interpolate);
            CHECK(r.found->place == 0x24);
            CHECK(r.found->areaVtable == p.areaVtable && r.found->areaSlot == 2 && r.found->instanceState == 8);
            CHECK(r.found->crosshairField == 0x17c);
            CHECK(r.found->hudVtable == p.hudVtable && r.found->hudSlot == 4 && r.found->hudUpdate == p.hudUpdate);
        } else {
            std::printf("  magma: %s\n", r.why.c_str());
        }
    }
    {
        // y not two bytes after x: no interpolation.
        MagmaImage p(O{.pair = false});
        const mg::ResultX86 r = mg::DiscoverX86(p.img, p.img.module);
        CHECK(!r.found && r.why.find("0 functions of .?AVPosState@magma@@") != std::string::npos);
    }
    {
        // Words stored into the stack frame are not the state's.
        MagmaImage p(O{.stackPair = true});
        const mg::ResultX86 r = mg::DiscoverX86(p.img, p.img.module);
        CHECK(r.found && r.found->place == 0x24);
    }
    {
        // Two pairs written into the state: which is the place is not told.
        MagmaImage p(O{.secondPair = true});
        const mg::ResultX86 r = mg::DiscoverX86(p.img, p.img.module);
        CHECK(!r.found && r.why.find("writes 2 pairs of words") != std::string::npos);
    }
    {
        // No AreaInstance function hands on to the interpolation: where the state is is not told.
        MagmaImage p(O{.handOn = false});
        const mg::ResultX86 r = mg::DiscoverX86(p.img, p.img.module);
        CHECK(!r.found && r.why.find("0 functions of .?AVAreaInstance@magma@@") != std::string::npos);
    }
    {
        // The jump through the vtable entry in memory, not loaded first.
        MagmaImage p(O{.jmpThrough = true});
        const mg::ResultX86 r = mg::DiscoverX86(p.img, p.img.module);
        CHECK(r.found && r.found->areaSlot == 2 && r.found->instanceState == 8);
    }
    {
        // The state a field of a field away: not where the instance keeps it.
        MagmaImage p(O{.chained = true});
        const mg::ResultX86 r = mg::DiscoverX86(p.img, p.img.module);
        CHECK(!r.found && r.why.find("0 functions of .?AVAreaInstance@magma@@") != std::string::npos);
    }
    {
        // Two do, from different fields.
        MagmaImage p(O{.twoHandOns = true});
        const mg::ResultX86 r = mg::DiscoverX86(p.img, p.img.module);
        CHECK(!r.found && r.why.find("2 functions of .?AVAreaInstance@magma@@") != std::string::npos);
    }
    {
        // Nothing in the HUD's vtable calls the colour update.
        MagmaImage p(O{.hudCalls = false});
        const mg::ResultX86 r = mg::DiscoverX86(p.img, p.img.module);
        CHECK(!r.found && r.why.find("0 functions of CFCXMainHudUI") != std::string::npos);
    }
    {
        // Two slots that do: which runs every frame is not told.
        MagmaImage p(O{.twoUpdates = true});
        const mg::ResultX86 r = mg::DiscoverX86(p.img, p.img.module);
        CHECK(!r.found && r.why.find("2 functions of CFCXMainHudUI") != std::string::npos);
    }
}

void SinglePlayerX86() {
    namespace pc = dunia::pawn;
    using O = SingleImage::Options;
    {
        SingleImage p(O{});
        const pc::SingleResultX86 r = pc::DiscoverSinglePlayerX86(p.img, p.img.module);
        CHECK(r.found.has_value());
        if (r.found) CHECK(r.found->vtable == p.vtable && r.found->slot == 6 && r.found->query == p.query);
        else std::printf("  single player: %s\n", r.why.c_str());
    }
    {
        // Only the shared one: none of the class's own.
        SingleImage p(O{.ownQuery = false});
        const pc::SingleResultX86 r = pc::DiscoverSinglePlayerX86(p.img, p.img.module);
        CHECK(!r.found && r.why.find("0 functions") != std::string::npos);
    }
    {
        // Two of its own: which one runs every frame is not told.
        SingleImage p(O{.secondOwn = true});
        const pc::SingleResultX86 r = pc::DiscoverSinglePlayerX86(p.img, p.img.module);
        CHECK(!r.found && r.why.find("2 functions") != std::string::npos);
    }
    {
        // Another argument count than the detour passes on.
        SingleImage p(O{.ret = 8});
        CHECK(!pc::DiscoverSinglePlayerX86(p.img, p.img.module).found);
    }
    {
        // No such class.
        PawnImage p(PawnImage::Options{});
        const pc::SingleResultX86 r = pc::DiscoverSinglePlayerX86(p.img, p.img.module);
        CHECK(!r.found && r.why.find("0 times") != std::string::npos);
    }
}

// Where the renderer draws a direction given in the drawn view's axes (x
// right, y up, z forward), in pixels from the top left, through a horizontal
// field of view in radians at the picture's shape: the projection Far Cry 4's
// and Primal's renderers build from a render camera's +0x234 or +0x238 and the
// shape at +0x18 (FC64.dll 0x3453c3, FCPrimal.exe 0x3daa919).
struct Pixel {
    double x, y;
};
Pixel DrawnAt(const double dir[3], double horizontalRad, double width, double height) {
    const double tanX = std::tan(horizontalRad / 2), tanY = tanX * height / width;
    return {width / 2 * (1 + dir[0] / dir[2] / tanX), height / 2 * (1 - dir[1] / dir[2] / tanY)};
}

constexpr double kWeaponPi = 3.14159265358979323846;

// The horizontal angle a Dunia builder stores for a vertical one at a picture
// of this shape (Hor+, as FC64.dll 0x234340 turns its source camera's angle).
double Across(double verticalDeg, double width, double height) {
    return 2 * std::atan(std::tan(verticalDeg * kWeaponPi / 360) * width / height);
}

// Far Cry 2's crosshair on its Magma canvas at 16:9, 21:9 and 32:9 and with a 16:9
// picture between bars on a 32:9 screen, head yaw +-20 and pitch +-10: where the picture
// fills the window, the canvas stretched over it (as measured, dunia_magma_place.h) puts
// the crosshair within 0.5 px of a pinhole of the clean aim, the same as the old
// reading; a picture that does not fill the window holds the pose.
void MagmaCanvasAtEveryShape() {
    namespace rendering = ::cameraunlock::rendering;
    namespace rt = dunia::reticle;
    const double kRad = 3.14159265358979323846 / 180;
    struct Shape {
        const char* name;
        double w, h;
        rendering::PixelRect picture;
    };
    const Shape shapes[] = {{"1920x1080", 1920, 1080, {0, 0, 1920, 1080}},
                            {"3440x1440", 3440, 1440, {0, 0, 3440, 1440}},
                            {"5120x1440", 5120, 1440, {0, 0, 5120, 1440}},
                            {"5120x1440 with a 16:9 picture", 5120, 1440, {1280, 0, 2560, 1440}}};
    const double turns[][2] = {{20, 0}, {-20, 0}, {0, 10}, {0, -10}, {20, 10}, {-20, -10}, {20, -10}, {-20, 10}};
    const double tanV = 0.6;
    // Dunia's world: X right, Y forward, Z up.
    const double f[3] = {0, 1, 0}, u[3] = {0, 0, 1}, r[3] = {1, 0, 0};
    const auto v3 = [](const double* a) { return dunia::frame::V3{static_cast<float>(a[0]), static_cast<float>(a[1]), static_cast<float>(a[2])}; };
    const auto dot = [](const double* a, const double* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; };
    const rt::View clean{{1, 2, 3}, v3(f), v3(u)};
    for (const Shape& s : shapes) {
        const double shape = s.picture.width / s.picture.height, tanH = tanV * shape;
        const std::string why = dunia::magma::PictureUnsettled(shape, s.w, s.h);
        const bool fills = s.picture.width == s.w;
        CHECK(why.empty() == fills);
        if (!fills) {
            std::printf("  %s holds: %s\n", s.name, why.c_str());
            continue;
        }
        for (const auto& turn : turns) {
            const double yaw = turn[0] * kRad, pitch = turn[1] * kRad;
            double level[3], df[3], du[3], dr[3];
            for (int i = 0; i < 3; ++i) {
                level[i] = f[i] * std::cos(yaw) + r[i] * std::sin(yaw);
                dr[i] = r[i] * std::cos(yaw) - f[i] * std::sin(yaw);
            }
            for (int i = 0; i < 3; ++i) {
                df[i] = level[i] * std::cos(pitch) + u[i] * std::sin(pitch);
                du[i] = u[i] * std::cos(pitch) - level[i] * std::sin(pitch);
            }
            const double z = dot(f, df);
            const double wantX = s.picture.x + s.picture.width * 0.5 * (1 + dot(f, dr) / z / tanH);
            const double wantY = s.picture.y + s.picture.height * 0.5 * (1 - dot(f, du) / z / tanV);
            const auto at = rt::AimOnDrawn(clean, {clean.eye, v3(df), v3(du)}, 100, tanH, shape);
            CHECK(at.has_value());
            if (!at) continue;
            // The 16:10 and 4:3 canvases the game was seen to pick; at 21:9 and 32:9 it is read live.
            for (const auto& [cw, ch] : {std::pair{1280.0, 800.0}, std::pair{1024.0, 768.0}}) {
                const std::array<double, 2> place = dunia::magma::CanvasPlace(*at, cw, ch);
                const double px = s.picture.x + (place[0] / cw + 0.5) * s.picture.width, py = s.picture.y + (place[1] / ch + 0.5) * s.picture.height;
                const double off = std::hypot(px - wantX, py - wantY);
                if (!(off < 0.5)) std::printf("  %s yaw %+.0f pitch %+.0f canvas %.0fx%.0f: %.3f px off\n", s.name, turn[0], turn[1], cw, ch, off);
                CHECK(off < 0.5);
                // The old reading, Units: the same stretch, before the game's whole units.
                CHECK(Near(place[0], std::clamp<double>((*at)[0], -1, 1) * cw / 2, 1e-9) &&
                      Near(place[1], std::clamp<double>((*at)[1], -1, 1) * ch / 2, 1e-9));
            }
        }
    }
    CHECK(!dunia::magma::PictureUnsettled(16.0 / 9.0, 0, 0).empty());
    // Off the picture, held to the canvas's edge.
    const std::array<double, 2> edge = dunia::magma::CanvasPlace({3.0f, -2.0f}, 1280, 800);
    CHECK(Near(edge[0], 640, 1e-9) && Near(edge[1], -400, 1e-9));
}

void WeaponView() {
    namespace wv = dunia::weapon;
    using F = wv::Fovs;
    // Four float stores through one base register, two of them with a REX
    // prefix, the shape BuilderFovs reads Far Cry 5's and 6's four fields
    // from. The registers, the order and what lies between the stores are
    // this test's own.
    const std::vector<std::uint8_t> stores = {
        0xf3, 0x0f, 0x11, 0x96, 0x38, 0x02, 0x00, 0x00,        // movss [rsi+0x238], xmm2: the weapon's angle
        0x90, 0x90,                                            // nop x2
        0xf3, 0x44, 0x0f, 0x11, 0xa6, 0x34, 0x02, 0x00, 0x00,  // movss [rsi+0x234], xmm12: the world's angle
        0xf3, 0x0f, 0x11, 0x8e, 0x34, 0x04, 0x00, 0x00,        // movss [rsi+0x434], xmm1: the weapon's vertical
        0xf3, 0x44, 0x0f, 0x11, 0x86, 0x30, 0x04, 0x00, 0x00,  // movss [rsi+0x430], xmm8: the world's vertical
    };
    const auto padded = [](const std::vector<std::uint8_t>& body) {
        std::vector<std::uint8_t> code(0x40, 0xcc);  // int3 padding
        code.insert(code.end(), body.begin(), body.end());
        code.insert(code.end(), 0x40, 0xcc);
        return code;
    };
    const std::vector<std::uint8_t> code = padded(stores);
    CHECK(wv::BuilderFovs(code.data(), code.size()) == F::HorizontalAndVertical);
    // Cut short before the last store: the verticals are not both kept there.
    CHECK(wv::BuilderFovs(code.data(), 0x40 + stores.size() - 1) == F::Horizontal);
    // Cut short inside the world's angle's store: the horizontals are not both kept.
    CHECK(wv::BuilderFovs(code.data(), 0x40 + 18) == F::None);
    CHECK(wv::BuilderFovs(code.data(), 0) == F::None);
    // The weapon's vertical loaded (0F 10), not stored: not the builder's store.
    std::vector<std::uint8_t> load = code;
    load[0x40 + 21] = 0x10;
    CHECK(wv::BuilderFovs(load.data(), load.size()) == F::Horizontal);
    // A byte displacement (mod 01) is not a 32-bit one.
    std::vector<std::uint8_t> shortDisp = code;
    shortDisp[0x40 + 22] = 0x4e;
    CHECK(wv::BuilderFovs(shortDisp.data(), shortDisp.size()) == F::Horizontal);
    // The weapon's vertical stored somewhere else.
    std::vector<std::uint8_t> moved = code;
    moved[0x40 + 23] = 0x3c;
    CHECK(wv::BuilderFovs(moved.data(), moved.size()) == F::Horizontal);
    // The weapon's vertical stored through rdi, not rsi like the rest.
    std::vector<std::uint8_t> otherBase = code;
    otherBase[0x40 + 22] = 0x8f;
    CHECK(wv::BuilderFovs(otherBase.data(), otherBase.size()) == F::Horizontal);
    // ... and the world's vertical through r14 (REX.B) while the rest go through rsi.
    std::vector<std::uint8_t> rexBase = code;
    rexBase[0x40 + 28] = 0x45;
    CHECK(wv::BuilderFovs(rexBase.data(), rexBase.size()) == F::Horizontal);
    // The weapon's angle through rdi while the world's goes through rsi: not
    // one render camera's two fields.
    std::vector<std::uint8_t> split = code;
    split[0x40 + 3] = 0x97;
    CHECK(wv::BuilderFovs(split.data(), split.size()) == F::None);
    // SIB-addressed stores are not ones through a base. All four ModRMs name a SIB byte here,
    // and the four bytes after each still spell its field, so only the SIB test refuses them.
    std::vector<std::uint8_t> sib = code;
    for (const std::size_t modrm : {3, 14, 22, 31}) sib[0x40 + modrm] = static_cast<std::uint8_t>((sib[0x40 + modrm] & 0xf8) | 4);
    CHECK(wv::BuilderFovs(sib.data(), sib.size()) == F::None);

    // Far Cry 4's builder, as FC64.dll 0x2477c4-0x2477f1 (live image ts
    // 0x69c133c0) reads: both horizontals through rdi with movss, no verticals.
    const std::vector<std::uint8_t> fc4 = padded({0x44, 0x8b, 0x5b, 0x04, 0x48, 0x8b, 0xcf, 0x44, 0x89, 0x9f, 0x2c, 0x02, 0x00, 0x00,
                                                  0x8b, 0x43, 0x08, 0xf3, 0x44, 0x0f, 0x11, 0x47, 0x18, 0xf3, 0x0f, 0x11, 0xbf, 0x34,
                                                  0x02, 0x00, 0x00, 0xf3, 0x0f, 0x11, 0xb7, 0x38, 0x02, 0x00, 0x00, 0x89, 0x87, 0x30,
                                                  0x02, 0x00, 0x00});
    CHECK(wv::BuilderFovs(fc4.data(), fc4.size()) == F::Horizontal);
    // Primal's, as FCPrimal.exe 0x3cbd56e-0x3cbd587 (live image ts 0x57d93bd3)
    // reads: the world's with movss, the weapon's with a plain mov from eax.
    const std::vector<std::uint8_t> primal = padded({0xe8, 0xed, 0x49, 0xee, 0xff, 0x48, 0x89, 0xf9, 0xf3, 0x0f, 0x11, 0x87, 0x34, 0x02,
                                                     0x00, 0x00, 0x8b, 0x46, 0x14, 0x89, 0x87, 0x38, 0x02, 0x00, 0x00});
    CHECK(wv::BuilderFovs(primal.data(), primal.size()) == F::Horizontal);
    // A load (8B) of the weapon's angle is not a store.
    std::vector<std::uint8_t> primalLoad = primal;
    primalLoad[0x40 + 19] = 0x8b;
    CHECK(wv::BuilderFovs(primalLoad.data(), primalLoad.size()) == F::None);
    // The weapon's store widened to a qword (REX.W), narrowed to a word (66), or
    // through r15 (REX.B) while the world's goes through rdi: none is the angle's
    // store through rdi, read from the 89 on or from the prefix.
    for (const std::uint8_t prefix : {std::uint8_t{0x48}, std::uint8_t{0x66}, std::uint8_t{0x41}}) {
        std::vector<std::uint8_t> prefixed = primal;
        prefixed[0x40 + 18] = prefix;
        CHECK(wv::BuilderFovs(prefixed.data(), prefixed.size()) == F::None);
    }

    // The world's angles go over the weapon's in the fields the builder keeps,
    // and nothing else moves.
    for (const F fovs : {F::HorizontalAndVertical, F::Horizontal}) {
        std::vector<std::uint8_t> render(0x440);
        for (std::size_t i = 0; i < render.size(); ++i) render[i] = static_cast<std::uint8_t>(i * 7);
        const float world = 1.810732f, weapon = 1.611096f, worldV = 0, weaponV = 0.5f;
        std::memcpy(render.data() + wv::kWorldFov, &world, 4);
        std::memcpy(render.data() + wv::kWeaponFov, &weapon, 4);
        std::memcpy(render.data() + wv::kWorldFovVertical, &worldV, 4);
        std::memcpy(render.data() + wv::kWeaponFovVertical, &weaponV, 4);
        const std::vector<std::uint8_t> before = render;
        wv::DrawWeaponAtWorldFov(render.data(), fovs);
        float got = 0, gotV = 1;
        std::memcpy(&got, render.data() + wv::kWeaponFov, 4);
        std::memcpy(&gotV, render.data() + wv::kWeaponFovVertical, 4);
        CHECK(got == world);
        CHECK(gotV == (fovs == F::HorizontalAndVertical ? worldV : weaponV));
        bool restSame = true;
        for (std::size_t i = 0; i < render.size(); ++i) {
            const bool weaponField = (i >= wv::kWeaponFov && i < wv::kWeaponFov + 4) ||
                                     (fovs == F::HorizontalAndVertical && i >= wv::kWeaponFovVertical && i < wv::kWeaponFovVertical + 4);
            if (!weaponField && render[i] != before[i]) restSame = false;
        }
        CHECK(restSame);
    }

    // The gun is held on the clean aim and drawn through the head-turned view
    // with the weapon's angle. With the fields Far Cry 4's and Primal's own
    // builder bytes are read to keep written as the hook writes them, the clean
    // aim lands within half a pixel of where the world shows it, at every
    // screen shape and with the game's weapon angle narrower or wider than the
    // world's. Before, the four-field test found neither builder (their stores
    // hold no verticals), nothing was written, and the game's own angle put it
    // far off. Centred both land in the middle.
    for (const auto* builder : {&fc4, &primal}) {
        const F found = wv::BuilderFovs(builder->data(), builder->size());
        CHECK(found == F::Horizontal);
        if (found == F::None) continue;
        struct Screen {
            double w, h;
        };
        for (const Screen s : {Screen{1920, 1080}, Screen{3440, 1440}, Screen{5120, 1440}}) {
            for (const double weaponDeg : {45.0, 75.0}) {
                std::vector<std::uint8_t> render(0x440);
                const float world = static_cast<float>(Across(60.0, s.w, s.h)), weapon = static_cast<float>(Across(weaponDeg, s.w, s.h));
                std::memcpy(render.data() + wv::kWorldFov, &world, 4);
                std::memcpy(render.data() + wv::kWeaponFov, &weapon, 4);
                const float unrelated = 0.5f;
                std::memcpy(render.data() + wv::kWeaponFovVertical, &unrelated, 4);
                const auto field = [&](std::uint32_t at) {
                    float v = 0;
                    std::memcpy(&v, render.data() + at, 4);
                    return static_cast<double>(v);
                };
                // The clean aim in the axes of a view turned 25 degrees right and
                // 10 up from it.
                const double yaw = 25 * kWeaponPi / 180, pitch = 10 * kWeaponPi / 180;
                const double aim[3] = {-std::sin(yaw), -std::cos(yaw) * std::sin(pitch), std::cos(yaw) * std::cos(pitch)};
                const double ahead[3] = {0, 0, 1};
                const Pixel target = DrawnAt(aim, field(wv::kWorldFov), s.w, s.h);
                const Pixel stock = DrawnAt(aim, field(wv::kWeaponFov), s.w, s.h);
                CHECK(std::hypot(stock.x - target.x, stock.y - target.y) > 20);
                const Pixel stockCentre = DrawnAt(ahead, field(wv::kWeaponFov), s.w, s.h);
                CHECK(std::fabs(stockCentre.x - s.w / 2) < 1e-6 && std::fabs(stockCentre.y - s.h / 2) < 1e-6);
                CHECK(wv::AfterBuild(render.data(), found, true));
                const Pixel gun = DrawnAt(aim, field(wv::kWeaponFov), s.w, s.h);
                CHECK(std::hypot(gun.x - target.x, gun.y - target.y) < 0.5);
                const Pixel centre = DrawnAt(ahead, field(wv::kWeaponFov), s.w, s.h);
                CHECK(std::fabs(centre.x - s.w / 2) < 1e-6 && std::fabs(centre.y - s.h / 2) < 1e-6);
                // Nothing past the two horizontals is written in these builders' cameras.
                CHECK(field(wv::kWeaponFovVertical) == unrelated);
            }
        }
    }

    // Frame by frame, posed throughout: the head crosses the centre (yaw -2,
    // -1, 0, 1, 2 degrees) and then the sights zoom the world from 60 to 30
    // degrees in five steps while the game keeps its weapon at 45, all at
    // 3440x1440. Every posed frame draws the gun at the world's angle, so the
    // gun's angle moves no further from one frame to the next than the world's
    // does, and every turned frame, zoomed or not, lands on the aim. The old
    // rule wrote only when the drawn camera differed from the game's, so the
    // centred frame snapped the gun back to the game's 45 and out again. A
    // view the pose is not laid on (a gate shut and eased off) is the game's.
    struct Frame {
        double yawDeg, worldDeg;
    };
    const std::vector<Frame> frames = {{-2, 60}, {-1, 60}, {0, 60}, {1, 60}, {2, 60}, {2, 54}, {2, 48}, {2, 42}, {2, 36}, {2, 30}};
    const double w = 3440, h = 1440;
    const auto drawnWeapon = [&](const Frame& f, bool write) {
        std::vector<std::uint8_t> render(0x440);
        const float world = static_cast<float>(Across(f.worldDeg, w, h)), weapon = static_cast<float>(Across(45.0, w, h));
        std::memcpy(render.data() + wv::kWorldFov, &world, 4);
        std::memcpy(render.data() + wv::kWeaponFov, &weapon, 4);
        CHECK(wv::AfterBuild(render.data(), F::Horizontal, write) == write);
        float out = 0;
        std::memcpy(&out, render.data() + wv::kWeaponFov, 4);
        return std::pair<double, double>{out, world};
    };
    double maxStep = 0, maxWorldStep = 0, maxOldStep = 0, maxMiss = 0;
    std::pair<double, double> before{}, oldBefore{};
    for (std::size_t i = 0; i < frames.size(); ++i) {
        const auto now = drawnWeapon(frames[i], true);
        const auto oldNow = drawnWeapon(frames[i], frames[i].yawDeg != 0);
        if (i > 0) {
            maxStep = std::max(maxStep, std::fabs(now.first - before.first));
            maxWorldStep = std::max(maxWorldStep, std::fabs(now.second - before.second));
            maxOldStep = std::max(maxOldStep, std::fabs(oldNow.first - oldBefore.first));
        }
        before = now;
        oldBefore = oldNow;
        const double yaw = frames[i].yawDeg * kWeaponPi / 180;
        const double aim[3] = {-std::sin(yaw), 0, std::cos(yaw)};
        const Pixel target = DrawnAt(aim, now.second, w, h), gun = DrawnAt(aim, now.first, w, h);
        maxMiss = std::max(maxMiss, std::hypot(gun.x - target.x, gun.y - target.y));
    }
    CHECK(maxStep <= maxWorldStep + 1e-6);
    CHECK(maxMiss < 0.5);
    CHECK(maxOldStep > 10 * kWeaponPi / 180);
    CHECK(std::fabs(drawnWeapon({0, 60}, false).first - Across(45.0, w, h)) < 1e-6);
}

// Far Cry 3's own FC3.dll (2022, whole-program optimised) as the 32-bit
// discovery reads it. Every fixture below is written by hand from what the
// readers read; the frame sizes, registers other than the arguments' and the
// fields not read are this test's own.

// The builder with its arguments in registers: the source in edi, the render
// camera in esi, the viewport in eax; forward and up copied into the render
// camera at +0x400 and +0x40c instead of handed to setters, and a ret, not a
// tail jump, at the end.
Bytes Fc3OwnShape() {
    return Cat({{0x55},                                // push ebp
                {0x8B, 0xEC},                          // mov ebp, esp
                {0x83, 0xE4, 0xF8},                    // and esp, -8
                {0x83, 0xEC, 0x14},                    // sub esp, 0x14
                {0x33, 0xC9},                          // xor ecx, ecx
                {0x39, 0x0F},                          // cmp [edi], ecx
                {0x53},                                // push ebx
                {0x0F, 0x95, 0xC1},                    // setne cl
                {0x89, 0x4E, 0x20},                    // mov [esi+0x20], ecx
                {0xF3, 0x0F, 0x10, 0x00},              // movss xmm0, [eax]
                {0xF3, 0x0F, 0x5E, 0x40, 0x04},        // divss xmm0, [eax+4]
                {0xD9, 0x47, 0x04},                    // fld [edi+4]
                {0xD9, 0x9E, 0xF0, 0x01, 0x00, 0x00},  // fstp [esi+0x1f0]
                {0xD9, 0x47, 0x08},                    // fld [edi+8]
                {0xD9, 0x9E, 0xF4, 0x01, 0x00, 0x00},  // fstp [esi+0x1f4]
                {0xD9, 0x47, 0x0C},                    // fld [edi+0xc]
                {0xD9, 0x9E, 0xF8, 0x01, 0x00, 0x00},  // fstp [esi+0x1f8]
                {0xD9, 0x47, 0x64},                    // fld [edi+0x64]
                {0xD9, 0x9E, 0x00, 0x04, 0x00, 0x00},  // fstp [esi+0x400]
                {0xD9, 0x47, 0x68},                    // fld [edi+0x68]
                {0xD9, 0x9E, 0x04, 0x04, 0x00, 0x00},  // fstp [esi+0x404]
                {0xD9, 0x47, 0x6C},                    // fld [edi+0x6c]
                {0xD9, 0x9E, 0x08, 0x04, 0x00, 0x00},  // fstp [esi+0x408]
                {0xD9, 0x47, 0x70},                    // fld [edi+0x70]
                {0xD9, 0x9E, 0x0C, 0x04, 0x00, 0x00},  // fstp [esi+0x40c]
                {0xD9, 0x47, 0x74},                    // fld [edi+0x74]
                {0xD9, 0x9E, 0x10, 0x04, 0x00, 0x00},  // fstp [esi+0x410]
                {0xD9, 0x47, 0x78},                    // fld [edi+0x78]
                {0xD9, 0x9E, 0x14, 0x04, 0x00, 0x00},  // fstp [esi+0x414]
                {0xF3, 0x0F, 0x10, 0x47, 0x5C},        // movss xmm0, [edi+0x5c]
                {0x56},                                // push esi
                kCall,                                 // call (the render camera's rebuild)
                {0x5B},                                // pop ebx
                {0x8B, 0xE5},                          // mov esp, ebp
                {0x5D},                                // pop ebp
                {0xC3}});                              // ret
}

void DiscoveryFc3Own() {
    {
        // Its caller clears the two stack arguments straight after the call.
        Image img;
        const std::uintptr_t at = img.Function(Fc3OwnShape());
        CallerX86(img, at, 8);
        const dunia::ResultX86 r = dunia::DiscoverX86(img, img.module);
        CHECK(r.found.size() == 1);
        if (r.found.size() == 1) {
            const dunia::Discovery& d = r.found.front();
            CHECK(d.builder == at && d.x86);
            CHECK(d.layout.kind == 0 && d.layout.eye == 4 && d.layout.forward() == 0x64 && d.layout.up() == 0x70 && d.layout.fov == 0x5c);
            CHECK(d.layout.size() == 0x7c);
            CHECK(d.args.source == dunia::kRegisterArg + 7 && d.args.render == dunia::kRegisterArg + 6 && d.args.viewport == dunia::kRegisterArg + 0);
            CHECK(!d.args.viewportInts && d.args.InRegisters());
        } else {
            std::printf("  register builder: %s\n", r.why.c_str());
        }
    }
    {
        // A caller that clears them a load later, as whole-program
        // optimisation lays some out.
        Image img;
        const std::uintptr_t at = img.Function(Fc3OwnShape());
        const std::uintptr_t caller = img.Next();
        img.Function(Cat({{0xE8}, Rel32(caller + 5, at),  // call at
                          {0x8B, 0x44, 0x24, 0x28},       // mov eax, [esp+0x28]
                          {0x83, 0xC4, 0x08},             // add esp, 8
                          {0xC3}}));                      // ret
        CHECK(dunia::DiscoverX86(img, img.module).found.size() == 1);
        // A call between the two leaves the clear unproven.
        Image between;
        const std::uintptr_t at2 = between.Function(Fc3OwnShape());
        const std::uintptr_t caller2 = between.Next();
        between.Function(Cat({{0xE8}, Rel32(caller2 + 5, at2),  // call at2
                              kCall,                            // call
                              {0x83, 0xC4, 0x08},               // add esp, 8
                              {0xC3}}));                        // ret
        CHECK(dunia::DiscoverX86(between, between.module).found.empty());
    }
    {
        // Forward copied and up not: not the builder.
        Image img;
        Bytes body = Fc3OwnShape();
        const Bytes upStore = {0xD9, 0x9E, 0x0C, 0x04, 0x00, 0x00};  // fstp [esi+0x40c]
        const auto hit = std::search(body.begin(), body.end(), upStore.begin(), upStore.end());
        CHECK(hit != body.end());
        *(hit + 2) = 0x20;  // fstp [esi+0x420]
        CallerX86(img, img.Function(body), 8);
        CHECK(dunia::DiscoverX86(img, img.module).found.empty());
    }
    {
        // eax loaded from an absolute address before the viewport is read
        // through it: no longer an argument, so no viewport.
        Image img;
        Bytes body = Fc3OwnShape();
        const Bytes viewport = {0xF3, 0x0F, 0x10, 0x00};  // movss xmm0, [eax]
        const auto hit = std::search(body.begin(), body.end(), viewport.begin(), viewport.end());
        CHECK(hit != body.end());
        body.insert(hit, {0xA1, 0x00, 0x10, 0x00, 0x00});  // mov eax, [0x1000]
        CallerX86(img, img.Function(body), 8);
        CHECK(dunia::DiscoverX86(img, img.module).found.empty());
    }
}

// The third type getter, instruction for instruction the pattern TypeNameOf3
// matches. `jne` 0x1e lands on its `mov eax, info`.
Bytes TypeGetter3(std::uint32_t guard, std::uint32_t info, std::uint32_t name, std::uint8_t jne = 0x1e) {
    return Cat({{0xB8}, Disp32(1),                   // mov eax, 1
                {0x84, 0x05}, Disp32(guard),         // test byte [guard], al
                {0x75, jne},                         // jne done
                {0x09, 0x05}, Disp32(guard),         // or dword [guard], eax
                {0x57},                              // push edi
                kCall,                               // call the parent's getter
                {0x68}, Disp32(name),                // push name
                {0x8B, 0xC8},                        // mov ecx, eax
                {0xBF}, Disp32(info),                // mov edi, info
                kCall,                               // call register
                {0x5F},                              // pop edi
                {0xB8}, Disp32(info),                // done: mov eax, info
                {0xC3}});                            // ret
}

// The camera update in Far Cry 3's own form: the component kept from ecx in
// ebx and handed to the pawn getter in eax, the pawn kept in esi, tested;
// then the pick handed the component on the stack.
Bytes PawnUpdate3(std::uintptr_t at, std::uintptr_t pawn, std::uintptr_t pick) {
    Bytes b = Cat({{0x55},                    // push ebp
                   {0x8B, 0xEC},              // mov ebp, esp
                   {0x83, 0xE4, 0xF8},        // and esp, -8
                   {0x83, 0xEC, 0x20},        // sub esp, 0x20
                   {0x53},                    // push ebx
                   {0x8B, 0xD9},              // mov ebx, ecx
                   {0x56},                    // push esi
                   {0x57},                    // push edi
                   {0x8B, 0xC3},              // mov eax, ebx
                   {0x89, 0x5C, 0x24, 0x10},  // mov [esp+0x10], ebx
                   {0xE8}});                  // call pawn
    b = Cat({b, Rel32(at + b.size() + 4, pawn),
             {0x8B, 0xF0},              // mov esi, eax
             {0x89, 0x74, 0x24, 0x14},  // mov [esp+0x14], esi
             {0x85, 0xF6},              // test esi, esi
             {0x74, 0x00}});            // je
    if (pick)
        b = Cat({b,
                 {0x53,                                   // push ebx
                  0xE8}, Rel32(at + b.size() + 6, pick),  // call pick
                 {0x83, 0xC4, 0x04}});                    // add esp, 4
    return Cat({b,
                {0x5F,               // pop edi
                 0x5E,               // pop esi
                 0x5B,               // pop ebx
                 0x8B, 0xE5,         // mov esp, ebp
                 0x5D,               // pop ebp
                 0xC2, 0x08, 0x00}});  // ret 8
}

// One eye offset or the other, as the pick loads them: three floats of edi
// from +0x40 when the test's branch is not taken, from +0x50 when it is.
Bytes PickVectors(bool second = true) {
    return Cat({{0x74, 0x11},                    // je other
                {0xF3, 0x0F, 0x10, 0x47, 0x40},  // movss xmm0, [edi+0x40]
                {0xF3, 0x0F, 0x10, 0x4F, 0x44},  // movss xmm1, [edi+0x44]
                {0xF3, 0x0F, 0x10, 0x57, 0x48},  // movss xmm2, [edi+0x48]
                {0xEB, 0x0F},                    // jmp done
                {0xF3, 0x0F, 0x10, 0x47, 0x50},  // other: movss xmm0, [edi+0x50]
                {0xF3, 0x0F, 0x10, 0x4F, 0x54},  // movss xmm1, [edi+0x54]
                second ? Bytes{0xF3, 0x0F, 0x10, 0x57, 0x58}  // movss xmm2, [edi+0x58]
                       : Bytes{0x0F, 0x28, 0xD1,              // movaps xmm2, xmm1
                               0x90, 0x90}});                 // nop x2
}

// The pick of the eye's offset. `form` 1: Blood Dragon's, the block's accessor
// called and its byte +0xdd tested whole; 2: Far Cry 3's own, the accessor
// inlined, byte +0x25d of [pawn+0x24]; 3: two bytes so tested; 4: form 2 with
// the branch's other way not loading a vector.
Bytes SightsPick3(std::uintptr_t at, std::uintptr_t pawn, std::uintptr_t block, int form) {
    Bytes b = Cat({{0x8B, 0x44, 0x24, 0x04},  // mov eax, [esp+4]
                   {0x57},                    // push edi
                   {0xE8}, Rel32(at + 10, pawn),  // call pawn
                   {0x8B, 0xF8}});            // mov edi, eax
    const Bytes inlined = Cat({{0x8B, 0x4F, 0x24},                                // mov ecx, [edi+0x24]
                               {0x80, 0xB9, 0x5D, 0x02, 0x00, 0x00, 0x00}});     // cmp byte [ecx+0x25d], 0
    if (form == 1)
        b = Cat({b,
                 {0x8B, 0xCF,                                            // mov ecx, edi
                  0xE8}, Rel32(at + b.size() + 7, block),                // call block
                 {0x80, 0xB8, 0xDD, 0x00, 0x00, 0x00, 0x00},             // cmp byte [eax+0xdd], 0
                 PickVectors()});
    if (form == 2 || form == 3) b = Cat({b, inlined, PickVectors()});
    if (form == 3)
        b = Cat({b,
                 {0x8B, 0x4F, 0x24,                          // mov ecx, [edi+0x24]
                  0x80, 0xB9, 0x28, 0x07, 0x00, 0x00, 0x00},  // cmp byte [ecx+0x728], 0
                 PickVectors()});
    if (form == 4) b = Cat({b, inlined, PickVectors(false)});
    return Cat({b,
                {0x5F,     // done: pop edi
                 0xC3}});  // ret
}

// The camera's class in Far Cry 3's own arrangement: the third type getter,
// the getter in slot 1, the update in slot 5 calling the pawn getter in eax.
struct OwnPawnImage {
    static constexpr std::uintptr_t kLow = 0x10000000;
    Image img{kLow};
    std::uintptr_t ro = kLow + Image::kCode + Image::kData - 0x100;
    std::uintptr_t vtable = ro + 0x40;
    std::uintptr_t getter = 0, pawn = 0, update = 0, block = 0;

    explicit OwnPawnImage(int sights) {
        const char name[] = "CCameraPawnComponent";
        img.Put(ro, {0});
        img.Put(ro + 1, Bytes(name, name + sizeof(name)));
        const std::uintptr_t stub = img.Function({0xC3});  // ret
        getter = img.Function(TypeGetter3(static_cast<std::uint32_t>(kLow + Image::kCode + 0x10), static_cast<std::uint32_t>(kLow + Image::kCode + 0x20),
                                          static_cast<std::uint32_t>(ro + 1)));
        pawn = img.Function({0x8B, 0x40, 0x10,  // mov eax, [eax+0x10]
                             0xC3});            // ret
        block = img.Function({0x8B, 0x41, 0x24,              // mov eax, [ecx+0x24]
                              0x05, 0x80, 0x01, 0x00, 0x00,  // add eax, 0x180
                              0xC3});                        // ret
        const std::uintptr_t pick = sights ? img.Function(SightsPick3(img.Next(), pawn, block, sights)) : 0;
        update = img.Function(PawnUpdate3(img.Next(), pawn, pick));
        const std::uintptr_t destructor =
            img.Function(Cat({{0xC7, 0x03}, Disp32(static_cast<std::uint32_t>(vtable)), {0xC2, 0x04, 0x00}}));  // mov [ebx], vtable; ret 4
        for (int k = 0; k < 6; ++k)
            img.Put(vtable + 4 * k, Disp32(static_cast<std::uint32_t>(k == 0 ? destructor : k == 1 ? getter : k == 5 ? update : stub)));
    }
};

void PawnCameraFc3Own() {
    namespace pc = dunia::pawn;
    {
        OwnPawnImage p(2);
        CHECK(pc::TypeNameOf(p.img, p.getter) == p.ro + 1);
        const auto call = pc::PawnCallOf(p.img, p.update);
        CHECK(call && call->getter == p.pawn && call->adjust == 0 && call->inEax);
        const pc::ResultX86 r = pc::DiscoverX86(p.img, p.img.module);
        CHECK(r.found.has_value());
        if (r.found) {
            CHECK(r.found->getter == p.getter && r.found->vtable == p.vtable && r.found->slot == 5 && r.found->update == p.update);
            CHECK(r.found->pawn == p.pawn && r.found->pawnInEax);
            CHECK(r.found->sights && r.found->sights->block == 0 && r.found->sights->holder == 0x24 && r.found->sights->offset == 0 &&
                  r.found->sights->at == 0x25d && r.found->sights->mask == 0xff);
        } else {
            std::printf("  pawn camera (Far Cry 3's own): %s\n", r.why.c_str());
        }
    }
    {
        // Blood Dragon's: the byte through the block's accessor.
        OwnPawnImage p(1);
        const pc::ResultX86 r = pc::DiscoverX86(p.img, p.img.module);
        CHECK(r.found && r.found->sights && r.found->sights->block == p.block && r.found->sights->holder == 0x24 &&
              r.found->sights->offset == 0x180 && r.found->sights->at == 0xdd && r.found->sights->mask == 0xff);
    }
    {
        // Two bytes tested the same way: no answer. A byte whose test does not
        // pick between two vectors is not the sights'.
        for (const int form : {3, 4}) {
            OwnPawnImage p(form);
            const pc::ResultX86 r = pc::DiscoverX86(p.img, p.img.module);
            CHECK(r.found && !r.found->sights);
        }
    }
    {
        // The getter's jne not landing on its end: not a getter.
        Image img(OwnPawnImage::kLow);
        const std::uintptr_t g = img.Function(TypeGetter3(0x10004010, 0x10004020, 0x10004f01, 0x1d));
        CHECK(!pc::TypeNameOf(img, g));
    }
}

void SinglePlayerFc3Own() {
    namespace pc = dunia::pawn;
    // The class's own query after a frame.
    SingleImage p(SingleImage::Options{.ownQuery = false});
    const std::uintptr_t framed = p.img.Function(Cat({{0x55},                    // push ebp
                                                      {0x8B, 0xEC},              // mov ebp, esp
                                                      {0x80, 0x79, 0x48, 0x00},  // cmp byte [ecx+0x48], 0
                                                      {0x74, 0x06},              // je +6
                                                      {0xB0, 0x01},              // mov al, 1
                                                      {0x5D},                    // pop ebp
                                                      {0xC2, 0x04, 0x00},        // ret 4
                                                      {0x32, 0xC0},              // xor al, al
                                                      {0x5D},                    // pop ebp
                                                      {0xC2, 0x04, 0x00}}));     // ret 4
    p.img.Put(p.vtable + 4 * 6, Disp32(static_cast<std::uint32_t>(framed)));
    const pc::SingleResultX86 r = pc::DiscoverSinglePlayerX86(p.img, p.img.module);
    CHECK(r.found && r.found->slot == 6 && r.found->query == framed);
    if (!r.found) std::printf("  single player (framed): %s\n", r.why.c_str());
}

// The weapon's reticle update in Far Cry 3's own form, (weapon, float dt)
// stdcall, the weapon in esi; the message built on the stack at esp+0x10
// with no constructor. `owner` is the entity's offset in the owner's block
// the chain reads and `dispatcher` the one the send reads; `cleared` false
// leaves the flag set; `between` (two bytes) sits after the weapon is read,
// where writing its register clobbers it. The -1 field is `ones` (edx or eax)
// made -1, then `beforeOnes`, then stored.
Bytes WeaponUpdateStack(std::uint32_t vtable, std::uint32_t mask, std::uint8_t owner = 0x0c, std::uint8_t dispatcher = 0x0c, bool cleared = true,
                        const Bytes& between = {0x90, 0x90}, std::uint8_t allOnes = 0x18, std::uint8_t ones = 2, const Bytes& beforeOnes = {}) {
    const Bytes send = Cat({{0x83, std::uint8_t(0xC8 + ones), 0xFF},           // or ones, -1
                            {0xC7, 0x44, 0x24, 0x14}, Disp32(0),                // mov [esp+0x14], 0
                            beforeOnes,
                            {0x89, std::uint8_t(0x44 + (ones << 3)), 0x24, allOnes},  // mov [esp+allOnes], ones
                            {0xC6, 0x44, 0x24, 0x1C, 0x00},                     // mov byte [esp+0x1c], 0
                            {0xC7, 0x44, 0x24, 0x10}, Disp32(vtable),           // mov [esp+0x10], vtable
                            {0xF3, 0x0F, 0x11, 0x4C, 0x24, 0x28},               // movss [esp+0x28], xmm1
                            {0xF3, 0x0F, 0x11, 0x44, 0x24, 0x2C},               // movss [esp+0x2c], xmm0
                            {0x8B, 0x47, 0x04},                                 // mov eax, [edi+4]
                            {0x8B, 0x08},                                       // mov ecx, [eax]
                            {0x89, 0x4C, 0x24, 0x20},                           // mov [esp+0x20], ecx
                            {0x8B, 0x50, 0x04},                                 // mov edx, [eax+4]
                            {0x89, 0x54, 0x24, 0x24},                           // mov [esp+0x24], edx
                            {0x8B, 0x40, dispatcher},                           // mov eax, [eax+dispatcher]
                            {0x8B, 0x10},                                       // mov edx, [eax]
                            {0x8B, 0x52, 0x28},                                 // mov edx, [edx+0x28]
                            {0x8D, 0x4C, 0x24, 0x10},                           // lea ecx, [esp+0x10]
                            {0x51},                                             // push ecx
                            {0x8B, 0xC8},                                       // mov ecx, eax
                            {0xFF, 0xD2}});                                     // call edx
    const Bytes place = Cat({{0xF3, 0x0F, 0x11, 0x96, 0xBC, 0x02, 0x00, 0x00},  // movss [esi+0x2bc], xmm2
                             {0xF3, 0x0F, 0x11, 0x9E, 0xC0, 0x02, 0x00, 0x00},  // movss [esi+0x2c0], xmm3
                             {0xF3, 0x0F, 0x10, 0x86, 0xC0, 0x02, 0x00, 0x00},  // movss xmm0, [esi+0x2c0]
                             {0x0F, 0x57, 0x05}, Disp32(mask),                  // xorps xmm0, [mask]
                             {0xF3, 0x0F, 0x10, 0x8E, 0xBC, 0x02, 0x00, 0x00},  // movss xmm1, [esi+0x2bc]
                             between});
    const Bytes body = Cat({place, send});
    return Cat({{0x55},                                                // push ebp
                {0x8B, 0xEC},                                          // mov ebp, esp
                {0x83, 0xE4, 0xF0},                                    // and esp, -16
                {0x83, 0xEC, 0x40},                                    // sub esp, 0x40
                {0x53,                                                 // push ebx
                 0x56,                                                 // push esi
                 0x57},                                                // push edi
                {0x8B, 0x75, 0x08},                                    // mov esi, [ebp+8]
                {0x8B, 0x46, 0x60},                                    // mov eax, [esi+0x60]
                {0x8B, 0x48, 0x28},                                    // mov ecx, [eax+0x28]
                {0x8B, 0x79, owner},                                   // mov edi, [ecx+owner]
                {0x80, 0xBE, 0xB0, 0x02, 0x00, 0x00, 0x00},            // cmp byte [esi+0x2b0], 0
                {0x74, std::uint8_t(body.size())},                     // je done
                body,
                cleared ? Bytes{0xC6, 0x86, 0xB0, 0x02, 0x00, 0x00, 0x00}          // done: mov byte [esi+0x2b0], 0
                        : Bytes{0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90},       // done: nop x7
                {0x5F,                                                 // pop edi
                 0x5E,                                                 // pop esi
                 0x5B},                                                // pop ebx
                {0x8B, 0xE5,                                           // mov esp, ebp
                 0x5D},                                                // pop ebp
                {0xC2, 0x08, 0x00}});                                  // ret 8
}

struct StackReticleImage {
    static constexpr std::uintptr_t kLow = 0x10000000;
    Image img{kLow};
    std::uintptr_t ro = kLow + Image::kCode + Image::kData - 0x100;
    std::uintptr_t vtable = ro + 0x40;
    std::uintptr_t update = 0;

    explicit StackReticleImage(const Bytes& body, bool called = true) {
        const char name[] = "COffsetReticulePositionEvent";
        img.Put(ro, {0});
        img.Put(ro + 1, Bytes(name, name + sizeof(name)));
        const std::uintptr_t stub = img.Function({0xC3});  // ret
        const std::uintptr_t getter = img.Function(TypeGetter3(static_cast<std::uint32_t>(kLow + Image::kCode + 0x10),
                                                               static_cast<std::uint32_t>(kLow + Image::kCode + 0x20), static_cast<std::uint32_t>(ro + 1)));
        img.Put(vtable, Cat({Disp32(static_cast<std::uint32_t>(stub)), Disp32(static_cast<std::uint32_t>(getter))}));
        update = img.Function(body);
        if (called) CallerX86(img, update, 0);
    }
};

void ReticleStackX86() {
    namespace rt = dunia::reticle;
    constexpr std::uintptr_t kLow = StackReticleImage::kLow;
    const auto vtable = static_cast<std::uint32_t>(kLow + Image::kCode + Image::kData - 0x100 + 0x40);
    const auto mask = static_cast<std::uint32_t>(kLow + Image::kCode + 0x40);
    {
        StackReticleImage p(WeaponUpdateStack(vtable, mask));
        const rt::ResultX86 r = rt::DiscoverX86(p.img, p.img.module);
        CHECK(r.found.has_value());
        if (r.found) {
            const rt::SiteX86& s = *r.found;
            CHECK(s.update == p.update && s.stackWeapon && !s.messageCtor && !s.ownerGetter && !s.component);
            CHECK(s.flag == 0x2b0 && s.place == 0x2bc && s.ownerField == 0x60 && s.ownerBlock == 0x28 && s.ownerEntity == 0x0c);
            CHECK(s.messageVtable == vtable && s.messageId == 0x10 && s.messageXy == 0x18 && s.messageAllOnes == 8 && s.messageSize == 0x20);
            CHECK(s.entity == 4 && s.dispatcher == 0x0c && s.dispatchCall == 0x28);
            CHECK(rt::DescribeX86(s, p.img.module.base).size() >= 2);
        } else {
            std::printf("  reticle (stack form): %s\n", r.why.c_str());
        }
    }
    {
        // The message sent to another object than the owner's entity.
        StackReticleImage p(WeaponUpdateStack(vtable, mask, 0x0c, 0x10));
        CHECK(!rt::DiscoverX86(p.img, p.img.module).found);
    }
    {
        // The flag left set on the way out.
        StackReticleImage p(WeaponUpdateStack(vtable, mask, 0x0c, 0x0c, false));
        CHECK(!rt::DiscoverX86(p.img, p.img.module).found);
    }
    {
        // The weapon's register written after it is read: what is read off it
        // after that is not the weapon's.
        StackReticleImage p(WeaponUpdateStack(vtable, mask, 0x0c, 0x0c, true, {0x8B, 0xF0}));  // mov esi, eax
        CHECK(!rt::DiscoverX86(p.img, p.img.module).found);
    }
    for (const std::uint8_t op : {std::uint8_t{0xA5}, std::uint8_t{0xA7}, std::uint8_t{0xAD}}) {
        // movsd, cmpsd and lodsd move esi without a rep too: the weapon is clobbered.
        StackReticleImage p(WeaponUpdateStack(vtable, mask, 0x0c, 0x0c, true, {op, 0x90}));
        CHECK(!rt::DiscoverX86(p.img, p.img.module).found);
    }
    {
        // stosd moves only edi: the weapon in esi is kept.
        StackReticleImage p(WeaponUpdateStack(vtable, mask, 0x0c, 0x0c, true, {0xAB, 0x90}));
        CHECK(rt::DiscoverX86(p.img, p.img.module).found.has_value());
    }
    {
        // The -1 field from eax: found.
        StackReticleImage p(WeaponUpdateStack(vtable, mask, 0x0c, 0x0c, true, {0x90, 0x90}, 0x18, 0));
        CHECK(rt::DiscoverX86(p.img, p.img.module).found.has_value());
    }
    for (const Bytes& write : {Bytes{0xA0, 0x00, 0x10, 0x00, 0x10}, Bytes{0x91}, Bytes{0x9F}, Bytes{0x98}}) {
        // mov al, [moffs], xchg eax, ecx, lahf or cwde between eax's -1 and its
        // store: the field is not -1, so not the message.
        StackReticleImage p(WeaponUpdateStack(vtable, mask, 0x0c, 0x0c, true, {0x90, 0x90}, 0x18, 0, write));
        CHECK(!rt::DiscoverX86(p.img, p.img.module).found);
    }
    {
        // The -1 field running past the room the message is built in.
        StackReticleImage p(WeaponUpdateStack(vtable, mask, 0x0c, 0x0c, true, {0x90, 0x90}, 0x4e));
        CHECK(!rt::DiscoverX86(p.img, p.img.module).found);
    }
    {
        // Nothing calls it: no proof it starts there.
        StackReticleImage p(WeaponUpdateStack(vtable, mask), false);
        const rt::ResultX86 r = rt::DiscoverX86(p.img, p.img.module);
        CHECK(!r.found && r.why.find("0 functions send COffsetReticulePositionEvent") != std::string::npos);
    }
}

// The question Far Cry 5 asks, laid out by hand, and the objects it reads:
// game + 0x60 -> holder + 0x18 -> rules + 0x90 -> state, whose vtable's slot 1
// is its type getter.
struct PvpImage {
    static constexpr std::uintptr_t kName = Image::kBase + Image::kCode + 0x101;
    static constexpr std::uintptr_t kInfo = Image::kBase + Image::kCode + 0x200;
    static constexpr std::uintptr_t kGame = Image::kBase + Image::kCode + 0x300;
    static constexpr std::uintptr_t kObjects = Image::kBase + Image::kCode + 0x400;
    Image img;
    bool stores;
    std::uintptr_t getter = 0, thunk = 0, other = 0, ask = 0;

    static Bytes Rel(std::uintptr_t to, std::uintptr_t next) { return Disp32(static_cast<std::uint32_t>(to - next)); }
    static Bytes Ptr(std::uintptr_t v) {
        Bytes b(8);
        std::memcpy(b.data(), &v, 8);
        return b;
    }
    // `stores`: the register moves encoded as stores (0x89), as Far Cry 5 has them.
    Bytes Getter(std::uintptr_t at, std::uintptr_t name) const { return TypeGetter(at, name, stores); }
    static Bytes TypeGetter(std::uintptr_t at, std::uintptr_t name, bool stores) {
        return Cat({{0x53, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x83, 0x3D}, Rel(kInfo, at + 13), {0x00, 0x75, 0x24, 0xE8, 0, 0, 0, 0},
                    {0x48, 0x8D, 0x1D}, Rel(kInfo, at + 27), stores ? Bytes{0x49, 0x89, 0xC0, 0x48, 0x89, 0xD9} : Bytes{0x4C, 0x8B, 0xC0, 0x48, 0x8B, 0xCB},
                    {0x48, 0x8D, 0x15}, Rel(name, at + 40), {0xE8, 0, 0, 0, 0, 0x48, 0x8B, 0xC3, 0x48, 0x83, 0xC4, 0x20, 0x5B, 0xC3}});
    }

    // Far Cry 6's getter up to the name: `registers` is the byte count of its jump over
    // the registration.
    static Bytes LockedTypeGetter(std::uintptr_t at, std::uintptr_t name, std::uint8_t registers = 0x17) {
        const Bytes start = Cat({{0x48, 0x89, 0x5C, 0x24, 0x08, 0x57, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8B, 0x1D}, Rel(kInfo, at + 17)});
        return Cat({start, Bytes(0x7D - start.size(), 0x90), {0x48, 0x83, 0x3B, 0x00, 0x75, registers, 0xE8, 0, 0, 0, 0, 0x4C, 0x8B, 0xC0},
                    {0x48, 0x8D, 0x15}, Rel(name, at + 0x92), {0x48, 0x8B, 0xCB, 0xE8, 0, 0, 0, 0, 0x5F, 0xC3}});
    }

    // `compared`: the register the state's type is compared with; r8d asks the question.
    explicit PvpImage(const char* name = "CFCXGRStateEditorPvPInRound", std::uint8_t compared = 0x00, bool storeMoves = true) : stores(storeMoves) {
        Bytes text(1, 0);
        text.insert(text.end(), name, name + std::strlen(name) + 1);
        img.Put(kName - 1, text);
        getter = img.Function(Getter(img.Next(), kName));
        // Two jumps from the vtable to the getter, as the game has.
        const std::uintptr_t inner = img.Function(Cat({{0xE9}, Rel(getter, img.Next() + 5)}));
        thunk = img.Function(Cat({{0xE9}, Rel(inner, img.Next() + 5)}));
        other = img.Function(Getter(img.Next(), kName + 0x40));
        const std::uintptr_t rules = img.Function({0x48, 0x8B, 0x41, 0x60, 0x48, 0x85, 0xC0, 0x74, 0x05, 0x48, 0x8B, 0x40, 0x18, 0xC3, 0xC3});
        const std::uintptr_t state = img.Function({0x53, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8B, 0x89, 0x90, 0, 0, 0, 0x48, 0x8B, 0xDA, 0xC3});
        ask = img.Next();
        img.Function(Cat({{0xE8}, Rel(thunk, ask + 5), {0x48, 0x8B, 0x0D}, Rel(kGame, ask + 12), stores ? Bytes{0x48, 0x89, 0xC3, 0xE8} : Bytes{0x48, 0x8B, 0xD8, 0xE8}, Rel(rules, ask + 20),
                          stores ? Bytes{0x48, 0x89, 0xC1} : Bytes{0x48, 0x8B, 0xC8}, {0x48, 0x8D, 0x54, 0x24, 0x40, 0xE8}, Rel(state, ask + 33),
                          {0x44, 0x8B, 0x43, 0x18, 0x44, 0x39, compared, 0xC3}}));
        img.Put(kGame, Ptr(0));
    }
    // The game in a state whose type getter is `type`.
    void InState(std::uintptr_t type) {
        const std::uintptr_t holder = kObjects + 0x100, rules = kObjects + 0x200, state = kObjects + 0x300, vtable = kObjects + 0x380;
        img.Put(kGame, Ptr(kObjects));
        img.Put(kObjects + 0x60, Ptr(holder));
        img.Put(holder + 0x18, Ptr(rules));
        img.Put(rules + 0x90, Ptr(state));
        img.Put(state, Ptr(vtable));
        img.Put(vtable, Cat({Ptr(ask), Ptr(type)}));
    }
};

// Six camera classes: the pawn's and the base, then the four the player plays
// through, each with its type getter behind a jump in slot 1 and its update in
// slot 5. `thirdOwnUpdate`: the third-person vehicle's update is not the base's.
// `Far6`: Far Cry 6's getters, and a second vtable with the base's type, whose
// update is the base's or, for SecondDiffers, not. StartDiffers and EndDiffers:
// the two do not agree on what sets or what clears the byte in use. TwoMortars:
// two vtables hold the mortar camera's type.
enum class CameraBuild { Far5, Far6, Far6SecondDiffers, Far6StartDiffers, Far6EndDiffers, Far6TwoMortars, Far6GetterDiffers };
struct CameraImage {
    Image img;
    std::uintptr_t base = 0, pawn = 0;
    std::array<std::uintptr_t, 6> vtables{};

    explicit CameraImage(bool thirdOwnUpdate = false, const char* mortar = "CCameraMortarComponent", std::uint8_t cleared = 0x19,
                         CameraBuild build = CameraBuild::Far5) {
        const char* names[6] = {"CCameraPawnComponent", "CCameraComponent", "CCameraThirdVehicleComponent", "CCameraPassengerComponent",
                                "CCameraHelicopterComponent", mortar};
        const std::uintptr_t begin = img.Function({0x48, 0x89, 0xCB, 0xC6, 0x41, 0x19, 0x01, 0xC3});
        const std::uintptr_t end = img.Function({0x48, 0x89, 0xCB, 0xC6, 0x41, cleared, 0x00, 0xC3});
        base = img.Function({0x90, 0xC3});
        pawn = img.Function({0x90, 0x90, 0xC3});
        const std::uintptr_t own = img.Function({0x90, 0x90, 0x90, 0xC3});
        for (std::size_t i = 0; i < 6; ++i) {
            const std::uintptr_t name = Image::kBase + Image::kCode + 0x201 + i * 0x40;
            Bytes text(1, 0);
            text.insert(text.end(), names[i], names[i] + std::strlen(names[i]) + 1);
            img.Put(name - 1, text);
            const std::uintptr_t getter =
                img.Function(build == CameraBuild::Far5 ? PvpImage::TypeGetter(img.Next(), name, true)
                                                        : PvpImage::LockedTypeGetter(img.Next(), name, build == CameraBuild::Far6GetterDiffers ? 0x18 : 0x17));
            const std::uintptr_t jump = img.Function(Cat({{0xE9}, PvpImage::Rel(getter, img.Next() + 5)}));
            vtables[i] = Image::kBase + Image::kCode + 0x800 + i * 0x80;
            const std::uintptr_t update = i == 0 ? pawn : i == 1 || (i == 2 && !thirdOwnUpdate) ? base : own;
            img.Put(vtables[i], Cat({PvpImage::Ptr(own), PvpImage::Ptr(jump), PvpImage::Ptr(own), PvpImage::Ptr(own), PvpImage::Ptr(own), PvpImage::Ptr(update),
                                     PvpImage::Ptr(own), PvpImage::Ptr(own), PvpImage::Ptr(begin), PvpImage::Ptr(end)}));
            if (i == 1 && build != CameraBuild::Far5) {
                const std::uintptr_t second = build == CameraBuild::Far6SecondDiffers ? own : base;
                const std::uintptr_t secondBegin = build == CameraBuild::Far6StartDiffers ? own : begin;
                const std::uintptr_t secondEnd = build == CameraBuild::Far6EndDiffers ? own : end;
                img.Put(Image::kBase + Image::kCode + 0x800 + 6 * 0x80,
                        Cat({PvpImage::Ptr(own), PvpImage::Ptr(jump), PvpImage::Ptr(own), PvpImage::Ptr(own), PvpImage::Ptr(own), PvpImage::Ptr(second),
                             PvpImage::Ptr(own), PvpImage::Ptr(own), PvpImage::Ptr(secondBegin), PvpImage::Ptr(secondEnd)}));
            }
            if (i == 5 && build == CameraBuild::Far6TwoMortars)
                img.Put(Image::kBase + Image::kCode + 0x800 + 7 * 0x80, Cat({PvpImage::Ptr(own), PvpImage::Ptr(jump), PvpImage::Ptr(own)}));
        }
    }
};

void VehicleCameras() {
    namespace ve = dunia::vehicle;
    const CameraImage c;
    const ve::Result r = ve::Discover(c.img, c.img.module, c.pawn);
    if (!r.found) std::printf("  vehicle cameras: %s\n", r.why.c_str());
    CHECK(r.found && r.found->update == c.base);
    CHECK(r.found && std::equal(r.found->vtables.begin(), r.found->vtables.end(), c.vtables.begin() + 2));
    if (r.found) {
        CHECK(r.found->active == 0x19 && r.found->pawn == c.vtables[0]);
        // A vehicle camera counts as play only while it is in use: a parked
        // helicopter's must not let the pose through over a death or a menu.
        CHECK(ve::KindOf(*r.found, c.vtables[2], 1) == ve::Kind::Vehicle && ve::KindOf(*r.found, c.vtables[5], 1) == ve::Kind::Vehicle);
        CHECK(ve::KindOf(*r.found, c.vtables[4], 0) == ve::Kind::Idle);
        CHECK(ve::KindOf(*r.found, c.vtables[0], 1) == ve::Kind::Pawn);
        CHECK(ve::KindOf(*r.found, c.vtables[1], 1) == ve::Kind::Other);
    }
    const CameraImage split(false, "CCameraMortarComponent", 0x1A);
    CHECK(!ve::Discover(split.img, split.img.module, split.pawn).found);
    // Not the pawn's update; a vehicle camera that is not updated by the base; a class missing.
    CHECK(!ve::Discover(c.img, c.img.module, c.base + 1).found);
    const CameraImage own(true);
    CHECK(!ve::Discover(own.img, own.img.module, own.pawn).found);
    const CameraImage missing(false, "CCameraMortar");
    CHECK(!ve::Discover(missing.img, missing.img.module, missing.pawn).found);
    const CameraImage six(false, "CCameraMortarComponent", 0x19, CameraBuild::Far6);
    const ve::Result r6 = ve::Discover(six.img, six.img.module, six.pawn);
    if (!r6.found) std::printf("  vehicle cameras (Far Cry 6): %s\n", r6.why.c_str());
    CHECK(r6.found && r6.found->update == six.base && r6.found->active == 0x19 && r6.found->pawn == six.vtables[0]);
    CHECK(r6.found && std::equal(r6.found->vtables.begin(), r6.found->vtables.end(), six.vtables.begin() + 2));
    const std::pair<CameraBuild, const char*> refused[] = {
        {CameraBuild::Far6SecondDiffers, "do not agree"},
        {CameraBuild::Far6StartDiffers, "do not agree"},
        {CameraBuild::Far6EndDiffers, "do not agree"},
        {CameraBuild::Far6TwoMortars, "2 vtables hold the type getter of CCameraMortarComponent"},
        {CameraBuild::Far6GetterDiffers, "CCameraPawnComponent"},
    };
    for (const auto& [build, why] : refused) {
        const CameraImage off(false, "CCameraMortarComponent", 0x19, build);
        const ve::Result none = ve::Discover(off.img, off.img.module, off.pawn);
        if (none.why.find(why) == std::string::npos) std::printf("  vehicle cameras: %s\n", none.why.c_str());
        CHECK(!none.found && none.why.find(why) != std::string::npos);
    }
}

void PvpRoundState() {
    namespace st = dunia::state;
    PvpImage p;
    const st::Result r = st::Discover(p.img, p.img.module);
    if (!r.found) std::printf("  pvp round: %s\n", r.why.c_str());
    CHECK(r.found.has_value());
    if (!r.found) return;
    CHECK(r.found->getter == p.getter && r.found->game == PvpImage::kGame);
    CHECK(r.found->holder == 0x60 && r.found->rules == 0x18 && r.found->state == 0x90);
    // Before the game is up the state does not read, which is not a "no".
    CHECK(st::Read(p.img, *r.found) == st::Round::Unknown);
    // A PvP round's own getter, straight or through the jump its vtable holds.
    p.InState(p.getter);
    CHECK(st::Read(p.img, *r.found) == st::Round::Yes);
    p.InState(p.thunk);
    CHECK(st::Read(p.img, *r.found) == st::Round::Yes);
    // Any other state (the story, co-op, solo Arcade, a menu).
    p.InState(p.other);
    CHECK(st::Read(p.img, *r.found) == st::Round::No);
    // Between states there is none.
    p.img.Put(PvpImage::kObjects + 0x200 + 0x90, PvpImage::Ptr(0));
    CHECK(st::Read(p.img, *r.found) == st::Round::Unknown);

    const PvpImage loads("CFCXGRStateEditorPvPInRound", 0x00, false);
    CHECK(st::Discover(loads.img, loads.img.module).found.has_value());
    PvpImage twice;
    twice.img.Put(PvpImage::kObjects + 0x400, Cat({{0}, {'C', 'F', 'C', 'X', 'G', 'R', 'S', 't', 'a', 't', 'e', 'E', 'd', 'i', 't', 'o', 'r', 'P', 'v', 'P', 'I', 'n', 'R', 'o', 'u', 'n', 'd', 0}}));
    CHECK(!st::Discover(twice.img, twice.img.module).found);
    const PvpImage unnamed("CFCXGRStateEditorMapInGame");
    CHECK(!st::Discover(unnamed.img, unnamed.img.module).found);
    // The type compared with something else (r9d): not the question.
    const PvpImage unasked("CFCXGRStateEditorPvPInRound", 0x08);
    CHECK(!st::Discover(unasked.img, unasked.img.module).found);
}

#include "dunia_update_tests.inc"

#ifdef UHT_PRERELEASE_PROFILES_DIR
#include "dunia_tests.prerelease.inc"
#endif

int main() {
    uht::test::Run("Discovery", [] { Discovery(); });
    uht::test::Run("EyeTrackerHold", [] { EyeTrackerHold(); });
    uht::test::Run("VehicleCameras", [] { VehicleCameras(); });
    uht::test::Run("VehicleLeanHold", [] { VehicleLeanHold(); });
    uht::test::Run("CameraInUse", [] { CameraInUse(); });
    uht::test::Run("ALeanAtAWallDoesNotGrowInAVehicle", [] { ALeanAtAWallDoesNotGrowInAVehicle(); });
    uht::test::Run("PvpRoundState", [] { PvpRoundState(); });
    uht::test::Run("DiscoveryX86", [] { DiscoveryX86(); });
    uht::test::Run("ReticleX86", [] { ReticleX86(); });
    uht::test::Run("PawnCameraX86", [] { PawnCameraX86(); });
    uht::test::Run("SinglePlayerX86", [] { SinglePlayerX86(); });
    uht::test::Run("MagmaX86", [] { MagmaX86(); });
    uht::test::Run("DiscoveryFc3Own", [] { DiscoveryFc3Own(); });
    uht::test::Run("PawnCameraFc3Own", [] { PawnCameraFc3Own(); });
    uht::test::Run("SinglePlayerFc3Own", [] { SinglePlayerFc3Own(); });
    uht::test::Run("ReticleStackX86", [] { ReticleStackX86(); });
    uht::test::Run("Frame", [] { Frame(); });
    uht::test::Run("ViewFrame", [] { ViewFrame(); });
    uht::test::Run("Profiles", [] { Profiles(); });
    uht::test::Run("LeanAnswer", [] { LeanAnswer(); });
    uht::test::Run("Ray", [] { Ray(); });
    uht::test::Run("SightsPick", [] { SightsPick(); });
    uht::test::Run("Reticle", [] { Reticle(); });
    uht::test::Run("MagmaCanvasAtEveryShape", [] { MagmaCanvasAtEveryShape(); });
    uht::test::Run("WeaponView", [] { WeaponView(); });
#ifdef UHT_PRERELEASE_PROFILES_DIR
    uht::test::Run("PrereleaseTests", [] { PrereleaseTests(); });
#endif
    return test::Tally();
}
