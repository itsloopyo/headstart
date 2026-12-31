// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <algorithm>
#include <cmath>
#include <numbers>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <initializer_list>
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <tuple>
#include <utility>
#include <thread>
#include <vector>

#include "check.h"
#include "cry_aim.h"
#include "cry_body_math.h"
#include "cry_code.h"
#include "cry_discovery.h"
#include "cry_eye_lens.h"
#include "cry_eye_sites.h"
#include "cry_eyes_math.h"
#include "cry_eye_fog.h"
#include "cry_kept_registers.h"
#include "cry_near_numbers.h"
#include "cry_eyes_switch.h"
#include "cry_screen_stub.h"
#include "cry_frame.h"
#include "cry_game.h"
#include "cry_hud_place.h"
#include "cry_lens.h"
#include "cry_light_math.h"
#include "cry_profile.h"
#include "cry_state.h"
#include "cry_value.h"
#include "hud_shape.h"
#include "map_image.h"
#include "pose.h"
#include <cameraunlock/memory/process_memory.h>
#include "../../common/tests/profile_dirs.h"

namespace {

using namespace uht;
using test::Near;
using test::Throws;

// A module standing in for a game's: code, then constant data.
class Image final : public cameraunlock::memory::Memory, public cameraunlock::memory::CodeMap {
public:
    static constexpr std::uintptr_t kBase = 0x180000000ull;
    static constexpr std::size_t kCode = 0x4000, kConst = 0x2000, kData = 0x1000;

    Image() : bytes_(kCode + kConst + kData, 0xCC) {
        module.base = kBase;
        module.end = kBase + bytes_.size();
        module.code.push_back({kBase, kBase + kCode});
        module.readonly.push_back({kBase + kCode, kBase + kCode + kConst});
        module.writable.push_back({kBase + kCode + kConst, kBase + bytes_.size()});
        codeCursor_ = kBase + 0x10;
        constCursor_ = kBase + kCode;
    }

    bool Read(std::uintptr_t addr, void* out, std::size_t size) const override {
        if (addr < kBase || addr + size > kBase + bytes_.size()) return false;
        for (const cameraunlock::memory::Range& r : unreadable)
            if (addr < r.end && addr + size > r.begin) return false;
        std::memcpy(out, bytes_.data() + (addr - kBase), size);
        return true;
    }

    void Put(std::uintptr_t at, const std::vector<std::uint8_t>& b) { std::memcpy(bytes_.data() + (at - kBase), b.data(), b.size()); }
    void PutQword(std::uintptr_t at, std::uint64_t v) { std::memcpy(bytes_.data() + (at - kBase), &v, 8); }

    // Room for a function of `size` bytes with its own unwind entry; the body
    // goes in with Put once the addresses it refers to are known.
    std::uintptr_t Reserve(std::size_t size) {
        const std::uintptr_t at = codeCursor_;
        codeCursor_ += (size + 15) & ~std::size_t{15};
        functions_.push_back({at, at + size});
        return at;
    }
    std::uintptr_t Function(const std::vector<std::uint8_t>& body) {
        const std::uintptr_t at = Reserve(body.size());
        Put(at, body);
        return at;
    }
    // Room for code with no unwind entry, as a leaf function may have.
    std::uintptr_t Loose(std::size_t size) {
        const std::uintptr_t at = codeCursor_;
        codeCursor_ += (size + 15) & ~std::size_t{15};
        return at;
    }
    std::uintptr_t Table(std::size_t entries) {
        const std::uintptr_t at = constCursor_;
        constCursor_ += entries * 8;
        return at;
    }
    // Room in the writable data, past the fixed addresses tests name directly.
    std::uintptr_t Data(std::size_t size) {
        const std::uintptr_t at = dataCursor_;
        dataCursor_ += (size + 15) & ~std::size_t{15};
        return at;
    }
    // A string in the constant data, NUL on each side, as a compiler lays them out.
    std::uintptr_t String(const std::string& text) {
        const std::uintptr_t at = Table((text.size() + 2 + 7) / 8);
        std::vector<std::uint8_t> b{0};
        b.insert(b.end(), text.begin(), text.end());
        b.push_back(0);
        Put(at, b);
        return at + 1;
    }

    cameraunlock::memory::Range PartAt(std::uintptr_t at) const override {
        for (const cameraunlock::memory::Range& r : functions_)
            if (r.Contains(at)) return r;
        return {};
    }
    // `part`, reserved already, as a cold part of the function at `root`,
    // chained to it in the unwind table.
    void Chain(std::uintptr_t part, std::uintptr_t root) { roots_[part] = root; }

    std::uintptr_t RootOf(std::uintptr_t at) const override {
        const std::uintptr_t part = PartAt(at).begin;
        const auto chained = roots_.find(part);
        return chained == roots_.end() ? part : chained->second;
    }
    std::vector<cameraunlock::memory::Range> Parts(std::uintptr_t root) const override {
        std::vector<cameraunlock::memory::Range> out;
        for (const cameraunlock::memory::Range& r : functions_)
            if (r.begin == root || (roots_.count(r.begin) && roots_.at(r.begin) == root)) out.push_back(r);
        return out;
    }

    cameraunlock::memory::ModuleMap module;
    // Pages a running game would not let discovery read.
    std::vector<cameraunlock::memory::Range> unreadable;

private:
    std::vector<std::uint8_t> bytes_;
    std::vector<cameraunlock::memory::Range> functions_;
    std::map<std::uintptr_t, std::uintptr_t> roots_;
    std::uintptr_t codeCursor_ = 0, constCursor_ = 0, dataCursor_ = kBase + kCode + kConst + 0x400;
};

void Append32(std::vector<std::uint8_t>& b, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) b.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
}

// The displacement of a rel32 whose field starts at `field` in an instruction
// ending at `field + 4`.
std::uint32_t Rel(std::uintptr_t field, std::uintptr_t target) {
    return static_cast<std::uint32_t>(static_cast<std::int64_t>(target) - static_cast<std::int64_t>(field + 4));
}

struct Engine {
    std::uintptr_t vtable = 0, render = 0, frustum = 0, setFrustum = 0;
};

// What BuildEngine varies past the accessor pair.
struct EngineShape {
    std::uint32_t renderSlot = 0x48;
    // The name Render hands on as its pass's debug name.
    std::string renderName = "CSystem::Render";
    // The byte ahead of the name, which a compiler leaves a NUL and KCD2 0xFB.
    std::uint8_t beforeName = 0;
    // Another slot holding a function that names it too.
    bool secondNamer = false;
    // Kcd2: the FOV as asked stored at +0x34, replaced by a call a je may
    // skip, the result at +0x30. Kcd1: the same, the call in a cold part a
    // jne goes to. Saved: Kcd1's with the cold part keeping xmm3 across its
    // call. Escapes: Kcd1's with the cold part returning. Foreign: Kcd1's
    // with the cold part another function's. Prey: a constant at +0x34 and
    // the FOV once at +0x30. Twice: Prey's with the FOV stored at +0x34 too.
    // Sunk: Prey's with a copy of the FOV stored at +0x34 after the halving.
    // Unhalved: Kcd2's with no halving. Clamped: Kcd2's with the FOV clamped
    // before it is halved. Doubled: Prey's multiplied by a register holding
    // no constant. Twofold: Prey's multiplied by a 2.0 constant.
    enum class Frustum {
        Kcd2, Kcd1, Saved, Escapes, Foreign, Prey, Twice, Sunk, Unhalved, Clamped, Doubled, Twofold
    } frustum = Frustum::Kcd2;
    // Another function that ends in a jump to UpdateFrustum and is no SetFrustum.
    bool otherTail = false;
    // After the halving, a branch into cold code that calls and branches, a
    // shape seen in Kingdom Come: Deliverance; `lateHeld` keeps a copy of the
    // halved FOV in xmm4 across it.
    bool lateCold = false;
    bool lateHeld = false;
    // Code put into the Prey-shaped SetFrustum ahead of its FOV store.
    std::vector<std::uint8_t> preyExtra;
    // The name alone on the first page of constant data.
    bool namePage = false;
    // SetViewCamera hands the copy its size, `mov r8d, 0x218`, before its
    // jump to memcpy (seen in Crysis CrySystem.dll).
    bool memcpySet = false;
    std::uint32_t memcpySize = 0x218;
};

// The shapes discovery reads, written by hand from what Discover reads. As
// was seen in Prey, a second vtable sits directly ahead of ISystem's, so
// walking back from the accessors to the first entry that is not code would
// overshoot.
// `secondPair` lists the accessors again in a table no constructor takes;
// `rival` adds a second rebuild of the camera, called once, while UpdateFrustum
// is called from three more places.
// Render names itself in r9 (lea r9, [rip+name]; ret), and SetFrustum takes
// the shape `shape.frustum` says, the one seen in Kingdom Come II by default.
Engine BuildEngine(Image& img, std::uint32_t camera, std::uint32_t setSlot, bool secondPair = false, bool rival = false,
                   const EngineShape& shape = {}) {
    Engine e;
    const std::uintptr_t dummy = img.Function({0xC3});
    const std::uintptr_t name = img.String(shape.renderName);
    img.Put(name - 1, {shape.beforeName});
    if (shape.namePage) img.Table((0x1000 - (name - Image::kBase - Image::kCode)) / 8 + 1);
    const auto namer = [&] {
        const std::uintptr_t at = img.Reserve(8);
        std::vector<std::uint8_t> b{0x4C, 0x8D, 0x0D};  // lea r9, [rip+the name]
        Append32(b, Rel(at + 3, name));
        b.push_back(0xC3);  // ret
        img.Put(at, b);
        return at;
    };
    e.render = namer();

    const std::uintptr_t set = img.Reserve(shape.memcpySet ? 18 : 12);
    std::vector<std::uint8_t> setBody{0x48, 0x81, 0xC1};  // add rcx, camera
    Append32(setBody, camera);
    if (shape.memcpySet) {
        setBody.insert(setBody.end(), {0x41, 0xB8});  // mov r8d, sizeof(CCamera)
        Append32(setBody, shape.memcpySize);
    }
    setBody.push_back(0xE9);  // jmp the copy
    Append32(setBody, Rel(set + setBody.size(), dummy));
    img.Put(set, setBody);
    std::vector<std::uint8_t> getBody{0x48, 0x8D, 0x81};  // lea rax, [rcx+camera]
    Append32(getBody, camera);
    getBody.push_back(0xC3);  // ret
    const std::uintptr_t get = img.Function(getBody);

    // UpdateFrustum: every basis float of `this` read, then the planes written.
    std::vector<std::uint8_t> frustum;
    for (const std::uint8_t d : std::vector<std::uint8_t>{0x00, 0x04, 0x08, 0x10, 0x14, 0x18, 0x20, 0x24, 0x28})
        frustum.insert(frustum.end(), {0xF3, 0x0F, 0x10, 0x41, d});  // movss xmm0, [rcx+d]
    for (std::uint32_t d = 0x84; d < 0x84 + 24 * 4; d += 4) {
        frustum.insert(frustum.end(), {0xF3, 0x0F, 0x11, 0x81});  // movss [rcx+d32], xmm0
        Append32(frustum, d);
    }
    frustum.push_back(0xC3);
    e.frustum = img.Function(frustum);
    // A getter given the same camera, which reads part of the basis and writes nothing.
    const std::uintptr_t decoy = img.Function({
        0xF3, 0x0F, 0x10, 0x41, 0x00,  // movss xmm0, [rcx+0]
        0xF3, 0x0F, 0x10, 0x41, 0x04,  // movss xmm0, [rcx+4]
        0xC3,                          // ret
    });
    using Frustum = EngineShape::Frustum;
    const std::uintptr_t half = img.Table(1);
    img.Put(half, {0x00, 0x00, 0x00, 0x3F});  // 0.5f
    const std::uintptr_t two = img.Table(1);
    img.Put(two, {0x00, 0x00, 0x00, 0x40});  // 2.0f
    const bool cold = shape.frustum == Frustum::Kcd1 || shape.frustum == Frustum::Saved ||
                      shape.frustum == Frustum::Escapes || shape.frustum == Frustum::Foreign;
    const bool prey = shape.frustum == Frustum::Prey || shape.frustum == Frustum::Twice || shape.frustum == Frustum::Sunk ||
                      shape.frustum == Frustum::Doubled || shape.frustum == Frustum::Twofold;
    std::vector<std::uint8_t> sf;
    std::vector<std::pair<std::size_t, std::uintptr_t>> rels;  // rel32 fields and their targets
    const auto rel = [&](std::uintptr_t target) {
        rels.push_back({sf.size(), target});
        Append32(sf, 0);
    };
    std::size_t coldBack = 0;  // where the cold part jumps back to, as an offset into SetFrustum
    if (!prey) {
        sf = {
            0x48, 0x8B, 0xD9,                    // mov rbx, rcx
            0x8B, 0xF2,                          // mov esi, edx
            0x41, 0x8B, 0xF8,                    // mov edi, r8d
            0xF3, 0x0F, 0x11, 0x59, 0x34,        // movss [rcx+0x34], xmm3
        };
        if (cold) {
            sf.insert(sf.end(), {0x0F, 0x85});  // jne the cold part
            rel(0);
            coldBack = sf.size();
        } else {
            sf.insert(sf.end(), {0x74, 0x08});  // je past the call and the move
            sf.push_back(0xE8);  // call the replacement
            rel(dummy);
            sf.insert(sf.end(), {0x0F, 0x28, 0xD8});  // movaps xmm3, xmm0
        }
        sf.insert(sf.end(), {
            0x66, 0x0F, 0x6E, 0xF6,              // movd xmm6, esi
            0x0F, 0x5B, 0xF6,                    // cvtdq2ps xmm6, xmm6
            0x89, 0x73, 0x38,                    // mov [rbx+0x38], esi
            0x89, 0x7B, 0x3C,                    // mov [rbx+0x3c], edi
            0x66, 0x0F, 0x6E, 0xFF,              // movd xmm7, edi
            0xF3, 0x0F, 0x10, 0x4C, 0x24, 0x28,  // movss xmm1, [rsp+0x28]
            0xF3, 0x0F, 0x5E, 0xF1,              // divss xmm6, xmm1
            0x0F, 0x5B, 0xFF,                    // cvtdq2ps xmm7, xmm7
            0x0F, 0x28, 0xC6,                    // movaps xmm0, xmm6
            0xF3, 0x0F, 0x11, 0x5B, 0x30,        // movss [rbx+0x30], xmm3
            0xF3, 0x0F, 0x5E, 0xC7,              // divss xmm0, xmm7
            0xF3, 0x0F, 0x11, 0x43, 0x40,        // movss [rbx+0x40], xmm0
        });
    } else {
        sf = {
            0x48, 0x8B, 0xD9,                          // mov rbx, rcx
            0xC7, 0x41, 0x34, 0x00, 0x00, 0x40, 0x3F,  // mov dword [rcx+0x34], 0.75f
            0x89, 0x51, 0x38,                          // mov [rcx+0x38], edx
            0x44, 0x89, 0x41, 0x3C,                    // mov [rcx+0x3c], r8d
            0x66, 0x0F, 0x6E, 0xF2,                    // movd xmm6, edx
            0x0F, 0x5B, 0xF6,                          // cvtdq2ps xmm6, xmm6
            0xF3, 0x0F, 0x10, 0x4C, 0x24, 0x28,        // movss xmm1, [rsp+0x28]
            0xF3, 0x0F, 0x5E, 0xF1,                    // divss xmm6, xmm1
            0x66, 0x41, 0x0F, 0x6E, 0xF8,              // movd xmm7, r8d
            0x0F, 0x28, 0xC6,                          // movaps xmm0, xmm6
        };
        sf.insert(sf.end(), shape.preyExtra.begin(), shape.preyExtra.end());
        if (shape.frustum == Frustum::Twice) sf.insert(sf.end(), {0xF3, 0x0F, 0x11, 0x59, 0x34});  // movss [rcx+0x34], xmm3
        if (shape.frustum == Frustum::Sunk) sf.insert(sf.end(), {0x0F, 0x28, 0xE3});  // movaps xmm4, xmm3
        sf.insert(sf.end(), {
            0xF3, 0x0F, 0x11, 0x59, 0x30,              // movss [rcx+0x30], xmm3
            0x0F, 0x5B, 0xFF,                          // cvtdq2ps xmm7, xmm7
            0xF3, 0x0F, 0x5E, 0xC7,                    // divss xmm0, xmm7
            0xF3, 0x0F, 0x11, 0x41, 0x40,              // movss [rcx+0x40], xmm0
        });
    }
    if (shape.frustum == Frustum::Clamped) sf.insert(sf.end(), {0xF3, 0x0F, 0x5D, 0xD9});  // minss xmm3, xmm1
    if (shape.lateHeld) sf.insert(sf.end(), {0x0F, 0x28, 0xE3});  // movaps xmm4, xmm3
    if (shape.frustum == Frustum::Doubled) {
        sf.insert(sf.end(), {0xF3, 0x0F, 0x59, 0xD9});  // mulss xmm3, xmm1
    } else if (prey) {
        sf.insert(sf.end(), {0xF3, 0x0F, 0x59, 0x1D});  // mulss xmm3, [rip+half or two]
        rel(shape.frustum == Frustum::Twofold ? two : half);
    } else if (shape.frustum != Frustum::Unhalved) {
        sf.insert(sf.end(), {0xF3, 0x0F, 0x10, 0x15});  // movss xmm2, [rip+half]
        rel(half);
        sf.insert(sf.end(), {0xF3, 0x0F, 0x59, 0xDA});  // mulss xmm3, xmm2
    }
    if (shape.frustum == Frustum::Sunk) sf.insert(sf.end(), {0xF3, 0x0F, 0x11, 0x61, 0x34});  // movss [rcx+0x34], xmm4
    std::size_t lateRel = 0;
    if (shape.lateCold) {
        sf.insert(sf.end(), {0x0F, 0x85});  // jne the late cold part
        lateRel = rels.size();
        rel(0);
    }
    sf.push_back(0xE9);
    rel(e.frustum);
    const std::uintptr_t setFrustum = img.Reserve(sf.size());
    if (coldBack) {
        // The cold part, a shape seen in Kingdom Come: Deliverance: the call,
        // its result moved into xmm3, and a jump back after the jne.
        const std::uintptr_t part = img.Reserve(16);
        if (shape.frustum != Frustum::Foreign) img.Chain(part, setFrustum);
        std::vector<std::uint8_t> c;
        if (shape.frustum == Frustum::Saved) c = {0x0F, 0x28, 0xF3};  // movaps xmm6, xmm3
        c.push_back(0xE8);
        Append32(c, Rel(part + c.size(), dummy));
        if (shape.frustum == Frustum::Saved) c.insert(c.end(), {0x0F, 0x28, 0xDE});  // movaps xmm3, xmm6
        else c.insert(c.end(), {0x0F, 0x28, 0xD8});                                 // movaps xmm3, xmm0
        if (shape.frustum == Frustum::Escapes) {
            c.push_back(0xC3);
        } else {
            c.push_back(0xE9);
            Append32(c, Rel(part + c.size(), setFrustum + coldBack));
        }
        img.Put(part, c);
        rels[0].second = part;
    }
    if (shape.lateCold) {
        const std::uintptr_t part = img.Reserve(8);
        img.Chain(part, setFrustum);
        std::vector<std::uint8_t> c{0xE8};  // call
        Append32(c, Rel(part + 1, dummy));
        c.insert(c.end(), {0x75, 0x00});  // jne +0
        c.push_back(0xC3);                // ret
        img.Put(part, c);
        rels[lateRel].second = part;
    }
    for (const auto& [field, target] : rels) {
        const std::uint32_t r = Rel(setFrustum + field, target);
        std::memcpy(sf.data() + field, &r, 4);
    }
    img.Put(setFrustum, sf);
    if (shape.otherTail) {
        const std::uintptr_t other = img.Reserve(5);
        std::vector<std::uint8_t> o{0xE9};
        Append32(o, Rel(other + 1, e.frustum));
        img.Put(other, o);
    }
    e.setFrustum = setFrustum;

    const std::uint32_t getSlot = setSlot + 8;
    const std::uintptr_t siteA = img.Reserve(16);
    std::vector<std::uint8_t> a{0xFF, 0x90};  // call [rax+getSlot]
    Append32(a, getSlot);
    a.insert(a.end(), {0x48, 0x8B, 0xC8});  // mov rcx, rax
    a.push_back(0xE8);                      // call decoy
    Append32(a, Rel(siteA + 10, decoy));
    a.push_back(0xC3);  // ret
    img.Put(siteA, a);
    const std::uintptr_t siteB = img.Reserve(19);
    std::vector<std::uint8_t> b{0xFF, 0x90};  // call [rax+getSlot]
    Append32(b, getSlot);
    b.insert(b.end(), {0x48, 0x8B, 0xD8});  // mov rbx, rax
    b.insert(b.end(), {0x48, 0x8B, 0xCB});  // mov rcx, rbx
    b.push_back(0xE8);                      // call SetFrustum
    Append32(b, Rel(siteB + 13, setFrustum));
    b.push_back(0xC3);  // ret
    img.Put(siteB, b);
    if (rival) {
        const std::uintptr_t rebuild = img.Function(frustum);
        const std::uintptr_t siteC = img.Reserve(16);
        std::vector<std::uint8_t> c{0xFF, 0x90};  // call [rax+getSlot]
        Append32(c, getSlot);
        c.insert(c.end(), {0x48, 0x8B, 0xC8});  // mov rcx, rax
        c.push_back(0xE8);                      // call rebuild
        Append32(c, Rel(siteC + 10, rebuild));
        c.push_back(0xC3);  // ret
        img.Put(siteC, c);
        for (int i = 0; i < 3; ++i) {
            const std::uintptr_t caller = img.Reserve(6);
            std::vector<std::uint8_t> call{0xE8};  // call the frustum update
            Append32(call, Rel(caller + 1, e.frustum));
            call.push_back(0xC3);  // ret
            img.Put(caller, call);
        }
    }

    const std::uintptr_t other = img.Table(9);
    for (int i = 0; i < 9; ++i) img.PutQword(other + i * 8, dummy);
    e.vtable = img.Table(setSlot / 8 + 2);
    for (std::uint32_t off = 0; off < setSlot; off += 8) img.PutQword(e.vtable + off, dummy);
    img.PutQword(e.vtable + shape.renderSlot, e.render);
    if (shape.secondNamer) img.PutQword(e.vtable + shape.renderSlot + 8, namer());
    img.PutQword(e.vtable + setSlot, set);
    img.PutQword(e.vtable + setSlot + 8, get);
    if (secondPair) {
        const std::uintptr_t again = img.Table(2);
        img.PutQword(again, set);
        img.PutQword(again + 8, get);
    }

    // Each vtable's constructor.
    for (const std::uintptr_t vt : {other, e.vtable}) {
        const std::uintptr_t ctor = img.Reserve(11);
        std::vector<std::uint8_t> c{0x48, 0x8D, 0x05};  // lea rax, [rip+vtable]
        Append32(c, Rel(ctor + 3, vt));
        c.insert(c.end(), {0x48, 0x89, 0x01});  // mov [rcx], rax
        c.push_back(0xC3);                      // ret
        img.Put(ctor, c);
    }
    return e;
}

// A tagged ray query, written by hand from what FindPhysicalWorld reads (the
// shape was seen in Kingdom Come: Deliverance II): mov rcx, [rip+world];
// lea r8, [tag]; mov r9d, 4; mov rax, [rcx]; call [rax+slot]. Padded either
// side, as the discovery reads 0x30 bytes round the tag's lea.
struct RayQueryShape {
    std::int32_t caller = 4;
    // mov r9d ahead of the tag's lea rather than after it.
    bool callerFirst = false;
    // The vtable in r8 and `call [r8+slot]` rather than rax.
    bool r8Base = false;
    // Another global loaded into rcx ahead of the world's load.
    std::uintptr_t otherFirst = 0;
    // rcx loaded from another global after the vtable load, as for the next call.
    std::uintptr_t otherAfter = 0;
    // The register called through is not loaded from [rcx].
    bool unloadedBase = false;
};

void PutRayQuery(Image& img, std::uintptr_t world, std::uintptr_t tag, std::uint32_t slot, const RayQueryShape& s = {}) {
    img.Function(std::vector<std::uint8_t>(0x40, 0x90));
    const std::uintptr_t at = img.Reserve(64);
    std::vector<std::uint8_t> b;
    const auto rip = [&](std::initializer_list<std::uint8_t> op, std::uintptr_t target) {
        b.insert(b.end(), op);
        Append32(b, Rel(at + b.size(), target));
    };
    const auto mov9 = [&] {
        b.insert(b.end(), {0x41, 0xB9});  // mov r9d, the caller
        Append32(b, static_cast<std::uint32_t>(s.caller));
    };
    if (s.otherFirst) rip({0x48, 0x8B, 0x0D}, s.otherFirst);  // mov rcx, [rip+another global]
    rip({0x48, 0x8B, 0x0D}, world);                           // mov rcx, [rip+world]
    if (s.callerFirst) mov9();
    rip({0x4C, 0x8D, 0x05}, tag);  // lea r8, [rip+tag]
    if (!s.callerFirst) mov9();
    if (!s.unloadedBase) {
        if (s.r8Base) b.insert(b.end(), {0x4C, 0x8B, 0x01});  // mov r8, [rcx]
        else b.insert(b.end(), {0x48, 0x8B, 0x01});           // mov rax, [rcx]
    }
    if (s.otherAfter) rip({0x48, 0x8B, 0x0D}, s.otherAfter);  // mov rcx, [rip+another global]
    if (s.r8Base) b.insert(b.end(), {0x41, 0xFF, 0x90});      // call [r8+slot]
    else b.insert(b.end(), {0xFF, 0x90});                     // call [rax+slot]
    Append32(b, slot);
    b.push_back(0xC3);  // ret
    img.Put(at, b);
    img.Function(std::vector<std::uint8_t>(0x40, 0x90));
}

void PhysicalWorldTests() {
    std::printf("physical world\n");
    {
        Image img;
        BuildEngine(img, 0x788, 0x380);
        const std::uintptr_t world = img.Data(8);
        const std::uintptr_t game = img.String("RayWorldIntersection(Game)");
        const std::uintptr_t ai = img.String("RayWorldIntersection(AI)");
        PutRayQuery(img, world, game, 0x118);
        PutRayQuery(img, world, ai, 0x118);
        const cry::Result r = cry::Discover(img, img.module, img);
        CHECK(r.found && r.found->physicalWorld);
        if (r.found && r.found->physicalWorld) {
            CHECK(r.found->physicalWorld->global == world);
            CHECK(r.found->physicalWorld->slot == 0x118);
            CHECK(r.found->physicalWorld->caller == 4);
        } else if (r.found) {
            std::printf("  why: %s\n", r.found->physicalWorldWhy.c_str());
        }
    }
    {
        Image img;
        BuildEngine(img, 0x788, 0x380);
        const cry::Result r = cry::Discover(img, img.module, img);
        CHECK(r.found && !r.found->physicalWorld &&
              r.found->physicalWorldWhy.find("no \"RayWorldIntersection(<module>)\" name tag") != std::string::npos);
    }
    {
        // A tag that is not the engine's: no closing bracket at the string's end.
        Image img;
        BuildEngine(img, 0x788, 0x380);
        PutRayQuery(img, img.Data(8), img.String("RayWorldIntersection(Game) extra"), 0x118);
        const cry::Result r = cry::Discover(img, img.module, img);
        CHECK(r.found && !r.found->physicalWorld &&
              r.found->physicalWorldWhy.find("no \"RayWorldIntersection(<module>)\" name tag") != std::string::npos);
    }
    const auto found = [](const std::function<void(Image&, std::uintptr_t world, std::uintptr_t tag)>& put) {
        Image img;
        BuildEngine(img, 0x788, 0x380);
        const std::uintptr_t world = img.Data(8);
        put(img, world, img.String("RayWorldIntersection(Game)"));
        const cry::Result r = cry::Discover(img, img.module, img);
        if (r.found && !r.found->physicalWorld) std::printf("  why: %s\n", r.found->physicalWorldWhy.c_str());
        return std::pair{r.found ? r.found->physicalWorld : std::nullopt, world};
    };
    {
        // The caller handed before the tag, and the vtable in r8: both still read.
        const auto [w, world] = found([](Image& img, std::uintptr_t world, std::uintptr_t tag) {
            PutRayQuery(img, world, tag, 0x118, {.caller = 4, .callerFirst = true, .r8Base = true});
        });
        CHECK(w && w->global == world && w->slot == 0x118 && w->caller == 4);
    }
    {
        // Another global in rcx before the world's load, and another after the
        // vtable is read (for the next call): only the world's is counted, so
        // the lone call still names it.
        const auto [w, world] = found([](Image& img, std::uintptr_t world, std::uintptr_t tag) {
            PutRayQuery(img, world, tag, 0x118, {.otherFirst = img.Data(8), .otherAfter = img.Data(8)});
        });
        CHECK(w && w->global == world);
    }
    {
        // The register called through is never loaded from the world: no call counts.
        Image img;
        BuildEngine(img, 0x788, 0x380);
        PutRayQuery(img, img.Data(8), img.String("RayWorldIntersection(Game)"), 0x118, {.unloadedBase = true});
        const cry::Result r = cry::Discover(img, img.module, img);
        CHECK(r.found && !r.found->physicalWorld &&
              r.found->physicalWorldWhy.find("no call through a world's vtable") != std::string::npos);
    }
    {
        // One stray caller among three: the most common is taken.
        const auto [w, world] = found([](Image& img, std::uintptr_t world, std::uintptr_t tag) {
            PutRayQuery(img, world, tag, 0x118);
            PutRayQuery(img, world, tag, 0x118);
            PutRayQuery(img, world, tag, 0x118, {.caller = 1});
        });
        CHECK(w && w->caller == 4);
    }
    {
        // Two callers as often as each other: neither is taken.
        Image img;
        BuildEngine(img, 0x788, 0x380);
        const std::uintptr_t world = img.Data(8);
        const std::uintptr_t tag = img.String("RayWorldIntersection(Game)");
        PutRayQuery(img, world, tag, 0x118);
        PutRayQuery(img, world, tag, 0x118, {.caller = 1});
        const cry::Result r = cry::Discover(img, img.module, img);
        CHECK(r.found && !r.found->physicalWorld &&
              r.found->physicalWorldWhy.find("2 different callers in r9d") != std::string::npos);
    }
    {
        // Two slots: one of them is not the ray query.
        Image img;
        BuildEngine(img, 0x788, 0x380);
        const std::uintptr_t world = img.Data(8);
        const std::uintptr_t tag = img.String("RayWorldIntersection(Game)");
        PutRayQuery(img, world, tag, 0x118);
        PutRayQuery(img, world, tag, 0x120);
        const cry::Result r = cry::Discover(img, img.module, img);
        CHECK(r.found && !r.found->physicalWorld &&
              r.found->physicalWorldWhy.find("2 different vtable slots") != std::string::npos);
    }
    {
        // Two globals as often as each other: neither is taken.
        Image img;
        BuildEngine(img, 0x788, 0x380);
        const std::uintptr_t tag = img.String("RayWorldIntersection(Game)");
        PutRayQuery(img, img.Data(8), tag, 0x118);
        PutRayQuery(img, img.Data(8), tag, 0x118);
        const cry::Result r = cry::Discover(img, img.module, img);
        CHECK(r.found && !r.found->physicalWorld && r.found->physicalWorldWhy.find("equally often") != std::string::npos);
    }
}

std::uintptr_t Rtti(Image& img, const std::string& decorated, const std::vector<std::uintptr_t>& entries);

void DiscoveryTests() {
    std::printf("discovery\n");
    {
        Image img;
        const Engine e = BuildEngine(img, 0x788, 0x380);
        const cry::Result r = cry::Discover(img, img.module, img);
        CHECK(r.found.has_value());
        if (r.found) {
            CHECK(r.found->systemVtable == e.vtable);
            CHECK(r.found->setViewCameraSlot == 0x380);
            CHECK(r.found->getViewCameraSlot == 0x388);
            CHECK(r.found->viewCamera == 0x788);
            CHECK(r.found->render == e.render);
            CHECK(r.found->renderSlot == 0x48);
            CHECK(r.found->updateFrustum == e.frustum);
            CHECK(r.found->setViewCamera != 0);
            CHECK(r.found->setFrustum == e.setFrustum);
            CHECK(r.found->fovField == 0x30);
            CHECK(r.found->ratioField == 0x40);
        } else {
            std::printf("  why: %s\n", r.why.c_str());
        }
    }
    {
        // Render found wherever it sits ahead of SetViewCamera.
        Image img;
        const Engine e = BuildEngine(img, 0x788, 0x380, false, false, {.renderSlot = 0x50});
        const cry::Result r = cry::Discover(img, img.module, img);
        CHECK(r.found && r.found->render == e.render && r.found->renderSlot == 0x50);
    }
    {
        // A longer name that starts the same is not Render's.
        Image img;
        BuildEngine(img, 0x788, 0x380, false, false, {.renderName = "CSystem::RenderEnd"});
        const cry::Result r = cry::Discover(img, img.module, img);
        CHECK(!r.found && r.why.find("no function takes the address of a \"CSystem::Render\" string") != std::string::npos);
    }
    {
        // Two slots naming Render: neither is taken.
        Image img;
        BuildEngine(img, 0x788, 0x380, false, false, {.secondNamer = true});
        const cry::Result r = cry::Discover(img, img.module, img);
        CHECK(!r.found && r.why.find("2 slots ahead of SetViewCamera hold a function naming") != std::string::npos);
    }
    {
        // KCD2 pads the name with 0xFB, which still starts it; a letter ahead of it makes another name.
        Image padded, longer;
        const Engine e = BuildEngine(padded, 0x788, 0x380, false, false, {.beforeName = 0xFB});
        BuildEngine(longer, 0x788, 0x380, false, false, {.beforeName = 'X'});
        const cry::Result p = cry::Discover(padded, padded.module, padded);
        const cry::Result l = cry::Discover(longer, longer.module, longer);
        CHECK(p.found && p.found->render == e.render);
        CHECK(!l.found && l.why.find("no function takes the address of a \"CSystem::Render\" string") != std::string::npos);
    }
    {
        // The SetFrustum shape seen in Prey: a constant at +0x34 and the FOV
        // stored once, at +0x30.
        Image img;
        const Engine e = BuildEngine(img, 0x788, 0x380, false, false, {.frustum = EngineShape::Frustum::Prey});
        const cry::Result r = cry::Discover(img, img.module, img);
        CHECK(r.found && r.found->setFrustum == e.setFrustum && r.found->fovField == 0x30 && r.found->ratioField == 0x40);
        if (!r.found) std::printf("  why: %s\n", r.why.c_str());
    }
    {
        // The FOV stored in two fields with no branch between: neither is taken.
        Image img;
        BuildEngine(img, 0x788, 0x380, false, false, {.frustum = EngineShape::Frustum::Twice});
        const cry::Result r = cry::Discover(img, img.module, img);
        CHECK(!r.found && r.why.find("stores the FOV it halves into 2 fields: +0x30 +0x34") != std::string::npos);
    }
    {
        // The FOV kept in xmm3 across the cold part's call is still the one
        // stored at +0x34, so neither field is taken.
        Image img;
        BuildEngine(img, 0x788, 0x380, false, false, {.frustum = EngineShape::Frustum::Saved});
        const cry::Result r = cry::Discover(img, img.module, img);
        CHECK(!r.found && r.why.find("stores the FOV it halves into 2 fields: +0x30 +0x34") != std::string::npos);
    }
    {
        // Cold code past the halving that cannot be followed is passed over
        // once nothing the walk looks for is left, and refused while a copy
        // of the halved FOV could still be stored.
        Image late, held;
        const Engine e = BuildEngine(late, 0x788, 0x380, false, false, {.frustum = EngineShape::Frustum::Kcd1, .lateCold = true});
        BuildEngine(held, 0x788, 0x380, false, false,
                    {.frustum = EngineShape::Frustum::Kcd1, .lateCold = true, .lateHeld = true});
        const cry::Result r = cry::Discover(late, late.module, late);
        const cry::Result h = cry::Discover(held, held.module, held);
        CHECK(r.found && r.found->setFrustum == e.setFrustum && r.found->fovField == 0x30);
        if (!r.found) std::printf("  why: %s\n", r.why.c_str());
        CHECK(!h.found && h.why.find("to code that branches or leaves before it comes back") != std::string::npos);
    }
    {
        // A copy of the FOV stored after the halving counts as a second field.
        Image img;
        BuildEngine(img, 0x788, 0x380, false, false, {.frustum = EngineShape::Frustum::Sunk});
        const cry::Result r = cry::Discover(img, img.module, img);
        CHECK(!r.found && r.why.find("stores the FOV it halves into 2 fields: +0x30 +0x34") != std::string::npos);
    }
    {
        // Cold code that never comes back, or that is another function's, is refused.
        Image escapes, foreign;
        BuildEngine(escapes, 0x788, 0x380, false, false, {.frustum = EngineShape::Frustum::Escapes});
        BuildEngine(foreign, 0x788, 0x380, false, false, {.frustum = EngineShape::Frustum::Foreign});
        const cry::Result e = cry::Discover(escapes, escapes.module, escapes);
        const cry::Result f = cry::Discover(foreign, foreign.module, foreign);
        CHECK(!e.found && e.why.find("to code that branches or leaves before it comes back") != std::string::npos);
        CHECK(!f.found && f.why.find("out of the function") != std::string::npos);
    }
    {
        // An unreadable page in the constant data is skipped, not a failure;
        // a name on an unreadable page is not found.
        Image elsewhere, onName;
        const Engine e = BuildEngine(elsewhere, 0x788, 0x380);
        BuildEngine(onName, 0x788, 0x380, false, false, {.namePage = true});
        const std::uintptr_t constants = Image::kBase + Image::kCode;
        elsewhere.unreadable.push_back({constants + 0x1000, constants + 0x2000});
        onName.unreadable.push_back({constants, constants + 0x1000});
        const cry::Result r = cry::Discover(elsewhere, elsewhere.module, elsewhere);
        const cry::Result n = cry::Discover(onName, onName.module, onName);
        CHECK(r.found && r.found->render == e.render);
        CHECK(!n.found && n.why.find("no function takes the address of a \"CSystem::Render\" string "
                                     "(constant data pages unreadable: 1)") != std::string::npos);
    }
    {
        // Shapes the walk cannot follow, or that hide where the FOV goes.
        struct Case {
            std::vector<std::uint8_t> extra;
            const char* why;
        };
        const Case cases[] = {
            {{0x75, 0xFE}, "goes back at +"},                                     // jne to itself
            {{0x74, 0x01, 0x48, 0x8B, 0xC0}, "which is no instruction it runs"},  // je into mov rax, rax
            {{0xF3, 0x0F, 0x11, 0x59, 0xF0}, "stores at a negative offset from the camera"},  // movss [rcx-0x10], xmm3
            {{0xF3, 0x0F, 0x11, 0x5C, 0x24, 0x10}, "puts the FOV it halves somewhere other than the camera"},  // movss [rsp+0x10], xmm3
            {{0x66, 0x0F, 0x7E, 0xD8}, "puts the FOV it halves somewhere other than the camera"},  // movd eax, xmm3
        };
        for (const Case& c : cases) {
            Image img;
            BuildEngine(img, 0x788, 0x380, false, false, {.frustum = EngineShape::Frustum::Prey, .preyExtra = c.extra});
            const cry::Result r = cry::Discover(img, img.module, img);
            CHECK(!r.found && r.why.find(c.why) != std::string::npos);
            if (r.found || r.why.find(c.why) == std::string::npos) std::printf("  why: %s\n", r.why.c_str());
        }
    }
    {
        // Two registers holding the same two FOVs where two paths meet hold
        // one value: stored into two fields, neither is taken.
        Image img;
        BuildEngine(img, 0x788, 0x380, false, false,
                    {.frustum = EngineShape::Frustum::Prey,
                     .preyExtra = {0x0F, 0x28, 0xE3,              // movaps xmm4, xmm3
                                   0x74, 0x0B,                    // je past the call and both moves
                                   0xE8, 0x00, 0x00, 0x00, 0x00,  // call +0
                                   0x0F, 0x28, 0xD8,              // movaps xmm3, xmm0
                                   0x0F, 0x28, 0xE0,              // movaps xmm4, xmm0
                                   0x48, 0x8B, 0xCB,              // mov rcx, rbx
                                   0x0F, 0x28, 0xC6,              // movaps xmm0, xmm6
                                   0xF3, 0x0F, 0x11, 0x61, 0x34}});  // movss [rcx+0x34], xmm4
        const cry::Result r = cry::Discover(img, img.module, img);
        CHECK(!r.found && r.why.find("stores the FOV it halves into 2 fields: +0x30 +0x34") != std::string::npos);
        if (r.found) std::printf("  found +%x\n", r.found->fovField);
    }
    {
        // The SetFrustum shape seen in KCD1: the FOV replaced in a cold part a branch goes to,
        // and another function tail-jumping to UpdateFrustum beside it.
        Image img;
        const Engine e =
            BuildEngine(img, 0x788, 0x380, false, false, {.frustum = EngineShape::Frustum::Kcd1, .otherTail = true});
        const cry::Result r = cry::Discover(img, img.module, img);
        CHECK(r.found && r.found->setFrustum == e.setFrustum && r.found->fovField == 0x30 && r.found->ratioField == 0x40);
        if (!r.found) std::printf("  why: %s\n", r.why.c_str());
    }
    {
        // A FOV clamped before it is halved is no value the walk can name.
        Image img;
        BuildEngine(img, 0x788, 0x380, false, false, {.frustum = EngineShape::Frustum::Clamped});
        const cry::Result r = cry::Discover(img, img.module, img);
        CHECK(!r.found && r.why.find("when it holds no FOV") != std::string::npos);
    }
    {
        // xmm3 multiplied by something other than 0.5 is no projection's half angle.
        Image img;
        BuildEngine(img, 0x788, 0x380, false, false, {.frustum = EngineShape::Frustum::Doubled});
        const cry::Result r = cry::Discover(img, img.module, img);
        CHECK(!r.found && r.why.find("by something other than a 0.5 constant") != std::string::npos);
        Image twofold;
        BuildEngine(twofold, 0x788, 0x380, false, false, {.frustum = EngineShape::Frustum::Twofold});
        const cry::Result t = cry::Discover(twofold, twofold.module, twofold);
        CHECK(!t.found && t.why.find("by something other than a 0.5 constant") != std::string::npos);
    }
    {
        // A SetFrustum that never halves its FOV has no field to call the one drawn with.
        Image img;
        BuildEngine(img, 0x788, 0x380, false, false, {.frustum = EngineShape::Frustum::Unhalved, .otherTail = true});
        const cry::Result r = cry::Discover(img, img.module, img);
        CHECK(!r.found && r.why.find("0 functions ending in a jump to UpdateFrustum are SetFrustum") != std::string::npos &&
              r.why.find("never halves its FOV argument in xmm3") != std::string::npos &&
              r.why.find("stores its width argument into 0 fields") != std::string::npos);
    }
    {
        Image img;
        img.Function({0xC3});
        const cry::Result r = cry::Discover(img, img.module, img);
        CHECK(!r.found);
        CHECK(r.why.find("no ISystem") != std::string::npos);
    }
    {
        // Kingdom Come: Deliverance II: a second accessor pair outside ISystem's vtable.
        Image img;
        const Engine e = BuildEngine(img, 0x288, 0x430, true);
        const cry::Result r = cry::Discover(img, img.module, img);
        CHECK(r.found.has_value());
        if (r.found) {
            CHECK(r.found->viewCamera == 0x288);
            CHECK(r.found->systemVtable == e.vtable);
        } else {
            std::printf("  why: %s\n", r.why.c_str());
        }
    }
    {
        Image img;
        BuildEngine(img, 0x288, 0x398);
        BuildEngine(img, 0x398, 0x3a8);
        const cry::Result r = cry::Discover(img, img.module, img);
        CHECK(!r.found);
        CHECK(r.why.find("more than one SetViewCamera/GetViewCamera pair passes") != std::string::npos);
    }
    {
        Image img;
        const Engine e = BuildEngine(img, 0x288, 0x430, false, true);
        const cry::Result r = cry::Discover(img, img.module, img);
        CHECK(r.found.has_value() && r.found->updateFrustum == e.frustum);
        if (r.found) CHECK(!r.found->multiplayer && r.found->multiplayerWhy.find("no \"IsMultiplayer\"") != std::string::npos);
    }
    {
        // The IsMultiplayer script bind, written by hand from what discovery
        // reads, in the order seen in Prey: the bind's address taken just
        // before the name's, another bind's just after.
        Image img;
        BuildEngine(img, 0x788, 0x380);
        const std::uintptr_t name = img.Table(4) + 1;
        const char text[] = "IsMultiplayer";
        img.Put(name - 1, {0});
        img.Put(name, std::vector<std::uint8_t>(text, text + sizeof(text)));
        const std::uintptr_t flag = Image::kBase + Image::kCode + Image::kConst + 0x181;
        const std::uintptr_t push = img.Function({0xC3});
        const std::uintptr_t bind = img.Reserve(15);
        std::vector<std::uint8_t> b{0x48, 0x8B, 0xCA,   // mov rcx, rdx
                                    0x48, 0x8D, 0x15};  // lea rdx, [rip+the flag]
        Append32(b, Rel(bind + 6, flag));
        b.push_back(0xE9);  // jmp push
        Append32(b, Rel(bind + 11, push));
        img.Put(bind, b);
        const std::uintptr_t other = img.Function({
            0x48, 0x8D, 0x15, 0, 0, 0, 0,  // lea rdx, [rip+0]
            0xC3,                          // ret
        });
        const std::uintptr_t reg = img.Reserve(22);
        std::vector<std::uint8_t> r{0x48, 0x8D, 0x05};  // lea rax, [rip+the bind]
        Append32(r, Rel(reg + 3, bind));
        r.insert(r.end(), {0x48, 0x8D, 0x0D});  // lea rcx, [rip+the name]
        Append32(r, Rel(reg + 10, name));
        r.insert(r.end(), {0x48, 0x8D, 0x05});  // lea rax, [rip+another bind]
        Append32(r, Rel(reg + 17, other));
        r.push_back(0xC3);  // ret
        img.Put(reg, r);
        const cry::Result found = cry::Discover(img, img.module, img);
        CHECK(found.found.has_value());
        if (found.found) CHECK(found.found->multiplayer == flag);
    }
    {
        // The console: the global loaded into rcx before a variable's name and
        // a call through its vtable whose answer is tested, 24 times for the
        // console at +0xB8 and 4 for another global; 30 calls at +0x110 on the
        // console whose answer is left are not counted. The float variable's
        // GetFVal and the integer variable's Set(float) are read off their
        // classes' vtables, or with no RTTI for them, off what 4 answers are
        // called through with xmm0 taken after (+0x20) and 6 with xmm1 written
        // first (setFloatAt).
        const auto build = [](Image& img, bool used, bool variables, std::uint8_t getCVar = 0xB8, std::size_t setFloatAt = 0x40,
                              bool uses = false) {
            BuildEngine(img, 0x788, 0x380);
            const std::uintptr_t name = img.Table(2);
            img.Put(name, {'c', 'l', '_', 'f', 'o', 'v', 0});
            const std::uintptr_t console = Image::kBase + Image::kCode + Image::kConst + 0x40;
            const std::uintptr_t other = Image::kBase + Image::kCode + Image::kConst + 0x48;
            const auto site = [&](std::uintptr_t global, std::uint8_t slotLow, std::uint8_t slotHigh, bool test,
                                  const std::vector<std::uint8_t>& then = {}) {
                const std::uintptr_t at = img.Reserve(48);
                std::vector<std::uint8_t> b{0x48, 0x8B, 0x0D};  // mov rcx, [rip+global]
                Append32(b, Rel(at + 3, global));
                b.insert(b.end(), {0x48, 0x8D, 0x15});  // lea rdx, [rip+the name]
                Append32(b, Rel(at + 10, name));
                b.insert(b.end(), {0x48, 0x8B, 0x01});                     // mov rax, [rcx]
                b.insert(b.end(), {0xFF, 0x90, slotLow, slotHigh, 0, 0});  // call [rax+slot]
                if (test) b.insert(b.end(), {0x48, 0x85, 0xC0});           // test rax, rax
                else b.insert(b.end(), {0x90, 0x90, 0x90});                // nop
                b.insert(b.end(), then.begin(), then.end());
                b.push_back(0xC3);                                         // ret
                img.Put(at, b);
            };
            const std::vector<std::uint8_t> read{0x48, 0x8B, 0xC8,  // mov rcx, rax
                                                 0x48, 0x8B, 0x00,  // mov rax, [rax]
                                                 0xFF, 0x50, 0x20,  // call [rax+0x20]
                                                 0x0F, 0x28, 0xF0};  // movaps xmm6, xmm0
            const std::vector<std::uint8_t> set{0x48, 0x8B, 0xC8,  // mov rcx, rax
                                                0x4C, 0x8B, 0x00,  // mov r8, [rax]
                                                0x0F, 0x57, 0xC9,  // xorps xmm1, xmm1
                                                0x41, 0xFF, 0x50, static_cast<std::uint8_t>(setFloatAt)};  // call [r8+setFloatAt]
            for (int i = 0; i < 24; ++i) site(console, getCVar, 0, used, !uses ? std::vector<std::uint8_t>{} : i < 4 ? read : i < 10 ? set : std::vector<std::uint8_t>{});
            for (int i = 0; i < 4; ++i) site(other, getCVar, 0, used);
            for (int i = 0; i < 30; ++i) site(console, 0x10, 1, false);
            if (variables) {
                const std::uintptr_t ret = img.Function({0xC3});
                const std::uintptr_t getFVal = img.Function({0xF3, 0x0F, 0x10, 0x41, 0x48,  // movss xmm0, [rcx+0x48]
                                                             0xC3});                       // ret
                const std::uintptr_t setFloat = img.Function({0x48, 0x8B, 0x01,        // mov rax, [rcx]
                                                              0xF3, 0x0F, 0x2C, 0xD1,  // cvttss2si edx, xmm1
                                                              0xFF, 0x60, 0x38});      // jmp [rax+0x38]
                std::vector<std::uintptr_t> floats(10, ret), ints(10, ret);
                floats[0x20 / 8] = getFVal;
                ints[setFloatAt / 8] = setFloat;
                Rtti(img, "CXConsoleVariableFloat", floats);
                Rtti(img, "CXConsoleVariableInt", ints);
            }
            return console;
        };
        {
            Image img;
            const std::uintptr_t console = build(img, true, true);
            const cry::Result r = cry::Discover(img, img.module, img);
            CHECK(r.found.has_value() && r.found->console && r.found->console->global == console &&
                  r.found->console->getCVar == 0xB8 && r.found->console->getFVal == 0x20 && r.found->console->setFloat == 0x40);
        }
        {
            Image img;
            const std::uintptr_t console = build(img, true, true, 0xC8, 0x48);
            const cry::Result r = cry::Discover(img, img.module, img);
            CHECK(r.found.has_value() && r.found->console && r.found->console->global == console &&
                  r.found->console->getCVar == 0xC8 && r.found->console->setFloat == 0x48);
        }
        {
            Image img;
            build(img, false, true);
            const cry::Result r = cry::Discover(img, img.module, img);
            CHECK(r.found.has_value() && !r.found->console && r.found->consoleWhy.find("no global and slot are clearly") != std::string::npos);
        }
        {
            Image img;
            build(img, true, false);
            const cry::Result r = cry::Discover(img, img.module, img);
            CHECK(r.found.has_value() && !r.found->console &&
                  r.found->consoleWhy.find("0 RTTI type descriptors named .?AVCXConsoleVariableFloat@@") != std::string::npos &&
                  r.found->consoleWhy.find("of 24 GetCVar answers, 0 are called") != std::string::npos);
        }
        {
            Image img;
            const std::uintptr_t console = build(img, true, false, 0xB8, 0x48, true);
            const cry::Result r = cry::Discover(img, img.module, img);
            CHECK(r.found.has_value() && r.found->console && r.found->console->global == console &&
                  r.found->console->getCVar == 0xB8 && r.found->console->getFVal == 0x20 && r.found->console->setFloat == 0x48);
            if (r.found && !r.found->console) std::printf("console: %s\n", r.found->consoleWhy.c_str());
        }
        {
            // Set(float) through the same slot GetFVal is read through: not told apart.
            Image img;
            build(img, true, false, 0xB8, 0x20, true);
            const cry::Result r = cry::Discover(img, img.module, img);
            CHECK(r.found.has_value() && !r.found->console && r.found->consoleWhy.find("does not tell GetFVal and Set(float)") != std::string::npos);
        }
    }
    {
        Image img;
        BuildEngine(img, 0x788, 0x380);
        const cry::Result r = cry::Discover(img, img.module, img);
        CHECK(r.found.has_value() && !r.found->console && r.found->consoleWhy.find("no global and slot are clearly") != std::string::npos);
    }
    {
        // The camera-space body render, written by hand from what
        // FindCameraSpaceBody reads (the shape was seen in Prey): node in rsi
        // and entity in r15 from the start, the camera-space bit taken from the
        // node's byte at +0xAC, the entity's world matrix from its getter at
        // +0xE8, and the offset pointer at +0x68 null-checked just ahead of
        // GetViewCamera and loaded after it.
        const auto body = [](bool withFlag) {
            std::vector<std::uint8_t> b{0x48, 0x89, 0xCE,   // mov rsi, rcx
                                        0x49, 0x89, 0xD7};  // mov r15, rdx
            if (withFlag)
                b.insert(b.end(), {0x44, 0x0F, 0xB6, 0xA6, 0xAC, 0, 0, 0,  // movzx r12d, byte [rsi+0xAC]
                                   0x41, 0xD0, 0xEC,                       // shr r12b, 1
                                   0x41, 0x80, 0xE4, 0x01});               // and r12b, 1
            b.insert(b.end(), {0x49, 0x8B, 0x07,                    // mov rax, [r15]
                               0x49, 0x8B, 0xCF,                    // mov rcx, r15
                               0xFF, 0x90, 0xE8, 0, 0, 0,           // call [rax+0xE8]
                               0xF3, 0x0F, 0x10, 0x20,              // movss xmm4, [rax]
                               0xF3, 0x44, 0x0F, 0x10, 0x60, 0x04,  // movss xmm12, [rax+4]
                               0x48, 0x83, 0x7E, 0x68, 0x00,        // cmp qword [rsi+0x68], 0
                               0xFF, 0x90, 0x88, 0x03, 0, 0,        // call [rax+0x388]
                               0x48, 0x8B, 0x46, 0x68,              // mov rax, [rsi+0x68]
                               0xC3});                              // ret
            return b;
        };
        Image img;
        BuildEngine(img, 0x788, 0x380);
        const std::uintptr_t render = img.Function(body(true));
        const cry::Result r = cry::Discover(img, img.module, img);
        CHECK(r.found.has_value() && r.found->body.has_value());
        if (r.found && r.found->body) {
            CHECK(r.found->body->render == render);
            CHECK(r.found->body->flags == 0xAC && r.found->body->flagMask == 2);
            CHECK(r.found->body->offset == 0x68);
            CHECK(r.found->body->worldTmSlot == 0xE8);
            const std::vector<std::uint8_t> b = body(true), get{0xFF, 0x90, 0x88, 0x03, 0, 0};
            const auto call = std::search(b.begin(), b.end(), get.begin(), get.end());
            CHECK(call != b.end() && r.found->body->viewCameraReturn == render + (call - b.begin()) + 6);
        } else if (r.found) {
            std::printf("  why: %s\n", r.found->bodyWhy.c_str());
        }
        Image bare;
        BuildEngine(bare, 0x788, 0x380);
        bare.Function(body(false));
        const cry::Result none = cry::Discover(bare, bare.module, bare);
        CHECK(none.found.has_value() && !none.found->body && none.found->bodyWhy.find("single bits") != std::string::npos);
        Image empty;
        BuildEngine(empty, 0x788, 0x380);
        const cry::Result absent = cry::Discover(empty, empty.module, empty);
        CHECK(absent.found.has_value() && !absent.found->body &&
              absent.found->bodyWhy.find("no GetViewCamera call") != std::string::npos);
        Image broken;
        BuildEngine(broken, 0x788, 0x380);
        std::vector<std::uint8_t> undecodable = body(true);
        undecodable.insert(undecodable.end(), {0xF3, 0x0F, 0xB8, 0xC1});  // popcnt eax, ecx
        broken.Function(undecodable);
        const cry::Result refused = cry::Discover(broken, broken.module, broken);
        CHECK(refused.found.has_value() && !refused.found->body &&
              refused.found->bodyWhy.find("does not decode") != std::string::npos);
    }
    {
        // A function handed the camera that does not decode, or code after a
        // GetViewCamera call that does not, could be UpdateFrustum or hide it.
        Image img;
        BuildEngine(img, 0x788, 0x380);
        const std::uintptr_t broken = img.Function({0xC3,                     // ret
                                                    0xF3, 0x0F, 0xB8, 0xC1});  // popcnt eax, ecx
        const std::uintptr_t site = img.Reserve(16);
        std::vector<std::uint8_t> s{0xFF, 0x90};  // call [rax+0x388]
        Append32(s, 0x388);
        s.insert(s.end(), {0x48, 0x8B, 0xC8});  // mov rcx, rax
        s.push_back(0xE8);                      // call broken
        Append32(s, Rel(site + 10, broken));
        s.push_back(0xC3);  // ret
        img.Put(site, s);
        const cry::Result r = cry::Discover(img, img.module, img);
        CHECK(!r.found && r.why.find("given GetViewCamera's camera does not decode") != std::string::npos);
        Image after;
        BuildEngine(after, 0x788, 0x380);
        std::vector<std::uint8_t> a{0xFF, 0x90};  // call [rax+0x388]
        Append32(a, 0x388);
        a.insert(a.end(), {0xF3, 0x0F, 0xB8, 0xC1});  // popcnt eax, ecx
        a.push_back(0xC3);                            // ret
        after.Function(a);
        const cry::Result stopped = cry::Discover(after, after.module, after);
        CHECK(!stopped.found && stopped.why.find("the code after a GetViewCamera call does not decode") != std::string::npos);
    }
}

// Kingdom Come's own pose maths, settled in game: the tracked basis is
// Rz(-yaw) * base * Rx(pitch) * Ry(-roll) with world yaw, base * Rz(-yaw) *
// Rx(pitch) * Ry(-roll) without, and the lean is base * (-x, -z, y)
// (kingdom-come-deliverance-headtracking src/view_injection.cpp:24-146).
struct M3 {
    double m[3][3]{};
};
M3 Mul(const M3& a, const M3& b) {
    M3 o;
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c)
            for (int k = 0; k < 3; ++k) o.m[r][c] += a.m[r][k] * b.m[k][c];
    return o;
}
M3 Rx(double deg) {
    const double s = std::sin(deg * 3.14159265358979323846 / 180), c = std::cos(deg * 3.14159265358979323846 / 180);
    return {{{1, 0, 0}, {0, c, -s}, {0, s, c}}};
}
M3 Ry(double deg) {
    const double s = std::sin(deg * 3.14159265358979323846 / 180), c = std::cos(deg * 3.14159265358979323846 / 180);
    return {{{c, 0, s}, {0, 1, 0}, {-s, 0, c}}};
}
M3 Rz(double deg) {
    const double s = std::sin(deg * 3.14159265358979323846 / 180), c = std::cos(deg * 3.14159265358979323846 / 180);
    return {{{c, -s, 0}, {s, c, 0}, {0, 0, 1}}};
}

// One instruction decoded from `bytes`, with int3 padding past them as the
// module's code copies carry.
std::optional<cry::Insn> DecodeOne(std::vector<std::uint8_t> bytes) {
    bytes.resize(bytes.size() + cry::kCodePad, 0xCC);
    cry::Insn insn;
    if (!cry::Decode(bytes.data(), 0x1000, insn)) return std::nullopt;
    return insn;
}

void CodeTests() {
    {
        const cry::Tally<int> t = cry::Count(std::map<int, int>{{7, 2}, {3, 5}, {9, 5}, {1, 4}});
        CHECK(t.best == 3 && t.most == 5 && t.next == 5);
        const cry::Tally<int> one = cry::Count(std::map<int, int>{{4, 1}});
        CHECK(one.best == 4 && one.most == 1 && one.next == 0);
        const cry::Tally<int> none = cry::Count(std::map<int, int>{});
        CHECK(none.best == 0 && none.most == 0 && none.next == 0);
    }
    const auto writes = [](std::vector<std::uint8_t> bytes) {
        const std::optional<cry::Insn> insn = DecodeOne(std::move(bytes));
        CHECK(insn.has_value());
        return insn ? cry::Writes(insn->h) : 0xFFFFFFFFu;
    };
    // mov sil, al: with a REX prefix, register 6 is sil, part of rsi only.
    CHECK(writes({0x40, 0x88, 0xC6}) == 1u << 6);
    // mov ah, al: without one, register 4 is ah, part of rax.
    CHECK(writes({0x88, 0xC4}) == ((1u << 4) | 1u));
    // cmpxchg16b [rsi] writes rdx:rax.
    CHECK(writes({0x48, 0x0F, 0xC7, 0x0E}) == ((1u << 2) | 1u));
    // rdrand eax and rdseed eax
    CHECK(writes({0x0F, 0xC7, 0xF0}) == 1u);
    CHECK(writes({0x0F, 0xC7, 0xF8}) == 1u);
    const auto bit = [](int r) { return std::uint32_t{1} << r; };
    CHECK(writes({0x31, 0xC0}) == bit(0));                       // xor eax, eax
    CHECK(writes({0x8A, 0x01}) == bit(0));                       // mov al, [rcx]
    CHECK(writes({0xB4, 0x01}) == (bit(0) | bit(4)));            // mov ah, 1
    CHECK(writes({0x40, 0xB4, 0x01}) == bit(4));                 // mov spl, 1
    CHECK(writes({0x48, 0x83, 0xF9, 0x05}) == 0);                // cmp rcx, 5
    CHECK(writes({0x48, 0x85, 0xC9}) == 0);                      // test rcx, rcx
    CHECK(writes({0x48, 0xF7, 0xE1}) == (bit(0) | bit(2)));      // mul rcx
    CHECK(writes({0x99}) == bit(2));                             // cdq
    CHECK(writes({0x0F, 0x95, 0xC1}) == bit(1));                 // setne cl
    CHECK(writes({0x48, 0x87, 0xCA}) == (bit(1) | bit(2)));      // xchg rdx, rcx
    CHECK(writes({0xF3, 0x48, 0xAB}) == (bit(7) | bit(1)));      // rep stosq
    CHECK(writes({0xF3, 0x0F, 0x10, 0x41, 0x08}) == 0);          // movss xmm0, [rcx+8]
    CHECK(writes({0x66, 0x0F, 0x7E, 0xC1}) == bit(1));           // movd ecx, xmm0
    CHECK(writes({0x49, 0x8D, 0x48, 0x10}) == bit(1));           // lea rcx, [r8+0x10]
    CHECK(writes({0x41, 0x5E}) == (bit(14) | bit(4)));           // pop r14
    // loop counts rcx down; jrcxz only reads it.
    CHECK(writes({0xE2, 0xFE}) == 1u << 1);
    CHECK(writes({0xE3, 0x02}) == 0);
    // pshufb xmm0, xmm1, vmovss xmm0, [rax], an EVEX vmovups, lahf, sahf, ud2,
    // tzcnt eax, ecx and lzcnt eax, ecx are forms hde64 does not decode.
    CHECK(!DecodeOne({0x66, 0x0F, 0x38, 0x00, 0xC1}));
    CHECK(!DecodeOne({0xC5, 0xFA, 0x10, 0x00}));
    CHECK(!DecodeOne({0x62, 0xF1, 0x7C, 0x48, 0x10, 0x00}));
    CHECK(!DecodeOne({0x9F}));
    CHECK(!DecodeOne({0x9E}));
    CHECK(!DecodeOne({0x0F, 0x0B}));
    CHECK(!DecodeOne({0xF3, 0x0F, 0xBC, 0xC1}));
    CHECK(!DecodeOne({0xF3, 0x0F, 0xBD, 0xC1}));
    // popcnt eax, ecx, which hde64 takes to have no ModRM, and psadbw and
    // maskmovdqu with a reg field of 0, which it takes to carry an immediate,
    // are refused; psadbw with a reg field of 2 is not, and has its own length.
    CHECK(!DecodeOne({0xF3, 0x0F, 0xB8, 0xC1}));
    CHECK(!DecodeOne({0x66, 0x0F, 0xF6, 0xC1}));
    CHECK(!DecodeOne({0x66, 0x0F, 0xF6, 0xC9}));
    CHECK(!DecodeOne({0x66, 0x0F, 0xF7, 0xC1}));
    const std::optional<cry::Insn> psadbw = DecodeOne({0x66, 0x0F, 0xF6, 0xD1});
    CHECK(psadbw && psadbw->h.len == 4);
    // mov eax, [ecx+0x100] and lea rax, [eip+0], whose length hde64 gets wrong
    // under the address size prefix; add rcx, 0x100 with an operand size
    // prefix REX.W overrides, which it gives a 16-bit immediate; and call and
    // jmp with an operand size prefix, which the processor ignores and hde64
    // gives a 16-bit displacement, are refused. add cx, 0x100 and movq rax,
    // xmm0 are not.
    CHECK(!DecodeOne({0x67, 0x8B, 0x81, 0x00, 0x01, 0x00, 0x00}));
    CHECK(!DecodeOne({0x67, 0x48, 0x8D, 0x05, 0x00, 0x00, 0x00, 0x00}));
    CHECK(!DecodeOne({0x66, 0x48, 0x81, 0xC1, 0x00, 0x01, 0x00, 0x00}));
    CHECK(!DecodeOne({0x66, 0xE8, 0x00, 0x00, 0x00, 0x00}));
    CHECK(!DecodeOne({0x66, 0xE9, 0x00, 0x00, 0x00, 0x00}));
    CHECK(!DecodeOne({0x66, 0x0F, 0x84, 0x00, 0x00, 0x00, 0x00}));
    const std::optional<cry::Insn> addCx = DecodeOne({0x66, 0x81, 0xC1, 0x00, 0x01});
    CHECK(addCx && addCx->h.len == 5);
    const std::optional<cry::Insn> movq = DecodeOne({0x66, 0x48, 0x0F, 0x7E, 0xC0});
    CHECK(movq && movq->h.len == 5);

    const auto width = [](std::vector<std::uint8_t> bytes) {
        const std::optional<cry::Insn> insn = DecodeOne(std::move(bytes));
        return insn ? cry::StoreWidth(insn->h) : std::nullopt;
    };
    CHECK(width({0xF3, 0x0F, 0x11, 0x44, 0x24, 0x48}) == 4);
    CHECK(width({0xF2, 0x0F, 0x11, 0x44, 0x24, 0x48}) == 8);
    CHECK(width({0x0F, 0x29, 0x44, 0x24, 0x40}) == 16);
    CHECK(width({0x66, 0x89, 0x44, 0x24, 0x40}) == 2);
    CHECK(width({0x48, 0x89, 0x44, 0x24, 0x40}) == 8);
    CHECK(width({0x88, 0x44, 0x24, 0x40}) == 1);
    CHECK(!width({0x48, 0x8B, 0x44, 0x24, 0x40}));

    const auto jump = [](std::vector<std::uint8_t> bytes) {
        const std::optional<cry::Insn> insn = DecodeOne(std::move(bytes));
        return insn ? cry::JumpTarget(*insn) : std::nullopt;
    };
    CHECK(jump({0x74, 0x06}) == 0x1008u);
    CHECK(jump({0xEB, 0xFE}) == 0x1000u);
    CHECK(jump({0x0F, 0x85, 0x10, 0x00, 0x00, 0x00}) == 0x1016u);
    CHECK(jump({0xE9, 0x00, 0x01, 0x00, 0x00}) == 0x1105u);
    CHECK(jump({0xE2, 0xFE}) == 0x1000u);
    CHECK(jump({0xE3, 0x02}) == 0x1004u);
    CHECK(!jump({0xE8, 0x00, 0x01, 0x00, 0x00}));
}

void ToFloats(const M3& r, const double t[3], float out[12]) {
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) out[i * 4 + j] = static_cast<float>(r.m[i][j]);
        out[i * 4 + 3] = static_cast<float>(t[i]);
    }
}

bool BasisNear(const float a[12], const M3& b, double tolerance = 1e-5) {
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            if (!Near(a[i * 4 + j], b.m[i][j], tolerance)) return false;
    return true;
}

void FrameTests() {
    std::printf("frame\n");
    {
        const M3 identity = Rz(0);
        const double t[3] = {1.0, 2.0, 3.0};
        float m[12];
        ToFloats(identity, t, m);
        Vec3 loc;
        Rot rot;
        cry::frame::FromMatrix(m, loc, rot);
        CHECK(Near(loc.x, 200) && Near(loc.y, 100) && Near(loc.z, 300));
        CHECK(Near(rot.pitch, 0) && Near(rot.yaw, 0) && Near(rot.roll, 0));
        float back[12];
        cry::frame::ToMatrix(loc, rot, back);
        for (int i = 0; i < 12; ++i) CHECK(Near(back[i], m[i], 1e-6));
    }
    // A camera turned left 30 and pitched down 20: Cry's yaw is
    // counter-clockwise about +Z, the shared frame's yaw is to the right.
    {
        const M3 base = Mul(Rz(30), Rx(-20));
        const double t[3] = {0, 0, 0};
        float m[12];
        ToFloats(base, t, m);
        Vec3 loc;
        Rot rot;
        cry::frame::FromMatrix(m, loc, rot);
        CHECK(Near(rot.yaw, -30, 1e-4) && Near(rot.pitch, -20, 1e-4) && Near(rot.roll, 0, 1e-4));
    }
    // The shared maths, through the frame, turns and leans the camera as
    // Kingdom Come's mod does, with yaw, pitch and roll all at once.
    pose::HeadPose head;
    head.yaw = 25, head.pitch = 12, head.roll = 7, head.x = 0.1f, head.y = 0.05f, head.z = -0.2f;
    for (const bool world : {true, false}) {
        const M3 base = Mul(Rz(40), Rx(15));
        const double t[3] = {10, 20, 30};
        float clean[12];
        ToFloats(base, t, clean);
        Vec3 loc;
        Rot rot;
        cry::frame::FromMatrix(clean, loc, rot);
        const Rot turned = pose::ApplyRotation(rot, head, world);
        const Vec3 lean = pose::PositionOffset(rot, head, false);
        float out[12];
        cry::frame::ToMatrix({loc.x + lean.x, loc.y + lean.y, loc.z + lean.z}, turned, out);
        const M3 expected = world ? Mul(Mul(Rz(-head.yaw), base), Mul(Rx(head.pitch), Ry(-head.roll)))
                                  : Mul(base, Mul(Mul(Rz(-head.yaw), Rx(head.pitch)), Ry(-head.roll)));
        CHECK(BasisNear(out, expected));
        const double local[3] = {-head.x, -head.z, head.y};
        for (int i = 0; i < 3; ++i) {
            const double want = t[i] + base.m[i][0] * local[0] + base.m[i][1] * local[1] + base.m[i][2] * local[2];
            CHECK(Near(out[i * 4 + 3], want, 1e-4));
        }
    }
}

// A gate on a value discovery did not find reads it as unreadable: marked
// pass it lets the pose through, and any other holds the pose off.
void StateTests() {
    std::printf("state\n");
    using cry::profile::Gate;
    cry::profile::Profile p;
    Gate passes;
    passes.path = "paused";
    passes.reason = "the game is paused";
    passes.unreadable = Gate::Unreadable::Pass;
    Gate holds;
    holds.path = "dead";
    holds.reason = "the player is dead";
    p.gates = {passes, holds};
    crystate::Install(0, cameraunlock::memory::ModuleMap{}, p, {}, {{"paused", "the framework was not found"}, {"dead", "no flow node asks"}}, 0,
                      std::nullopt);
    CHECK(crystate::HeldBy() == "the player is dead (discovery did not find dead: no flow node asks)");
}

void ProfileTests() {
    std::printf("profile\n");
    {
        using cry::profile::Gate;
        Gate g;
        g.path = "paused";
        g.unless = {"a", "b"};
        g.unlessAny = {"c"};
        CHECK((cry::profile::Reads(g) == std::vector<std::string>{"paused", "a", "b", "c"}));
        g.value = 2;
        const auto holds = [&](Gate::Kind kind, double v) {
            g.kind = kind;
            return cry::profile::HoldsAt(g, v);
        };
        CHECK(holds(Gate::Kind::WhileTrue, 0.5) && !holds(Gate::Kind::WhileTrue, 0));
        CHECK(holds(Gate::Kind::WhileFalse, 0) && !holds(Gate::Kind::WhileFalse, 1));
        CHECK(holds(Gate::Kind::WhileEquals, 2) && !holds(Gate::Kind::WhileEquals, 3));
        CHECK(holds(Gate::Kind::UnlessEquals, 3) && !holds(Gate::Kind::UnlessEquals, 2));
        CHECK(holds(Gate::Kind::WhileAbove, 2.5) && !holds(Gate::Kind::WhileAbove, 2));
        CHECK(holds(Gate::Kind::WhileBelow, 1.5) && !holds(Gate::Kind::WhileBelow, 2));
        CHECK(!holds(Gate::Kind::Class, 1) && !holds(Gate::Kind::ViewNear, 1));
    }
    {
        const cry::profile::Profile p = cry::profile::Parse(
            "schema = 1\n[game]\nname = \"Prey\"\nexe = \"Prey.exe\"\nengine = \"cryengine\"\n[gates]\ncursor = false\n"
            "[zoom]\nenabled = false\n[position]\nbasis = \"view\"\n",
            "prey.toml");
        CHECK(p.name == "Prey");
        CHECK(p.exes.size() == 1 && p.exes[0] == "Prey.exe");
        CHECK(!p.cursorGate);
        CHECK(!p.zoom.enabled);
        CHECK(!p.position.horizon);
    }
    CHECK(cry::profile::Parse("schema = 1\n", "empty.toml").cursorGate);
    {
        const cry::profile::Profile p = cry::profile::Parse(
            "schema = 1\n[view]\npass_info = true\n[magnetism]\nwidth = \"a_Width\"\nheight = \"a_Height\"\n", "view.toml");
        CHECK(p.passInfo && p.magnetism && p.magnetism->width == "a_Width" && p.magnetism->height == "a_Height");
        const cry::profile::Profile none = cry::profile::Parse("schema = 1\n", "empty.toml");
        CHECK(!none.passInfo && !none.magnetism && !none.occlusionPrep);
        CHECK(cry::profile::Parse("schema = 1\n[view]\nocclusion_prep = true\n", "view.toml").occlusionPrep);
    }
    {
        const cry::profile::Profile p = cry::profile::Parse("schema = 1\n[body]\nnear_m = 0.9\nfar_m = 1.1\n", "body.toml");
        CHECK(p.body && Near(p.body->nearM, 0.9) && Near(p.body->farM, 1.1));
        CHECK(!cry::profile::Parse("schema = 1\n", "empty.toml").body);
    }
    // Each refusal names its own reason, so a missing schema cannot pass for one.
    const auto refuses = [](const char* text, const char* why) {
        try {
            cry::profile::Parse(text, "bad.toml");
        } catch (const std::exception& e) {
            if (std::string(e.what()).find(why) != std::string::npos) return true;
            std::printf("  threw something else: %s\n", e.what());
        }
        return false;
    };
    CHECK(refuses("schema = 1\n[game]\nengine = \"unreal\"\n", "this is the cryengine backend"));
    CHECK(refuses("schema = 1\n[body]\nnear_m = 0.9\n", "[body] needs near_m and far_m"));
    CHECK(refuses("schema = 1\n[body]\nnear_m = 1.1\nfar_m = 0.9\n", "far_m above near_m"));
    CHECK(refuses("schema = 1\n[gates]\npaused = true\n", "paused"));
    CHECK(refuses("schema = 1\n[[gate]]\nkind = \"while_true\"\npath = \"pawn.bIsDead\"\n", "is not a value name"));
    CHECK(refuses("schema = 1\n[[gate]]\nkind = \"while_true\"\npath = \"cloaked\"\n",
                  "neither the engine gives it nor a [values] recipe finds it"));
    CHECK(refuses("schema = 1\n[[gate]]\nkind = \"class\"\npath = \"pawn\"\nforbid = [\"x\"]\n", "CryEngine gates read values"));
    CHECK(refuses("schema = 1\n[[follow]]\ncomponent = \"lamp\"\n", "[light] component and brightness"));
    // [values] recipe = "lua", CryEngine 1's.
    {
        const cry::profile::Profile p =
            cry::profile::Parse("schema = 1\n[values.zoomed]\nrecipe = \"lua\"\nexpression = \"ZoomView and ZoomView.active == 1\"\n", "fc.toml");
        CHECK(p.recipes.count("zoomed") && p.recipes.at("zoomed").lua == "ZoomView and ZoomView.active == 1" &&
              p.recipes.at("zoomed").expansion.empty());
    }
    CHECK(refuses("schema = 1\n[values.z]\nrecipe = \"lua\"\n", "needs expression"));
    CHECK(refuses("schema = 1\n[values.z]\nrecipe = \"lua\"\nexpression = \"  \"\n", "needs expression"));
    CHECK(refuses("schema = 1\n[values.z]\nrecipe = \"lua\"\nexpression = \"a -- b\"\n", "Lua comment"));
    CHECK(refuses("schema = 1\n[values.z]\nrecipe = \"lua\"\nexpression = \"[[a]]\"\n", "long bracket"));
    CHECK(refuses("schema = 1\n[values.z]\nrecipe = \"lua\"\nexpression = \"a\tb\"\n", "printable ASCII"));
    CHECK(refuses("schema = 1\n[values.z]\nrecipe = \"lua\"\nexpression = \"a\"\nstate = \"S\"\n", "no expansion or state"));
    CHECK(refuses("schema = 1\n[values.z]\nrecipe = \"expansion_state\"\nexpansion = \"A\"\nstate = \"B\"\nexpression = \"a\"\n",
                  "has no expression"));
    CHECK(refuses("schema = 1\n[values._frame]\nrecipe = \"lua\"\nexpression = \"1\"\n", "starts with _"));
    {
        const char* kcd2 =
            "schema = 1\n[[gate]]\nkind = \"while_true\"\npath = \"paused\"\nreason = \"paused\"\n"
            "[ads]\naiming = [\"aiming\", \"reloading\"]\n"
            "[values.aiming]\nrecipe = \"expansion_state\"\nexpansion = \"wh::entitymodule::C_ActorShootingExpansion\"\n"
            "state = \"wh::entitymodule::C_ActorActionShootingAiming\"\n"
            "[values.reloading]\nrecipe = \"expansion_state\"\nexpansion = \"C_ActorShootingExpansion\"\n"
            "state = \"C_ActorActionShootingReloading\"\n";
        const cry::profile::Profile p = cry::profile::Parse(kcd2, "kcd2.toml");
        CHECK(p.gates.size() == 1 && p.gates[0].path == "paused");
        CHECK(p.ads && p.ads->aiming.size() == 2);
        CHECK(p.recipes.size() == 2);
        if (p.recipes.count("aiming") && p.recipes.count("reloading")) {
            CHECK(p.recipes.at("aiming").expansion == "C_ActorShootingExpansion@entitymodule@wh");
            CHECK(p.recipes.at("aiming").state == "C_ActorActionShootingAiming@entitymodule@wh");
            CHECK(p.recipes.at("reloading").expansion == "C_ActorShootingExpansion");
        }
        std::string unfound = kcd2;
        unfound.replace(unfound.find("[values.reloading]"), 18, "[values.reloadin2]");
        CHECK(refuses(unfound.c_str(), "value 'reloading' is read"));
        std::string kind = kcd2;
        kind.replace(kind.find("\"expansion_state\""), 17, "\"expansion_stat\"");
        CHECK(refuses(kind.c_str(), "needs recipe = \"expansion_state\""));
        std::string name = kcd2;
        name.replace(name.find("wh::entitymodule::C_ActorShootingExpansion"), 4, "wh:::");
        CHECK(refuses(name.c_str(), "must be a C++ class name"));
        std::string key = kcd2;
        key.replace(key.find("state = \"wh"), 5, "stat ");
        CHECK(refuses(key.c_str(), "has no key 'stat'"));
    }
    CHECK(refuses("schema = 1\n[values.paused]\nrecipe = \"expansion_state\"\nexpansion = \"a\"\nstate = \"b\"\n",
                  "names a value the engine gives"));
    {
        const cry::profile::Profile p = cry::profile::Parse(
            "schema = 1\n[hud_cursor]\nelements = [\"CursorCross\", \"CombatCursorCross\"]\nmodes = [1, 2]\ndots = [\"CursorCross\"]\n", "kcd.toml");
        CHECK((p.hudCursor && p.hudCursor->elements == std::vector<std::string>{"CursorCross", "CombatCursorCross"} &&
               p.hudCursor->modes == std::vector<std::uint32_t>{1, 2} && p.hudCursor->dots == std::vector<std::string>{"CursorCross"}));
        CHECK(!cry::profile::Parse("schema = 1\n", "empty.toml").hudCursor);
    }
    CHECK(refuses("schema = 1\n[hud_cursor]\nelements = []\nmodes = [1]\n", "[hud_cursor] needs elements"));
    CHECK(refuses("schema = 1\n[hud_cursor]\nelements = [\"\"]\nmodes = [1]\n", "and one is empty"));
    CHECK(refuses("schema = 1\n[hud_cursor]\nelements = [\"CursorCross\"]\nmodes = [1]\ndots = [\"Dot\"]\n", "[hud_cursor] dots names Dot"));
    CHECK(refuses("schema = 1\n[hud_cursor]\nelements = [\"CursorCross\"]\n", "[hud_cursor] needs modes"));
    CHECK(refuses("schema = 1\n[hud_cursor]\nelements = [\"CursorCross\"]\nmodes = []\n", "[hud_cursor] needs modes"));
    {
        const cry::profile::Profile p = cry::profile::Parse(
            "schema = 1\n[hud_projection]\nclasses = [\"wh::guimodule::C_UIHudBubbles\"]\n", "kcd2.toml");
        CHECK((p.hudProjection && p.hudProjection->classes == std::vector<std::string>{"C_UIHudBubbles@guimodule@wh"}));
        CHECK(!cry::profile::Parse("schema = 1\n", "empty.toml").hudProjection);
    }
    CHECK(refuses("schema = 1\n[hud_projection]\nclasses = []\n", "[hud_projection] needs classes"));
    CHECK(refuses("schema = 1\n[hud_projection]\n", "[hud_projection] needs classes"));
    CHECK(refuses("schema = 1\n[hud_projection]\nclasses = [\"C_UIHudBubbles\"]\nwhat = 1\n", "has no key 'what'"));
    {
        const cry::profile::Profile p = cry::profile::Parse("schema = 1\n[collision]\nradius_cm = 12\n", "x.toml");
        CHECK(p.collision.enabled && p.collision.radiusCm == 12.0);
        CHECK(!cry::profile::Parse("schema = 1\n[collision]\nenabled = false\n", "x.toml").collision.enabled);
        CHECK(cry::profile::Parse("schema = 1\n", "x.toml").collision.enabled);
    }
    CHECK(refuses("schema = 1\n[collision]\nradius_cm = 0\n", "radius_cm must be above 0"));
    CHECK(refuses("schema = 1\n[collision]\nradius = 10\n", "radius"));
    CHECK(refuses("[zoom]\nenabled = true\n", "schema must be 1"));

    {
        const cry::profile::Profile p = cry::profile::Parse(
            "schema = 1\n[light]\nmultiplier = 2\ncomponent = \"ArkLight\"\nbrightness = \"_fBrightness\"\n", "prey.toml");
        CHECK(p.lightMultiplier == 2.0);
        CHECK(p.headLight && p.headLight->component == "ArkLight" && p.headLight->brightness == "_fBrightness");
        CHECK(!cry::profile::Parse("schema = 1\n[light]\nmultiplier = 2\n", "x.toml").headLight);
    }
    CHECK(refuses("schema = 1\n[light]\ncomponent = \"ArkLight\"\n", "[light] needs component and brightness together"));
    CHECK(refuses("schema = 1\n[light]\nbrightness = \"b\"\n", "[light] needs component and brightness together"));
    CHECK(refuses("schema = 1\n[light]\ncomponent = \"\"\nbrightness = \"b\"\n",
                  "[light] needs component and brightness together"));
    CHECK(refuses("schema = 1\n[light]\ncomponent = \"c\"\nbrightnes = \"b\"\n", "brightnes"));
    CHECK(refuses("schema = 1\n[light]\nmultiplier = 6\n", "multiplier must be 0 to 5"));
    {
        const cry::profile::Profile p = cry::profile::Parse("schema = 1\n[head]\ndistance_m = 3\n", "kcd.toml");
        CHECK(p.headLook && p.headDistanceM == 3.0f);
    }
    CHECK(!cry::profile::Parse("schema = 1\n[head]\nlook = false\n", "x.toml").headLook);
    {
        // An engine value needs no recipe.
        const cry::profile::Profile p = cry::profile::Parse(
            "schema = 1\n[[gate]]\nkind = \"while_true\"\npath = \"multiplayer\"\nreason = \"online\"\n"
            "[[gate]]\nkind = \"while_true\"\npath = \"paused\"\nreason = \"paused\"\n",
            "x.toml");
        CHECK(p.gates.size() == 2 && p.gates[0].path == "multiplayer" && p.recipes.empty());
    }
    {
        const cry::profile::Profile p = cry::profile::Parse(
            "schema = 1\n[[cvar]]\nname = \"e_CoverageBuffer\"\nvalue = 0\n"
            "[[cvar]]\nname = \"r_DrawNearFoV\"\nfollow = \"cl_fov\"\nfov = true\n"
            "[[cvar]]\nname = \"cl_fov\"\nvalue = 80\nonce = true\n",
            "x.toml");
        CHECK(p.cvars.size() == 3);
        if (p.cvars.size() == 3) {
            CHECK(p.cvars[0].name == "e_CoverageBuffer" && p.cvars[0].value == 0.0 && p.cvars[0].follow.empty() && !p.cvars[0].once);
            CHECK(p.cvars[1].follow == "cl_fov" && !p.cvars[1].value && p.cvars[1].fov && !p.cvars[0].fov &&
                  !p.cvars[2].fov);
            CHECK(p.cvars[2].once && p.cvars[2].value == 80.0);
        }
    }
    CHECK(cry::profile::Parse("schema = 1\n", "x.toml").stereoOff.empty());
    CHECK(cry::profile::Parse("schema = 1\n[stereo]\noff = \"why\"\n", "x.toml").stereoOff == "why");
    CHECK(refuses("schema = 1\n[stereo]\noff = \" \"\n", "[stereo] off must say why"));
    CHECK(refuses("schema = 1\n[stereo]\n", "[stereo] off must say why"));
    CHECK(refuses("schema = 1\n[[cvar]]\nname = \"x\"\n", "needs one of value and follow"));
    CHECK(refuses("schema = 1\n[[cvar]]\nname = \"x\"\nvalue = 1\nfollow = \"y\"\n", "needs one of value and follow"));
    CHECK(refuses("schema = 1\n[[cvar]]\nname = \"x y\"\nvalue = 1\n", "needs a name"));
    CHECK(refuses("schema = 1\n[[cvar]]\nname = \"x\"\nfollow = \"y\"\nonce = true\n", "once sets a value"));
    CHECK(refuses("schema = 1\n[[cvar]]\nname = \"x\"\nvalue = 1\nfov = true\n", "fov draws a followed FOV"));
    CHECK(refuses("schema = 1\n[[cvar]]\nname = \"x\"\nvalue = 1\n[[cvar]]\nname = \"X\"\nvalue = 2\n", "two [[cvar]] tables hold"));
    CHECK(refuses("schema = 1\n[[cvar]]\nname = \"x\"\nvalu = 1\nvalue = 1\n", "valu"));
    CHECK(refuses("schema = 1\n[[cvar]]\nname = \"x\"\nvalue = 1\neyes = \"3d\"\n", "eyes is"));
    CHECK(refuses("schema = 1\n[[cvar]]\nname = \"x\"\nvalue = 1\neyes = \"vr\"\nonce = true\n", "eyes holds it"));
    {
        using cry::profile::Eyes;
        const auto p = cry::profile::Parse("schema = 1\n[[cvar]]\nname = \"a\"\nvalue = 0\n[[cvar]]\nname = \"b\"\nvalue = 0\neyes = \"both\"\n"
                                           "[[cvar]]\nname = \"c\"\nvalue = 0\neyes = \"vr\"\n[[cvar]]\nname = \"d\"\nfollow = \"e\"\nfov = true\n",
                                           "x.toml");
        const auto holds = [&](bool tracking, double scale, Eyes eyes) {
            std::string names;
            for (const auto& h : p.cvars) if (cry::profile::Holds(h, tracking, scale, eyes)) names += h.name;
            return names;
        };
        CHECK(holds(true, 1, Eyes::Flat) == "ad" && holds(false, 1, Eyes::Flat).empty() && holds(false, 1.5, Eyes::Flat) == "d");
        CHECK(holds(false, 1, Eyes::Stereo) == "b" && holds(false, 1, Eyes::Vr) == "bc" && holds(true, 1, Eyes::Vr) == "abcd");
        // What a hold gives back: what it found, or for the eyes what the player set since.
        CHECK(cry::profile::Saved(p.cvars[0], false, 0, 0, 2) == 2 && cry::profile::Saved(p.cvars[1], false, 0, 0, 2) == 2);
        CHECK(cry::profile::Saved(p.cvars[1], true, 2, 0, 0) == 2 && cry::profile::Saved(p.cvars[1], true, 2, 0, 1) == 1);
        CHECK(cry::profile::Saved(p.cvars[0], true, 2, 0, 1) == 2);
    }
    CHECK(refuses("schema = 1\n[magnetism]\nwidth = \"w\"\nheight = \"h\"\n[view]\ntracked = { name = \"n\", callers = 2 }\n",
                  "which a tracked call works out"));
    CHECK(refuses("schema = 1\n[magnetism]\nwidth = \"w\"\n", "[magnetism] needs width and height"));
    CHECK(refuses("schema = 1\n[magnetism]\nwidth = \"w\"\nheight = \"a b\"\n", "[magnetism] needs width and height"));
    CHECK(refuses("schema = 1\n[magnetism]\nwidth = \"w\"\nheight = \"W\"\n", "two of them"));
    {
        const cry::profile::Profile p = cry::profile::Parse(
            "schema = 1\n[view]\ntracked = { name = \"markerUpdateArray\", callers = 2 }\n"
            "[flash_reticle]\nfunction = \"reticlePosition\"\ny_variable = \"g_reticleYPercentage\"\nstage = [16, 9]\nscale = \"no_border\"\n",
            "prey.toml");
        CHECK(p.tracked && p.tracked->name == "markerUpdateArray" && p.tracked->callers == 2);
        CHECK(p.flashReticle && p.flashReticle->function == "reticlePosition" &&
              p.flashReticle->yVariable == "g_reticleYPercentage" && p.flashReticle->stage.width == 16 &&
              p.flashReticle->stage.height == 9 &&
              p.flashReticle->stage.mode == ::cameraunlock::rendering::HudScaleMode::NoBorder);
        CHECK(!p.passInfo);
        CHECK(cry::profile::Parse("schema = 1\n[view]\ntracked = { name = \"n\", callers = 0 }\n", "x.toml").tracked);
    }
    CHECK(refuses("schema = 1\n[view]\npass_info = true\ntracked = { name = \"n\", callers = 2 }\n",
                  "leaves the view camera as the game set it"));
    CHECK(refuses("schema = 1\n[view]\nocclusion_prep = true\npass_info = true\n",
                  "occlusion_prep and pass_info each hand a culling prep the head's camera"));
    {
        // The tracked call and the coverage buffer prep share the frame's pose,
        // whichever of them works it out first.
        const cry::profile::Profile p = cry::profile::Parse(
            "schema = 1\n[view]\nocclusion_prep = true\ntracked = { name = \"markerUpdateArray\", callers = 2 }\n",
            "prey.toml");
        CHECK(p.occlusionPrep && p.tracked && p.tracked->name == "markerUpdateArray" && p.tracked->callers == 2);
        CHECK(!p.passInfo && !p.magnetism);
    }
    CHECK(refuses("schema = 1\n[view]\nocclusion_prep = true\n[magnetism]\nwidth = \"a_Width\"\nheight = \"a_Height\"\n",
                  "which the coverage buffer prep works out before it is drawn"));
    CHECK(refuses("schema = 1\n[view]\nocclusion_prep = 1\n", "occlusion_prep"));
    CHECK(refuses("schema = 1\n[view]\ntracked = { name = \"n\" }\n", "[view] tracked needs name"));
    CHECK(refuses("schema = 1\n[view]\ntracked = { name = \"\", callers = 1 }\n", "[view] tracked needs name"));
    CHECK(refuses("schema = 1\n[view]\ntracked = { name = \"n\", callers = -1 }\n", "[view] tracked needs name"));
    CHECK(refuses("schema = 1\n[view]\ntracked = { name = \"n\", callers = 1, caller = 2 }\n", "caller"));
    CHECK(refuses("schema = 1\n[flash_reticle]\ny_variable = \"g_y\"\n", "[flash_reticle] needs function"));
    CHECK(refuses("schema = 1\n[flash_reticle]\nfunction = \"f\"\n", "[flash_reticle] needs function"));
    CHECK(refuses("schema = 1\n[flash_reticle]\nfunction = \"f\"\ny_variable = \"a b\"\n", "[flash_reticle] needs function"));
    CHECK(refuses("schema = 1\n[flash_reticle]\nfunction = \"f\"\ny_variable = \"g_y\"\nscale = \"no_border\"\n",
                  "[flash_reticle] needs stage"));
    CHECK(refuses("schema = 1\n[flash_reticle]\nfunction = \"f\"\ny_variable = \"g_y\"\nstage = [16, 0]\nscale = \"no_border\"\n",
                  "[flash_reticle] needs stage"));
    CHECK(refuses("schema = 1\n[flash_reticle]\nfunction = \"f\"\ny_variable = \"g_y\"\nstage = [inf, 9]\nscale = \"no_border\"\n",
                  "[flash_reticle] needs stage"));
    CHECK(refuses("schema = 1\n[flash_reticle]\nfunction = \"f\"\ny_variable = \"g_y\"\nstage = [16, 9]\n",
                  "[flash_reticle] needs scale"));
    CHECK(refuses("schema = 1\n[flash_reticle]\nfunction = \"f\"\ny_variable = \"g_y\"\nstage = [16, 9]\nscale = \"cover\"\n",
                  "[flash_reticle] needs scale"));
    CHECK(refuses("schema = 1\n[[build]]\nname = \"x\"\ntime_date_stamp = 1\nsize_of_image = 2\n", "has no key 'build'"));
}

// A Cry camera turned `yaw` degrees right of straight down +Y.
void Yawed(double yaw, float m[12]) {
    const float s = static_cast<float>(std::sin(yaw * 3.14159265358979323846 / 180));
    const float c = static_cast<float>(std::cos(yaw * 3.14159265358979323846 / 180));
    const float rows[12] = {c, s, 0, 0, -s, c, 0, 0, 0, 0, 1, 0};
    std::memcpy(m, rows, sizeof(rows));
}

// Memory that holds only the qwords and bytes a test puts in it.
class Sparse final : public cameraunlock::memory::Memory {
public:
    void Put(std::uintptr_t at, std::uint64_t v) {
        for (int i = 0; i < 8; ++i) PutByte(at + i, static_cast<std::uint8_t>(v >> (8 * i)));
    }
    void PutByte(std::uintptr_t at, std::uint8_t v) {
        bytes_[at] = v;
        set_.insert(at);
    }
    bool Read(std::uintptr_t addr, void* out, std::size_t size) const override {
        for (std::size_t i = 0; i < size; ++i) {
            const auto it = set_.find(addr + i);
            if (it == set_.end()) return false;
            static_cast<std::uint8_t*>(out)[i] = bytes_.at(addr + i);
        }
        return true;
    }

private:
    std::map<std::uintptr_t, std::uint8_t> bytes_;
    std::set<std::uintptr_t> set_;
};

// Objects for a value chain whose calls run: each vtable entry is a function
// of this test, called as a game's would be.
namespace chainfakes {
struct Obj {
    const std::uintptr_t* vtable;
    std::uintptr_t result;
};
std::uintptr_t g_system = 0;
std::uintptr_t ResultOf(std::uintptr_t self) { return reinterpret_cast<const Obj*>(self)->result; }
std::uintptr_t SystemOf(std::uintptr_t) { return g_system; }
// The item of id 7 only, whatever the high half of the argument holds.
std::uintptr_t ItemOf(std::uintptr_t self, std::int64_t id) {
    return static_cast<std::uint32_t>(id) == 7 ? reinterpret_cast<const Obj*>(self)->result : 0;
}
}  // namespace chainfakes

void ValueTests() {
    std::printf("value\n");
    using Step = cry::value::Step;
    CHECK(cry::value::Text({0x5497F70,
                            {{Step::Kind::VCall, 0x200, std::nullopt},
                             {Step::Kind::Read, 0x280, std::nullopt},
                             {Step::Kind::VCall, 0x70, 4},
                             {Step::Kind::Call, 0x14DBD20, std::nullopt}}}) ==
          "root 0x5497F70, vcall 0x200, read 0x280, vcall 0x70 4, call 0x14DBD20");

    const std::uintptr_t base = 0x140000000;
    Sparse mem;
    mem.Put(base + 0x1000, 0x20000000);  // the global
    mem.Put(0x20000000 + 0x8, 0x30000000);
    cameraunlock::memory::ModuleMap module;
    // A chain of reads alone is truthy while its pointer is set, and leads to that object.
    const cry::value::Chain ptr{0x1000, {{Step::Kind::Read, 0x8, std::nullopt}}};
    CHECK(cry::value::Read(mem, base, module, ptr) == 1.0);
    CHECK(cry::value::Object(mem, base, module, ptr) == 0x30000000);
    // A link that is null does not read.
    const cry::value::Chain deeper{0x1000, {{Step::Kind::Read, 0x8, std::nullopt}, {Step::Kind::Read, 0x10, std::nullopt}}};
    mem.Put(0x20000000 + 0x8, 0);
    CHECK(!cry::value::Read(mem, base, module, deeper));
    CHECK(cry::value::Read(mem, base, module, ptr) == 0.0);
    CHECK(cry::value::Object(mem, base, module, ptr) == 0);
    // A function outside the module's code is not called.
    mem.Put(0x20000000 + 0x8, 0x30000000);
    const cry::value::Chain call{0x1000, {{Step::Kind::Call, 0x5000, std::nullopt}}};
    CHECK(!cry::value::Read(mem, base, module, call));

    // A chain that goes back to an earlier link for a call's object and its
    // argument, and reads the last result as an int: the framework's actor's
    // item id, the framework's item system, the item of that id, its health.
    {
        using namespace chainfakes;
        const std::uintptr_t resultOf = reinterpret_cast<std::uintptr_t>(&ResultOf),
                             systemOf = reinterpret_cast<std::uintptr_t>(&SystemOf),
                             itemOf = reinterpret_cast<std::uintptr_t>(&ItemOf);
        static std::uintptr_t plain[1], lookup[1], framework[2];
        plain[0] = resultOf;
        lookup[0] = itemOf;
        framework[0] = resultOf;
        framework[1] = systemOf;
        static Obj item{plain, 0x12345678FFFFFFF6ull};  // -10 in the low half
        static Obj system{lookup, reinterpret_cast<std::uintptr_t>(&item)};
        static Obj actor{plain, 0xDEAD000000000007ull};  // id 7, the high half not cleared
        static Obj fw{framework, reinterpret_cast<std::uintptr_t>(&actor)};
        static std::uintptr_t global = reinterpret_cast<std::uintptr_t>(&fw);
        g_system = reinterpret_cast<std::uintptr_t>(&system);
        // The functions spread over two modules, as the framework's and the game's are.
        std::vector<cameraunlock::memory::ModuleMap> code(2);
        code[0].code.push_back({resultOf, resultOf + 1});
        for (const std::uintptr_t fn : {systemOf, itemOf}) code[1].code.push_back({fn, fn + 1});
        Step id{Step::Kind::VCall, 0, std::nullopt}, sys{Step::Kind::VCall, 8, std::nullopt},
            itemStep{Step::Kind::VCall, 0, std::nullopt}, health{Step::Kind::VCall, 0, std::nullopt};
        sys.on = std::uint8_t{0};
        itemStep.argOf = std::uint8_t{2};
        health.int32 = true;
        cry::value::Chain chain{0, {{Step::Kind::VCall, 0, std::nullopt}, id, sys, itemStep, health}};
        CHECK(cry::value::Text(chain) == "root 0x0, vcall 0x0, vcall 0x0, vcall 0x8 on #0, vcall 0x0 with #2, vcall 0x0 (int)");
        const cameraunlock::memory::ProcessMemory live;
        const std::uintptr_t at = reinterpret_cast<std::uintptr_t>(&global);
        CHECK(cry::value::Read(live, at, code, chain) == -10.0);
        chain.steps.back().int32 = false;
        CHECK(cry::value::Read(live, at, code, chain) == 246.0);
        // A function in none of the modules is not called.
        CHECK(!cry::value::Read(live, at, std::vector<cameraunlock::memory::ModuleMap>(1), chain));
        CHECK(!cry::value::Read(live, at, std::vector<cameraunlock::memory::ModuleMap>{code[0]}, chain));
        // A link that is not made yet is a broken chain.
        cry::value::Chain ahead = chain;
        ahead.steps[2].on = std::uint8_t{4};
        CHECK(Throws([&] { cry::value::Read(live, at, code, ahead); }));
        // No item of the id: the chain stops at the null.
        actor.result = 8;
        CHECK(!cry::value::Read(live, at, code, chain));
    }
}

void LightTests() {
    std::printf("light\n");
    float clean[12], tracked[12];
    Yawed(0, clean);
    Yawed(20, tracked);
    // A beam facing the view turns 30 degrees for a 20 degree head turn at 1.5x.
    const float y[3] = {0, 1, 0};
    float f[3];
    cry::light::Rotate(cry::light::HeadTurn(clean, tracked, 1.5f), y, f);
    CHECK(std::fabs(f[0] - std::sin(30 * 3.14159265f / 180)) < 1e-4f && std::fabs(f[1] - std::cos(30 * 3.14159265f / 180)) < 1e-4f);
    // At 1x it lands on the tracked camera's forward.
    cry::light::Rotate(cry::light::HeadTurn(clean, tracked, 1.0f), y, f);
    CHECK(std::fabs(f[0] - tracked[1]) < 1e-4f && std::fabs(f[1] - tracked[5]) < 1e-4f);
    CHECK(cry::light::HeadTurn(clean, clean, 1.5f).w == 1.0f);
    float eye[12];
    Yawed(0, eye);
    eye[3] = 10, eye[7] = 20, eye[11] = 1.7f;
    const float onEye[3] = {10.1f, 20.2f, 1.6f}, away[3] = {12, 20, 1.7f};
    CHECK(cry::light::RidesTheHead(onEye, {}, eye));
    CHECK(!cry::light::RidesTheHead(away, {}, eye));
    // On the eye but facing sideways: some other light the player carries.
    const float s = std::sin(3.14159265f / 4);
    CHECK(!cry::light::RidesTheHead(onEye, {0, 0, s, s}, eye));
}

void BodyTests() {
    std::printf("body\n");
    // Turning starts under near, stops past far, holds between and on a frame not written yet.
    CHECK(cry::body::Turns(false, 0.46f, 0.9f, 1.1f));
    CHECK(cry::body::Turns(true, 1.00f, 0.9f, 1.1f));
    CHECK(!cry::body::Turns(false, 1.00f, 0.9f, 1.1f));
    CHECK(!cry::body::Turns(true, 1.70f, 0.9f, 1.1f));
    CHECK(cry::body::Turns(true, 0.0f, 0.9f, 1.1f));
    CHECK(!cry::body::Turns(false, 0.0f, 0.9f, 1.1f));

    float clean[12], tracked[12];
    Yawed(40, clean);
    const float down[3] = {0, 0, -0.46f};
    float out[3];
    cry::body::TurnOffset(clean, clean, down, out);
    CHECK(Near(out[0], 0) && Near(out[1], 0) && Near(out[2], -0.46));
    // A head yaw leaves an offset straight down where it was; one ahead of the
    // eye, laid out in world axes, lies along the tracked view.
    Yawed(70, tracked);
    cry::body::TurnOffset(clean, tracked, down, out);
    CHECK(Near(out[0], 0, 1e-5) && Near(out[1], 0, 1e-5) && Near(out[2], -0.46, 1e-5));
    const float ahead[3] = {0, 0.3f, -0.4f};
    cry::body::TurnOffset(clean, tracked, ahead, out);
    float world[3];
    for (int i = 0; i < 3; ++i) world[i] = clean[i * 4] * out[0] + clean[i * 4 + 1] * out[1] + clean[i * 4 + 2] * out[2];
    CHECK(Near(world[0], 0.3 * tracked[1], 1e-5) && Near(world[1], 0.3 * tracked[5], 1e-5) && Near(world[2], -0.4, 1e-5));
    // The world matrix's axes turn with the head and its position stays.
    float turn[9], entity[12], turned[12];
    cry::body::HeadTurn(clean, tracked, turn);
    std::memcpy(entity, clean, sizeof(entity));
    entity[3] = 5, entity[7] = 6, entity[11] = 7;
    cry::body::TurnWorld(turn, entity, turned);
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) CHECK(Near(turned[i * 4 + j], tracked[i * 4 + j], 1e-5));
    CHECK(turned[3] == 5 && turned[7] == 6 && turned[11] == 7);
}

void AimTests() {
    std::printf("aim\n");
    const float fov = 60 * 3.14159265f / 180, ratio = 16.0f / 9.0f;
    float clean[12], tracked[12];
    Yawed(0, clean);
    Yawed(0, tracked);
    cry::aim::Offset o = cry::hud::CursorOffset(clean, tracked, 1920, 1080, fov, ratio, 8);
    CHECK(o.inFront && std::fabs(o.dx) < 1e-3f && std::fabs(o.dy) < 1e-3f);
    // The head turned 10 degrees right: the aim is left of centre by tan 10 over
    // the half-width's tangent.
    Yawed(10, tracked);
    o = cry::hud::CursorOffset(clean, tracked, 1920, 1080, fov, ratio, 8);
    const float want = -std::tan(10 * 3.14159265f / 180) / (std::tan(fov / 2) * ratio) * 960;
    CHECK(o.inFront && std::fabs(o.dx - want) < 0.05f && std::fabs(o.dy) < 1e-3f);
    // Turned 80 degrees, the aim is off the side: held 8 px inside the frame.
    Yawed(80, tracked);
    o = cry::hud::CursorOffset(clean, tracked, 1920, 1080, fov, ratio, 8);
    CHECK(o.inFront && o.dx == -952.0f);
    Yawed(120, tracked);
    CHECK(!cry::hud::CursorOffset(clean, tracked, 1920, 1080, fov, ratio, 8).inFront);
    // Pitched up, the aim sits below centre, which is +y on the HUD.
    const float up[12] = {1, 0, 0, 0, 0, 0.9848f, -0.1736f, 0, 0, 0.1736f, 0.9848f, 0};
    o = cry::hud::CursorOffset(clean, up, 1920, 1080, fov, ratio, 8);
    CHECK(o.inFront && o.dy > 100 && std::fabs(o.dx) < 1e-3f);

    // AimPoint agrees with CursorOffset from the centre, in fractions of the frame.
    Yawed(10, tracked);
    cry::aim::Point pt = cry::aim::AimPoint(clean, tracked, 0.5f, 0.5f, fov, ratio);
    CHECK(pt.inFront && std::fabs(pt.x - (0.5f + want / 1920)) < 1e-5f && std::fabs(pt.y - 0.5f) < 1e-5f);
    // An unturned head leaves any point where it was.
    pt = cry::aim::AimPoint(clean, clean, 0.5f, 0.6f, fov, ratio);
    CHECK(pt.inFront && std::fabs(pt.x - 0.5f) < 1e-5f && std::fabs(pt.y - 0.6f) < 1e-5f);
    // A point below centre stays below it when the head turns sideways, and a
    // little further down, since it is nearer the tracked view plane.
    pt = cry::aim::AimPoint(clean, tracked, 0.5f, 0.6f, fov, ratio);
    CHECK(pt.inFront && pt.x < 0.5f && pt.y > 0.6f);
    Yawed(120, tracked);
    CHECK(!cry::aim::AimPoint(clean, tracked, 0.5f, 0.5f, fov, ratio).inFront);

    // A point sits in front of a tracked eye that is pitched, turned, rolled
    // and moved as it sat in front of a clean one that is too.
    float c[12], tk[12];
    cry::frame::ToMatrix({1000, 2000, 170}, {10, -25, 0}, c);
    cry::frame::ToMatrix({1010, 1990, 175}, {-15, 30, 8}, tk);
    const float point[3] = {11, 24, 2.2f};
    const auto along = [](const float m[12], const float p[3], int axis) {
        const float d[3] = {p[0] - m[3], p[1] - m[7], p[2] - m[11]};
        return d[0] * m[axis] + d[1] * m[4 + axis] + d[2] * m[8 + axis];
    };
    float carried[3];
    cry::aim::IntoTrackedView(c, tk, point, carried);
    for (int axis = 0; axis < 3; ++axis) CHECK(Near(along(tk, carried, axis), along(c, point, axis), 1e-4));
    // An unturned head leaves the point where it is.
    cry::aim::IntoTrackedView(c, c, point, carried);
    CHECK(Near(carried[0], 11, 1e-4) && Near(carried[1], 24, 1e-4) && Near(carried[2], 2.2, 1e-4));

    // The game's camera has moved on since the last frame drawn; the frame
    // about to be drawn has the head where the last one had it, off the
    // game's camera. Projected through the game's camera now, the carried
    // point sits where the point does in front of that drawn view.
    float now[12], drawn[12];
    cry::frame::ToMatrix({1003, 2004, 171}, {12, -40, 3}, now);
    {
        // drawn = now * inverse(c) * tk, as an affine map.
        const auto apply = [](const float m[12], const float local[3], float world[3]) {
            for (int i = 0; i < 3; ++i)
                world[i] = m[4 * i + 3] + local[0] * m[4 * i] + local[1] * m[4 * i + 1] + local[2] * m[4 * i + 2];
        };
        const auto unapply = [](const float m[12], const float world[3], float local[3]) {
            const float d[3] = {world[0] - m[3], world[1] - m[7], world[2] - m[11]};
            for (int a = 0; a < 3; ++a) local[a] = d[0] * m[a] + d[1] * m[4 + a] + d[2] * m[8 + a];
        };
        const float origin[3] = {tk[3], tk[7], tk[11]};
        float local[3], world[3];
        unapply(c, origin, local);
        apply(now, local, world);
        for (int i = 0; i < 3; ++i) drawn[4 * i + 3] = world[i];
        for (int axis = 0; axis < 3; ++axis) {
            const float dir[3] = {tk[axis], tk[4 + axis], tk[8 + axis]};
            float inCamera[3];
            for (int a = 0; a < 3; ++a) inCamera[a] = dir[0] * c[a] + dir[1] * c[4 + a] + dir[2] * c[8 + a];
            for (int i = 0; i < 3; ++i)
                drawn[4 * i + axis] = inCamera[0] * now[4 * i] + inCamera[1] * now[4 * i + 1] + inCamera[2] * now[4 * i + 2];
        }
    }
    cry::aim::IntoDrawnView(now, c, tk, point, carried);
    for (int axis = 0; axis < 3; ++axis) CHECK(Near(along(now, carried, axis), along(drawn, point, axis), 1e-3));
    // With no head pose drawn the point is left where it is.
    cry::aim::IntoDrawnView(now, c, c, point, carried);
    CHECK(Near(carried[0], 11, 1e-3) && Near(carried[1], 24, 1e-3) && Near(carried[2], 2.2, 1e-3));

    // Drawn at twice the tangent (GameFov), the point is twice as far off the
    // centre line and as far ahead, so it lands where it did at the game's FOV.
    cry::aim::IntoTrackedView(c, tk, point, carried, 2.0f);
    CHECK(Near(along(tk, carried, 0), 2 * along(c, point, 0), 1e-3));
    CHECK(Near(along(tk, carried, 1), along(c, point, 1), 1e-3));
    CHECK(Near(along(tk, carried, 2), 2 * along(c, point, 2), 1e-3));
    // And the HUD's point, projected through the game's camera at the game's
    // FOV, lands where the drawn view at twice the tangent puts it: half as far
    // off the centre line.
    cry::aim::IntoDrawnView(now, c, tk, point, carried, 2.0f);
    CHECK(Near(along(now, carried, 0), along(drawn, point, 0) / 2, 1e-3));
    CHECK(Near(along(now, carried, 1), along(drawn, point, 1), 1e-3));
    CHECK(Near(along(now, carried, 2), along(drawn, point, 2) / 2, 1e-3));
}

// The FOV and ratio as float indexes, where all three builds keep them
// (InstalledGame checks fovField 0x30 and ratioField 0x40).
constexpr std::size_t kLensFov = 0x30 / 4, kLensRatio = 0x40 / 4;

// A CCamera's first 0x100 bytes as SetFrustum leaves them for a 1920x1080
// picture at `fov` vertical radians: the matrix turned off the world's axes,
// the FOV and ratio, and the near, projection and far plane edges from float
// index `at`, three floats apart.
void LensCamera(float out[cry::lens::kWindow], float fov, std::size_t at) {
    for (std::size_t i = 0; i < cry::lens::kWindow; ++i) out[i] = 0;
    cry::frame::ToMatrix({1000, 2000, 170}, {10, -25, 0}, out);
    const float ratio = 1920.0f / 1080.0f, t = std::tan(fov * 0.5f);
    out[kLensFov] = fov;
    out[kLensRatio] = ratio;
    out[kLensRatio + 1] = 1;  // pixel aspect
    const float nearM = 0.25f, farM = 1024;
    const float edges[9] = {-nearM * ratio * t, nearM, nearM * t, -960, 540 / t, 540, -farM * ratio * t, farM, farM * t};
    for (int i = 0; i < 9; ++i) out[at + i] = edges[i];
}

// The edges of the picture that Kingdom Come's renderer makes of a camera, one metre ahead (cry_eye_lens.h).
uht::vr::Edges DrawnEdges(const float* cam, const cry::lens::EyeLayout& at) {
    const float nearM = cam[at.lens.edges[0] + 1], up = nearM * std::tan(cam[at.lens.fov] * 0.5f);
    const float across = up * cam[at.lens.ratio], *offsets = cam + at.offsets;
    return {(-across + offsets[0]) / nearM, (across + offsets[1]) / nearM, (up + offsets[3]) / nearM, (-up + offsets[2]) / nearM};
}

void EyeLensTests() {
    std::printf("eye lens\n");
    float cam[cry::lens::kWindow], before[cry::lens::kWindow];
    std::string why;
    LensCamera(cam, 65 * 3.14159265f / 180, 0x50 / 4);
    std::memcpy(before, cam, sizeof(cam));
    const std::optional<cry::lens::Layout> found = cry::lens::Find(cam, cry::lens::kWindow, kLensFov, kLensRatio, why);
    CHECK(found.has_value());
    if (!found) return;
    const cry::lens::EyeLayout at{*found, 0x74 / 4};
    const cry::lens::SavedEye saved = cry::lens::SaveEye(cam, at);

    // Lenses that reach farther out than in, and farther down than up or up than down, as a headset's do.
    for (const uht::vr::Edges want : {uht::vr::Edges{-1.38f, 0.93f, 0.97f, -1.43f}, uht::vr::Edges{-0.93f, 1.38f, 1.2f, -0.8f}}) {
        cry::lens::DrawEye(cam, at, want);
        const uht::vr::Edges got = DrawnEdges(cam, at);
        CHECK(Near(got.left, want.left, 1e-5) && Near(got.right, want.right, 1e-5) && Near(got.up, want.up, 1e-5) &&
              Near(got.down, want.down, 1e-5));
        // The planes that UpdateFrustum has from each of the three edges hold all of it.
        for (const std::size_t i : found->edges) {
            const float* e = cam + i;
            CHECK(e[0] / e[1] <= want.left + 1e-5f && -e[0] / e[1] >= want.right - 1e-5f);
            CHECK(e[2] / e[1] >= want.up - 1e-5f && -e[2] / e[1] <= want.down + 1e-5f);
        }
        // The near and far planes stay where the game has them, and the projection plane keeps its height in pixels.
        CHECK(cam[0x54 / 4] == 0.25f && cam[0x6C / 4] == 1024 && cam[0x64 / 4] == 540);
    }

    // The game's own lens, drawn as an eye's, is the game's own camera.
    const float t = std::tan(before[kLensFov] * 0.5f), across = t * before[kLensRatio];
    cry::lens::DrawEye(cam, at, {-across, across, t, -t});
    for (std::size_t i = 0; i < cry::lens::kWindow; ++i) CHECK(Near(cam[i], before[i], 1e-5 * std::max(1.0f, std::fabs(before[i]))));

    // Put back to the bit, with what the game had in the four floats.
    cry::lens::PutEye(cam, at, saved);
    CHECK(std::memcmp(cam, before, sizeof(cam)) == 0);
    for (std::size_t i = 0; i < 4; ++i) cam[at.offsets + i] = 0.01f * static_cast<float>(i + 1);
    std::memcpy(before, cam, sizeof(cam));
    const cry::lens::SavedEye uneven = cry::lens::SaveEye(cam, at);
    cry::lens::DrawEye(cam, at, {-1, 1, 1, -1});
    cry::lens::PutEye(cam, at, uneven);
    CHECK(std::memcmp(cam, before, sizeof(cam)) == 0);

    // To its own right, and no turn: two eyes 64 mm apart, with what is ahead of the camera as far ahead of each.
    float left[12], right[12];
    std::memcpy(left, cam, sizeof(left));
    std::memcpy(right, cam, sizeof(right));
    cry::lens::Aside(left, -0.032f);
    cry::lens::Aside(right, 0.032f);
    double along[3]{};
    for (int row = 0; row < 3; ++row)
        for (int axis = 0; axis < 3; ++axis) {
            CHECK(right[row * 4 + axis] == cam[row * 4 + axis]);
            along[axis] += (static_cast<double>(right[row * 4 + 3]) - left[row * 4 + 3]) * cam[row * 4 + axis];
        }
    // 1000 and 2000 metres out a float has steps of 0.1 mm.
    CHECK(Near(along[0], 0.064, 3e-4) && Near(along[1], 0, 3e-4) && Near(along[2], 0, 3e-4));
}

void EyesSwitchTests() {
    std::printf("eyes switch\n");
    using Step = cry::eyes::Switch::Step;
    constexpr int frames = cry::eyes::Switch::kFrames;
    const auto runs = [](cry::eyes::Switch& s, bool wanted, Step step, int count) {
        for (int i = 0; i < count; ++i)
            if (s.Tick(wanted) != step) return false;
        return true;
    };
    cry::eyes::Switch s;
    CHECK(runs(s, false, Step::Off, 3));
    // On and off, and on again: what the eyes need is there for a while before and after they are drawn.
    for (int again = 0; again < 3; ++again) {
        CHECK(runs(s, true, Step::Starting, frames) && runs(s, true, Step::On, 50));
        CHECK(runs(s, false, Step::Stopping, frames) && runs(s, false, Step::Off, 2));
    }
    // Turned off before a frame had the eyes: none ever has.
    CHECK(runs(s, true, Step::Starting, 3) && runs(s, false, Step::Stopping, frames) && s.Tick(false) == Step::Off);
    // Turned on again while it is let go: it is let go to the end first.
    CHECK(runs(s, true, Step::Starting, frames) && s.Tick(true) == Step::On && s.Tick(false) == Step::Stopping);
    CHECK(runs(s, true, Step::Stopping, frames - 1) && s.Tick(true) == Step::Off && s.Tick(true) == Step::Starting);
    // Asked for in every other frame, it never draws them.
    cry::eyes::Switch flicker;
    for (int i = 0; i < 200; ++i) CHECK(flicker.Tick(i % 2 == 0) != Step::On);
}

// The screens crosshairs are checked at: 16:9, 21:9 and 32:9 filled by the picture,
// and a 16:9 picture between bars on a 32:9 screen. The world is drawn at a
// vertical FOV of 60 degrees, as CryEngine's camera keeps it.
struct CryShape {
    const char* name;
    double screenW, screenH;
    ::cameraunlock::rendering::PixelRect picture;
};
const CryShape kCryShapes[] = {{"1920x1080", 1920, 1080, {0, 0, 1920, 1080}},
                               {"3440x1440", 3440, 1440, {0, 0, 3440, 1440}},
                               {"5120x1440", 5120, 1440, {0, 0, 5120, 1440}},
                               {"5120x1440 with a 16:9 picture", 5120, 1440, {1280, 0, 2560, 1440}}};
const std::pair<double, double> kCryHeadTurns[] = {{20, 0}, {-20, 0}, {0, 10}, {0, -10}, {20, 10}, {-20, -10}};
constexpr double kCryFovV = 60 * 3.14159265358979323846 / 180;

// Where the world direction `d` lands on the screen, drawn by a pinhole through
// the camera matrix `m` into `picture`: worked from the matrix's right, forward and
// up columns alone.
std::optional<std::pair<double, double>> CryPinhole(const float m[12], const double d[3], const ::cameraunlock::rendering::PixelRect& picture) {
    const double x = d[0] * m[0] + d[1] * m[4] + d[2] * m[8];
    const double z = d[0] * m[1] + d[1] * m[5] + d[2] * m[9];
    const double y = d[0] * m[2] + d[1] * m[6] + d[2] * m[10];
    if (!(z > 0)) return std::nullopt;
    const double tanV = std::tan(kCryFovV / 2), tanH = tanV * picture.width / picture.height;
    return std::pair{picture.x + picture.width * (0.5 + 0.5 * x / z / tanH), picture.y + picture.height * (0.5 - 0.5 * y / z / tanV)};
}

// The world direction through the screen point (px, py) of the camera `m`'s picture.
void CryRayThrough(const float m[12], const ::cameraunlock::rendering::PixelRect& picture, double px, double py, double d[3]) {
    const double tanV = std::tan(kCryFovV / 2), tanH = tanV * picture.width / picture.height;
    const double a = (2 * (px - picture.x) / picture.width - 1) * tanH, b = (1 - 2 * (py - picture.y) / picture.height) * tanV;
    for (int i = 0; i < 3; ++i) d[i] = m[4 * i + 1] + a * m[4 * i] + b * m[4 * i + 2];
}

bool SameShapeAs169(double w, double h) { return uht::hud::SameShape(w / h, 16.0 / 9); }

void CrosshairAtEveryShapeTests() {
    std::printf("crosshair at 16:9, 21:9 and 32:9\n");
    const Rot clean{5, 30, 0};
    float c[12];
    cry::frame::ToMatrix({100, 200, 30}, clean, c);
    double worstKcd = 0, worstPrey = 0;
    for (const CryShape& s : kCryShapes) {
        const bool barred = s.picture.width != s.screenW;
        const float ratio = static_cast<float>(s.picture.width / s.picture.height);
        for (const auto& [yaw, pitch] : kCryHeadTurns) {
            float t[12];
            cry::frame::ToMatrix({100, 200, 30}, {clean.pitch + pitch, clean.yaw + yaw, clean.roll}, t);
            const auto off = [](std::pair<double, double> a, std::pair<double, double> b) { return std::hypot(a.first - b.first, a.second - b.second); };

            // Kingdom Come: the HUD's pixel space, half the screen as the KCD2 mod read
            // it at 1080p, centred on the clean aim.
            const double aim[3] = {c[1], c[5], c[9]};
            const auto want = CryPinhole(t, aim, s.picture);
            CHECK(want.has_value());
            if (!want) continue;
            const float w = static_cast<float>(s.screenW / 2), h = static_cast<float>(s.screenH / 2);
            const std::string why = uht::hud::UnknownScalingUnsettled(w, h, ratio, s.screenW, s.screenH);
            const cry::aim::Offset o = cry::hud::CursorOffset(c, t, w, h, static_cast<float>(kCryFovV), ratio, 8);
            const std::pair<double, double> placed{(w / 2 + o.dx) * s.screenW / w, (h / 2 + o.dy) * s.screenH / h};
            // The old offset scaled the picture's NDC by the HUD's half size, whatever
            // the shapes.
            const double tanV = std::tan(kCryFovV / 2), tanH = tanV * ratio;
            const auto ndc = ::cameraunlock::rendering::ProjectOffsetToNdc({c[1], c[5], c[9]}, cry::aim::BasisOf(t), tanH, tanV,
                                                                            cry::aim::kInFront);
            CHECK(ndc.has_value() && o.inFront);
            if (!ndc) continue;
            const std::pair<double, double> old{(w / 2 + ndc->x * w / 2) * s.screenW / w, (h / 2 - ndc->y * h / 2) * s.screenH / h};
            if (!barred) {
                CHECK(why.empty());
                CHECK(off(placed, *want) < 0.5);
                CHECK(off(old, *want) < 0.5);
            } else {
                // Bars say nothing of where the HUD's space lies: the crosshair holds
                // the pose, where the old offset put it off the shot.
                CHECK(!why.empty());
                if (yaw != 0) CHECK(off(old, *want) > 50);
                worstKcd = std::max(worstKcd, off(old, *want));
            }
            // A pixel space held at 16:9 on a wider screen is refused too.
            if (!SameShapeAs169(s.screenW, s.screenH)) CHECK(!uht::hud::UnknownScalingUnsettled(1920, 1080, ratio, s.screenW, s.screenH).empty());

            // Prey: the reticle rests 0.575 down a 16:9 stage that covers the screen.
            if (barred) continue;
            const double scale = std::max(s.screenW / 16, s.screenH / 9);
            const double left = (s.screenW - 16 * scale) / 2, top = (s.screenH - 9 * scale) / 2;
            double through[3];
            CryRayThrough(c, s.picture, left + 0.5 * 16 * scale, top + 0.575 * 9 * scale, through);
            const auto preyWant = CryPinhole(t, through, s.picture);
            CHECK(preyWant.has_value());
            const ::cameraunlock::rendering::HudSpace stage{16, 9, 0, 0, false, ::cameraunlock::rendering::HudScaleMode::NoBorder};
            const auto p = cry::hud::FlashReticlePlace(c, t, static_cast<float>(kCryFovV), ratio, {0.5f, 0.575f}, stage);
            CHECK(p.has_value());
            if (!p || !preyWant) continue;
            CHECK(off({left + p->x * 16 * scale, top + p->y * 9 * scale}, *preyWant) < 0.5);
            // The old placing (prey-headtracking's HudScale) agrees: the measured
            // stage is what it held to.
            const float across = ratio >= 16.0f / 9 ? 1.0f : 16.0f / 9 / ratio, down = ratio >= 16.0f / 9 ? ratio / (16.0f / 9) : 1.0f;
            const auto oldP = cry::aim::AimPoint(c, t, 0.5f, 0.5f + 0.075f * down, static_cast<float>(kCryFovV), ratio);
            const double oldX = 0.5 + (oldP.x - 0.5) / across, oldY = 0.5 + (oldP.y - 0.5) / down;
            CHECK(oldP.inFront && off({left + oldX * 16 * scale, top + oldY * 9 * scale}, *preyWant) < 0.5);
            // The stage taken as the screen misses at 32:9.
            const auto stretched = cry::aim::AimPoint(c, t, 0.5f, 0.575f, static_cast<float>(kCryFovV), ratio);
            const std::pair<double, double> asScreen{left + stretched.x * 16 * scale, top + stretched.y * 9 * scale};
            if (s.screenW / s.screenH > 3) worstPrey = std::max(worstPrey, off(asScreen, *preyWant));
        }
    }
    CHECK(worstKcd > 50 && worstPrey > 50);
    std::printf("   at 32:9 the old Kingdom Come offset missed by up to %.0f px with bars, Prey's stage read as the screen by %.0f px\n",
                worstKcd, worstPrey);
}

void LensTests() {
    std::printf("lens\n");
    const float fov = 65 * 3.14159265f / 180;
    float cam[cry::lens::kWindow];
    std::string why;
    const auto find = [&](std::size_t floats) { return cry::lens::Find(cam, floats, kLensFov, kLensRatio, why); };

    // Kingdom Come's layout, the projection plane's edge at +0x5C.
    LensCamera(cam, fov, 0x50 / 4);
    std::optional<cry::lens::Layout> found = find(cry::lens::kWindow);
    CHECK(found.has_value());
    if (found) {
        CHECK(found->fov == kLensFov && found->ratio == kLensRatio && found->edges[0] == 0x50 / 4 &&
              found->edges[1] == 0x5C / 4 && found->edges[2] == 0x68 / 4 && found->pixels == 1);
        CHECK(cry::lens::Matches(cam, *found));
        float before[cry::lens::kWindow];
        std::memcpy(before, cam, sizeof(cam));
        const cry::lens::Saved saved = cry::lens::Save(cam, *found);
        // Drawn at 90 degrees: laid out as SetFrustum lays out 90 degrees, so it
        // still reads as a lens; the near and far planes keep their distance and
        // the projection plane its pixels.
        const float wide = 90 * 3.14159265f / 180;
        cry::lens::Draw(cam, *found, wide);
        float want[cry::lens::kWindow];
        LensCamera(want, wide, 0x50 / 4);
        for (std::size_t i = 0; i < cry::lens::kWindow; ++i)
            CHECK(Near(cam[i], want[i], 1e-3 * std::max(1.0f, std::fabs(want[i]))));
        CHECK(cry::lens::Matches(cam, *found));
        // Put back, the game's own camera to the bit.
        cry::lens::Put(cam, *found, saved);
        CHECK(std::memcmp(cam, before, sizeof(cam)) == 0);
    }

    // A far edge whose height comes out whole metres is not taken for the
    // projection plane: only that one is whole pixels across as well.
    LensCamera(cam, fov, 0x50 / 4);
    for (int i = 0; i < 3; ++i) cam[0x68 / 4 + i] *= 1024 / cam[0x68 / 4 + 2];
    CHECK(cam[0x68 / 4 + 2] == 1024);
    found = find(cry::lens::kWindow);
    CHECK(found && found->pixels == 1);

    // Prey's layout, from +0x48.
    LensCamera(cam, fov, 0x48 / 4);
    found = find(cry::lens::kWindow);
    CHECK(found && found->edges[0] == 0x48 / 4 && found->pixels == 1);
    // Looked for in fewer floats than hold Kingdom Come's far edge, it is not all there.
    LensCamera(cam, fov, 0x50 / 4);
    CHECK(!find(0x70 / 4) && why.find("2 frustum edges") != std::string::npos);

    // Square to the world's axes, what UpdateFrustum caches could pass for an edge.
    LensCamera(cam, fov, 0x50 / 4);
    cry::frame::ToMatrix({1000, 2000, 170}, {0, 0, 0}, cam);
    CHECK(!find(cry::lens::kWindow) && why.find("within 10 degrees") != std::string::npos);

    // A fourth edge-shaped Vec3 is not SetFrustum's layout.
    LensCamera(cam, fov, 0x50 / 4);
    for (int i = 0; i < 3; ++i) cam[0x90 / 4 + i] = cam[0x50 / 4 + i] * 3;
    CHECK(!find(cry::lens::kWindow) && why.find("4 frustum edges") != std::string::npos);

    // No edge in whole half pixels: no projection plane to keep the pixels of.
    LensCamera(cam, fov, 0x50 / 4);
    for (int i = 0; i < 3; ++i) cam[0x5C / 4 + i] *= 1.0003f;
    CHECK(!find(cry::lens::kWindow) && why.find("projection plane") != std::string::npos);

    // A FOV that is no frustum's.
    LensCamera(cam, fov, 0x50 / 4);
    cam[kLensFov] = 0;
    CHECK(!find(cry::lens::kWindow) && why.find("not a frustum") != std::string::npos);
    // Found, and the camera no longer like it: it does not match.
    LensCamera(cam, fov, 0x50 / 4);
    found = find(cry::lens::kWindow);
    CHECK(found.has_value());
    if (found) {
        cam[0x68 / 4 + 2] *= 2;
        CHECK(!cry::lens::Matches(cam, *found));
    }
}

// Code laid out a piece at a time, with each rel32 filled in once the code's
// address is known. Every rel32 here ends its instruction.
class Asm {
public:
    Asm& operator()(std::initializer_list<std::uint8_t> bytes) {
        b_.insert(b_.end(), bytes);
        return *this;
    }
    Asm& Rel(std::uintptr_t target) {
        rel_.push_back({b_.size(), target});
        Append32(b_, 0);
        return *this;
    }
    Asm& U32(std::uint32_t v) {
        Append32(b_, v);
        return *this;
    }
    // Where the next byte goes, relative to the start.
    std::size_t Size() const { return b_.size(); }
    std::uintptr_t Place(Image& img) {
        const std::uintptr_t at = img.Reserve(b_.size());
        for (const auto& [field, target] : rel_) {
            const std::uint32_t d = ::Rel(at + field, target);
            std::memcpy(b_.data() + field, &d, 4);
        }
        img.Put(at, b_);
        return at;
    }

private:
    std::vector<std::uint8_t> b_;
    std::vector<std::pair<std::size_t, std::uintptr_t>> rel_;
};

// A vtable of the class whose type descriptor is at `td`, for the base at
// `offset` in the object: its complete object locator in the constant data,
// and the vtable after a pointer to it.
std::uintptr_t ClassVtable(Image& img, std::uintptr_t td, std::uint32_t offset, const std::vector<std::uintptr_t>& entries) {
    const std::uintptr_t col = img.Table(3);
    const std::uint32_t words[6] = {1, offset, 0, static_cast<std::uint32_t>(td - Image::kBase), 0,
                                    static_cast<std::uint32_t>(col - Image::kBase)};
    img.Put(col, std::vector<std::uint8_t>(reinterpret_cast<const std::uint8_t*>(words),
                                           reinterpret_cast<const std::uint8_t*>(words) + sizeof(words)));
    const std::uintptr_t vt = img.Table(1 + entries.size()) + 8;
    img.PutQword(vt - 8, col);
    for (std::size_t k = 0; k < entries.size(); ++k) img.PutQword(vt + k * 8, entries[k]);
    return vt;
}

// MSVC's type descriptor for the class `decorated`, in the writable data.
std::uintptr_t TypeDescriptor(Image& img, const std::string& decorated) {
    const std::string name = ".?AV" + decorated + "@@";
    const std::uintptr_t td = img.Data(0x10 + name.size() + 1);
    std::vector<std::uint8_t> text(name.begin(), name.end());
    text.push_back(0);
    img.Put(td + 0x10, text);
    return td;
}

// MSVC's RTTI for the class `decorated`, with its one vtable, at offset 0.
std::uintptr_t Rtti(Image& img, const std::string& decorated, const std::vector<std::uintptr_t>& entries) {
    return ClassVtable(img, TypeDescriptor(img, decorated), 0, entries);
}

// ISystem::SetViewCamera as the core finds it, `add rcx, <view camera>; jmp
// CCamera::operator=`, and an operator= that copies 8 bytes.
cry::Discovery CameraCore(Image& img) {
    cry::Discovery core;
    core.viewCamera = 0x288;
    const std::uintptr_t assign = Asm()({0x48, 0x8B, 0x02})  // mov rax, [rdx]
                                       ({0x48, 0x89, 0x01})  // mov [rcx], rax
                                       ({0xC3})              // ret
                                       .Place(img);
    core.setViewCamera = Asm()({0x48, 0x81, 0xC1, 0x88, 0x02, 0x00, 0x00})  // add rcx, 0x288
                              ({0xE9}).Rel(assign)                          // jmp assign
                              .Place(img);
    return core;
}

struct GameShape {
    cry::Discovery core;
    std::uintptr_t global = 0, frameworkVtable = 0;
    std::uintptr_t prepare = 0, setTarget = 0;
    std::uintptr_t setter = 0, renderer = 0;
    // The calls passing modes 1 and 2, then the one passing 3.
    std::vector<std::uintptr_t> returns;
    std::uintptr_t modeThreeReturn = 0;
    // The extra walk's setter call, in mode 3.
    std::uintptr_t extraReturn = 0;
    std::uintptr_t aimQuery = 0, reloadQuery = 0;
    std::uintptr_t isDead = 0;
};

struct GameOptions {
    // A second task naming another framework global.
    bool secondGlobal = false;
    // The framework's constructor, which stores its vtable, and with the
    // others a base class's before it and a member's after it stores itself
    // in the global.
    bool frameworkCtor = true, otherVtables = false;
    // The "in game" condition negates IsGamePaused, and is registered by that name.
    bool negatePaused = true, nameInGame = true;
    // GetCharacter called through +0x328 this often, and through +0x330 that often.
    int characterCalls = 9, rivalCalls = 3;
    // CPoseBlenderLook's RTTI, and where its Prepare and SetTarget are.
    bool blenderRtti = true;
    std::uint32_t prepareSlot = 0x20, setTargetSlot = 0x48;
    // The combat cursor handed to a second setter.
    bool secondSetter = false;
    // The centre's width and height halved before they are stored; the width
    // shifted after it is halved.
    bool halveCentre = true, shiftWidth = false;
    // Once the pair is stored, a movsd over half the width or past the pair, a
    // byte store inside the width, a store through an index or a rep stos; or
    // the height stored before the width's getter is called.
    enum class Clobber { None, Overlap, Beside, Inside, Indexed, Repeated, Called } clobber = Clobber::None;
    // The third CursorCross call's mode: 3; 3 then a register; 1 or 3 by a
    // branch; 3 and a jump back in from past the call; 3 in a function that
    // jumps through a register, or that does not decode past its ret; 3 as a
    // word; 0 by xor, or a xor of a word or with memory, which set no mode; 3
    // after a branch over it and the call onto the ret, or after a branch onto
    // it.
    enum class Mode {
        Constant, Overwritten, Branched, Rejoined, Switched, Undecodable, Word, Zeroed, WordXor, MemoryXor, Guarded, OntoMode
    } thirdMode = Mode::Constant;
    // Another CursorCross walk: one that reaches a jump back or through a
    // register, runs past the walk's length or does not decode, or branches
    // out of the walk's length on a test that is no null test of the lookup's
    // result (a test of two registers, of a register not holding it, or one a
    // call comes between); or one with a setter call in mode 3 on the taken
    // side of a branch, past a jump over a jump out of the walk's length, or
    // past a branch that the lookup's result being null takes, or does not
    // take, out of the walk's length.
    enum class Walk {
        None, Back, Indirect, Long, Undecodable, TwoTested, OtherTested, TestedThenCalled,
        Forked, JumpedOver, NullTaken, NullNotTaken, Leaves, JumpedInto
    } extraWalk = Walk::None;
    // A function the game's code is read from carries bytes past its ret that
    // do not decode: the one storing to the framework global, the one naming
    // "in game", the condition, CCharInstance's constructor, the one naming the
    // look blender, or a caller of the expansion getter.
    enum class Broken { None, Framework, InGameName, Condition, Character, Blender, Fetch } broken = Broken::None;
    // Loads of a second field before the expansion getter is called.
    int rivalLoads = 2;
    // The state queries called by code that also fetches the expansion.
    bool tiedQueries = true;
    // A third query, shaped as the others but testing rdx against rax with the
    // ModRM byte given (0xD0 names rdx in the reg field, 0xC2 in the r/m
    // field), which the aiming state answers; none when 0.
    std::uint8_t argumentQuery = 0;
    // A state class that answers both shooting queries.
    bool bothStates = false;
    // The "player is dead" node asks the actor by a direct call (KCD1), not
    // through its vtable (KCD2).
    bool deadDirect = false;
    // The node's call is handed something other than the actor in rcx.
    bool deadOtherThis = false;
    // A second CViewSystem entry shaped as IsPlayingCutScene.
    bool twoPlaying = false;
    // A "PauseGame" script bind calling the framework's +0x68, which compares
    // the flag at +0x8, and the entry after it testing the flag at
    // `pausedFlag` (seen in Crysis CryAction.dll).
    bool pauseBind = false;
    std::uint8_t pausedFlag = 0x08;
    // IsPlayingCutScene in the register-compare shape the cutscene finder
    // takes, `xor eax, eax; cmp [rcx+0x70], eax; seta al; ret`, the shape
    // Crysis's has.
    bool crysisPlaying = false;
    // No framework entry shaped as GetClientEntity (Crysis has none).
    bool noClientEntity = false;
    // The health node hands what the actor's slot gives to a float store, not
    // an integer compare.
    bool healthFloat = false;
    // The framework's slot the zoom node takes the item system through is a
    // getter, as CCryAction::GetIItemSystem is.
    bool itemSystemGetter = true;
    // The zoom node takes the item system off the framework it gets from the
    // game's global, not off the entity it was handed.
    bool itemSystemOffGame = true;
};

// The shapes game discovery reads, written by hand from what DiscoverGame's
// finders read. The shapes and their offsets were seen in Kingdom Come:
// Deliverance II.
GameShape BuildGame(Image& img, const GameOptions& o = {}) {
    GameShape g;
    g.core = CameraCore(img);
    const std::uintptr_t ret = img.Function({0xC3});
    g.global = img.Data(8);

    // The framework: its vtable, with GetClientEntity at +0x210, and the
    // constructor that stores the vtable and then itself in the global.
    const std::uintptr_t entity = Asm()({0x48, 0x8B, 0x01})                        // mov rax, [rcx]
                                      ({0xFF, 0x90}).U32(0x218)                    // call [rax+0x218]
                                      ({0x48, 0x8B, 0x0D}).Rel(g.global + 0x40)    // mov rcx, [rip+the entity system]
                                      ({0x8B, 0xD0})                               // mov edx, eax
                                      ({0x4C, 0x8B, 0x01})                         // mov r8, [rcx]
                                      ({0x41, 0xFF, 0x60, 0x60})                   // jmp [r8+0x60]
                                      .Place(img);
    g.frameworkVtable = img.Table(0x50);
    for (int k = 0; k < 0x50; ++k) img.PutQword(g.frameworkVtable + k * 8, ret);
    if (!o.noClientEntity) img.PutQword(g.frameworkVtable + 0x210, entity);

    // The view system, with the slots and offsets seen in Kingdom Come:
    // Deliverance: IsPlayingCutScene at +0x98 over the count at +0x70, made by
    // a constructor whose caller stores it at +0x530, which the framework
    // returns from +0xE8.
    {
        std::vector<std::uintptr_t> entries(19, ret);
        entries.push_back(o.crysisPlaying ? Asm()({0x33, 0xC0})              // xor eax, eax
                                                ({0x39, 0x41, 0x70})        // cmp [rcx+0x70], eax
                                                ({0x0F, 0x97, 0xC0})        // seta al
                                                ({0xC3})                    // ret
                                                .Place(img)
                                          : Asm()({0x83, 0x79, 0x70, 0x00})  // cmp dword [rcx+0x70], 0
                                                ({0x0F, 0x97, 0xC0})        // seta al
                                                ({0xC3})                    // ret
                                                .Place(img));
        if (o.twoPlaying)
            entries.push_back(Asm()({0x83, 0x79, 0x74, 0x00})  // cmp dword [rcx+0x74], 0
                                  ({0x0F, 0x97, 0xC0})        // seta al
                                  ({0xC3})                    // ret
                                  .Place(img));
        const std::uintptr_t viewVtable = Rtti(img, "CViewSystem", entries);
        const std::uintptr_t viewCtor = Asm()({0x48, 0x8D, 0x05}).Rel(viewVtable)  // lea rax, [rip+vtable]
                                            ({0x48, 0x89, 0x01})                     // mov [rcx], rax
                                            ({0xC3})                                 // ret
                                            .Place(img);
        Asm()({0xE8}).Rel(viewCtor)                                                  // call ctor
             ({0x48, 0x89, 0x86, 0x30, 0x05, 0x00, 0x00})                            // mov [rsi+0x530], rax
             ({0xC3})                                                                // ret
             .Place(img);
        img.PutQword(g.frameworkVtable + 0xE8, Asm()({0x48, 0x8B, 0x81, 0x30, 0x05, 0x00, 0x00})  // mov rax, [rcx+0x530]
                                                    ({0xC3})                                      // ret
                                                    .Place(img));
    }

    // The "player is dead" flow node: GetClientActor(), then IsDead on it,
    // through the actor's vtable +0x130 (seen in Kingdom Come: Deliverance II)
    // or by a direct call (seen in Kingdom Come: Deliverance). The test and
    // branch are the ones FindDead reads on past.
    {
        Asm process;
        process({0xFF, 0x90, 0x00, 0x02, 0x00, 0x00})                         // call [rax+0x200]
            ({0x48, 0x85, 0xC0})                                              // test rax, rax
            ({0x74, static_cast<std::uint8_t>(o.deadDirect ? 0x08 : 0x0F)});  // je past the ask
        if (o.deadDirect) {
            g.isDead = img.Function({0x30, 0xC0,   // xor al, al
                                     0xC3});       // ret
            // mov rcx, rax, or mov rcx, rbx when the call is handed something else.
            process({0x48, 0x8B, static_cast<std::uint8_t>(o.deadOtherThis ? 0xCB : 0xC8)})
                ({0xE8}).Rel(g.isDead);  // call IsDead
        } else {
            process({0x48, 0x8B, 0x08})                       // mov rcx, [rax]
                ({0x48, 0x8B, 0x91, 0x30, 0x01, 0x00, 0x00})  // mov rdx, [rcx+0x130]
                ({0x48, 0x8B, 0xC8})                          // mov rcx, rax
                ({0xFF, 0xD2});                               // call rdx
        }
        process({0xC3});  // ret
        Rtti(img, "CFlowPlayerIsDead@entitymodule@wh", {ret, ret, process.Place(img)});
    }

    // The actor health node: the calls FindHealth follows, in the shape
    // CFlowActorCheckHealth makes them. The actor system off the framework
    // global (+0xA8), the entity's id, GetActor(id) at +8, then GetHealth at
    // +0xC0, read as an int.
    {
        Asm process;
        process({0x48, 0x8B, 0x0D}).Rel(g.global)             // mov rcx, [rip+framework]
            ({0x48, 0x8B, 0x01})                              // mov rax, [rcx]
            ({0xFF, 0x90, 0xA8, 0x00, 0x00, 0x00})            // call [rax+0xA8]
            ({0x48, 0x8B, 0x4E, 0x10})                        // mov rcx, [rsi+0x10]
            ({0x48, 0x8B, 0x11})                              // mov rdx, [rcx]
            ({0x48, 0x8B, 0x38})                              // mov rdi, [rax]
            ({0x48, 0x8B, 0xD8})                              // mov rbx, rax
            ({0xFF, 0x12})                                    // call [rdx]
            ({0x48, 0x8B, 0xCB})                              // mov rcx, rbx
            ({0x8B, 0xD0})                                    // mov edx, eax
            ({0xFF, 0x57, 0x08})                              // call [rdi+8]
            ({0x48, 0x85, 0xC0})                              // test rax, rax
            ({0x74, static_cast<std::uint8_t>(o.healthFloat ? 0x12 : 0x0F)})  // je onto the ret
            ({0x48, 0x8B, 0x10})                              // mov rdx, [rax]
            ({0x48, 0x8B, 0xC8})                              // mov rcx, rax
            ({0xFF, 0x92, 0xC0, 0x00, 0x00, 0x00});           // call [rdx+0xC0]
        if (o.healthFloat) process({0xF3, 0x0F, 0x11, 0x44, 0x24, 0x30});  // movss [rsp+0x30], xmm0
        else process({0x44, 0x8B, 0xD8});                                   // mov r11d, eax
        process({0xC3});                                                    // ret
        Rtti(img, "CFlowActorCheckHealth", {ret, ret, process.Place(img)});
    }

    // The weapon zoom node: the calls FindZoomed follows, in the shape
    // CFlowNode_WeaponCheckZoom makes them. The framework off the game's own
    // global, the actor as the health node finds it, its inventory (+0xA8)
    // and current item (+0x128), the item system (+0xB0), GetItem(id) (+0x78),
    // the weapon (+0x1F8), and IsZoomed (+0x188).
    {
        const std::uintptr_t game = img.Data(8);
        Asm process;
        process({0x49, 0x8B, 0x68, 0x10})                     // mov rbp, [r8+0x10]
            ({0x48, 0x8B, 0x0D}).Rel(game)                    // mov rcx, [rip+game]
            ({0x48, 0x8B, 0x01})                              // mov rax, [rcx]
            ({0xFF, 0x50, 0x48})                              // call [rax+0x48]
            ({0x48, 0x8B, 0xC8})                              // mov rcx, rax
            ({0x48, 0x8B, 0x10})                              // mov rdx, [rax]
            ({0xFF, 0x92, 0xA8, 0x00, 0x00, 0x00})            // call [rdx+0xA8]
            ({0x48, 0x8B, 0x55, 0x00})                        // mov rdx, [rbp]
            ({0x48, 0x8B, 0xCD})                              // mov rcx, rbp
            ({0x48, 0x8B, 0x38})                              // mov rdi, [rax]
            ({0x48, 0x8B, 0xD8})                              // mov rbx, rax
            ({0x48, 0x83, 0xC7, 0x08})                        // add rdi, 8
            ({0xFF, 0x12})                                    // call [rdx]
            ({0x48, 0x8B, 0xCB})                              // mov rcx, rbx
            ({0x8B, 0xD0})                                    // mov edx, eax
            ({0xFF, 0x17})                                    // call [rdi]
            ({0x48, 0x8B, 0x10})                              // mov rdx, [rax]
            ({0x48, 0x8B, 0xC8})                              // mov rcx, rax
            ({0xFF, 0x92, 0xA8, 0x00, 0x00, 0x00})            // call [rdx+0xA8]
            ({0x48, 0x8B, 0x10})                              // mov rdx, [rax]
            ({0x48, 0x8B, 0xC8})                              // mov rcx, rax
            ({0xFF, 0x92, 0x28, 0x01, 0x00, 0x00})            // call [rdx+0x128]
            ({0x8B, 0xD8});                                   // mov ebx, eax
        if (o.itemSystemOffGame) process({0x48, 0x8B, 0x0D}).Rel(game);  // mov rcx, [rip+game]
        else process({0x48, 0x8B, 0x4D, 0x10});                           // mov rcx, [rbp+0x10]
        process({0x48, 0x8B, 0x11})                           // mov rdx, [rcx]
            ({0xFF, 0x52, 0x48})                              // call [rdx+0x48]
            ({0x48, 0x8B, 0xC8})                              // mov rcx, rax
            ({0x48, 0x8B, 0x10})                              // mov rdx, [rax]
            ({0xFF, 0x92, 0xB0, 0x00, 0x00, 0x00})            // call [rdx+0xB0]
            ({0x8B, 0xD3})                                    // mov edx, ebx
            ({0x4C, 0x8B, 0x00})                              // mov r8, [rax]
            ({0x48, 0x8B, 0xC8})                              // mov rcx, rax
            ({0x41, 0xFF, 0x50, 0x78})                        // call [r8+0x78]
            ({0x48, 0x8B, 0x10})                              // mov rdx, [rax]
            ({0x48, 0x8B, 0xC8})                              // mov rcx, rax
            ({0xFF, 0x92, 0xF8, 0x01, 0x00, 0x00})            // call [rdx+0x1F8]
            // The weapon moved off and back onto its object, over a jump the
            // tracker follows and a direct call that keeps rbx, so the tracker
            // must carry the offset through all three.
            ({0x48, 0x8D, 0x98, 0xC0, 0xFE, 0xFF, 0xFF})      // lea rbx, [rax-0x140]
            ({0xEB, 0x02})                                    // jmp over the next
            ({0x33, 0xDB})                                    // xor ebx, ebx
            ({0xE8}).Rel(ret)                                 // call ret
            ({0x48, 0x8D, 0x8B, 0x40, 0x01, 0x00, 0x00})      // lea rcx, [rbx+0x140]
            ({0x48, 0x8B, 0x01})                              // mov rax, [rcx]
            ({0xFF, 0x90, 0x88, 0x01, 0x00, 0x00})            // call [rax+0x188]
            ({0xC3});                                         // ret
        Rtti(img, "CFlowNode_WeaponCheckZoom", {ret, ret, process.Place(img)});
        // The item system getter in the cast shape Getter takes: the member
        // loaded and moved onto an interface base unless it is null.
        if (o.itemSystemGetter)
            img.PutQword(g.frameworkVtable + 0xB0, Asm()({0x48, 0x8B, 0x81}).U32(0x2A0)  // mov rax, [rcx+0x2A0]
                                                       ({0x48, 0x85, 0xC0})             // test rax, rax
                                                       ({0x74, 0x05})                   // je to the null
                                                       ({0x48, 0x83, 0xC0, 0x10})       // add rax, 0x10
                                                       ({0xC3})                         // ret
                                                       ({0x33, 0xC0})                   // null: xor eax, eax
                                                       ({0xC3})                         // ret
                                                       .Place(img));
    }
    if (o.frameworkCtor) {
        Asm ctor;
        if (o.otherVtables)
            ctor({0x48, 0x8D, 0x05}).Rel(img.Table(4))  // lea rax, [rip+a base's vtable]
                ({0x48, 0x89, 0x01});                   // mov [rcx], rax
        ctor({0x48, 0x8D, 0x05}).Rel(g.frameworkVtable)  // lea rax, [rip+the framework's vtable]
            ({0x48, 0x89, 0x01})                         // mov [rcx], rax
            ({0x48, 0x89, 0x0D}).Rel(g.global);          // mov [rip+global], rcx
        if (o.otherVtables)
            ctor({0x48, 0x8D, 0x05}).Rel(img.Table(4))  // lea rax, [rip+a member's vtable]
                ({0x48, 0x89, 0x01});                   // mov [rcx], rax
        ctor({0xC3});  // ret
        // popcnt eax, ecx, which does not decode
        if (o.broken == GameOptions::Broken::Framework) ctor({0xF3, 0x0F, 0xB8, 0xC1});
        ctor.Place(img);
    }

    // Context establishment tasks: GetName a leaf, Execute two entries on.
    const auto task = [&](const char* name, std::uintptr_t global, std::uint32_t slot) {
        const std::uintptr_t leaf = Asm()({0x48, 0x8D, 0x05}).Rel(img.String(name))  // lea rax, [rip+the name]
                                        ({0xC3})                                  // ret
                                        .Place(img);
        const std::uintptr_t execute = Asm()({0x48, 0x83, 0xEC, 0x28})       // sub rsp, 0x28
                                           ({0x48, 0x8B, 0x0D}).Rel(global)  // mov rcx, [rip+global]
                                           ({0x48, 0x8B, 0x01})              // mov rax, [rcx]
                                           ({0xFF, 0x90}).U32(slot)          // call [rax+slot]
                                           ({0xC3})                          // ret
                                           .Place(img);
        const std::uintptr_t vt = img.Table(4);
        img.PutQword(vt, ret);
        img.PutQword(vt + 8, leaf);
        img.PutQword(vt + 16, ret);
        img.PutQword(vt + 24, execute);
    };
    task("InitView.ClientActor", g.global, 0x200);
    task("InitActionMap.ClientActor", o.secondGlobal ? g.global + 8 : g.global, 0x200);

    // "in game": IsGameStarted() && !IsGamePaused(), registered by name; the
    // second result tested, and the condition set when it is false.
    Asm inGame;
    inGame({0x48, 0x8B, 0x0D}).Rel(g.global)  // mov rcx, [rip+global]
        ({0x48, 0x8B, 0x01})                  // mov rax, [rcx]
        ({0xFF, 0x90}).U32(0x80)              // call [rax+0x80]
        ({0x84, 0xC0})                        // test al, al
        ({0x74, 0x00})                        // je +0
        ({0x48, 0x8B, 0x0D}).Rel(g.global)    // mov rcx, [rip+global]
        ({0x48, 0x8B, 0x01})                  // mov rax, [rcx]
        ({0xFF, 0x90}).U32(0x78);             // call [rax+0x78]
    if (o.negatePaused)
        inGame({0x84, 0xC0})    // test al, al
            ({0x75, 0x02})      // jne +2
            ({0xB3, 0x01});     // mov bl, 1
    inGame({0xC3});  // ret
    // popcnt eax, ecx, which does not decode
    if (o.broken == GameOptions::Broken::Condition) inGame({0xF3, 0x0F, 0xB8, 0xC1});
    const std::uintptr_t inGameFn = inGame.Place(img);
    Asm registerInGame;
    registerInGame({0x48, 0x8D, 0x05}).Rel(inGameFn)                                   // lea rax, [rip+the condition]
        ({0x48, 0x89, 0x44, 0x24, 0x20})                                               // mov [rsp+0x20], rax
        ({0x4C, 0x8D, 0x0D}).Rel(img.String(o.nameInGame ? "in game" : "in the game"))  // lea r9, [rip+the name]
        ({0xC3});                                                                      // ret
    if (o.broken == GameOptions::Broken::InGameName) registerInGame({0xF3, 0x0F, 0xB8, 0xC1});
    registerInGame.Place(img);

    if (o.pauseBind) {
        img.PutQword(g.frameworkVtable + 0x68, Asm()({0x53})                     // push rbx
                                                   ({0x48, 0x83, 0xEC, 0x20})    // sub rsp, 0x20
                                                   ({0x44, 0x38, 0x41, 0x08})    // cmp [rcx+0x8], r8b
                                                   ({0x48, 0x83, 0xC4, 0x20})    // add rsp, 0x20
                                                   ({0x5B})                      // pop rbx
                                                   ({0xC3})                      // ret
                                                   .Place(img));
        img.PutQword(g.frameworkVtable + 0x70, Asm()({0x48, 0x83, 0xEC, 0x28})              // sub rsp, 0x28
                                                   ({0x80, 0x79, o.pausedFlag, 0x00})       // cmp byte [rcx+flag], 0
                                                   ({0x0F, 0x95, 0xC0})                     // setne al
                                                   ({0x48, 0x83, 0xC4, 0x28})               // add rsp, 0x28
                                                   ({0xC3})                                 // ret
                                                   .Place(img));
        const std::uintptr_t bind = Asm()({0x48, 0x8B, 0x0D}).Rel(g.global)  // mov rcx, [rip+global]
                                        ({0x44, 0x0F, 0xB6, 0xC7})           // movzx r8d, dil
                                        ({0x48, 0x8B, 0x01})                 // mov rax, [rcx]
                                        ({0xFF, 0x90}).U32(0x68)             // call [rax+0x68]
                                        ({0xC3})                             // ret
                                        .Place(img);
        Asm()({0x48, 0x8D, 0x05}).Rel(bind)                    // lea rax, [rip+the bind]
            ({0x48, 0x89, 0x44, 0x24, 0x28})                   // mov [rsp+0x28], rax
            ({0x48, 0x8D, 0x05}).Rel(img.String("PauseGame"))  // lea rax, [rip+the name]
            ({0xC3})                                           // ret
            .Place(img);
    }

    // The character: CCharInstance builds its CSkeletonPose at +0x698 and
    // returns it from +0x30 and its const twin +0x38.
    const std::uintptr_t poseVtable = Rtti(img, "CSkeletonPose", {ret, ret});
    const std::uintptr_t poseCtor = Asm()({0x48, 0x8D, 0x05}).Rel(poseVtable)  // lea rax, [rip+the vtable]
                                        ({0x48, 0x89, 0x01})                // mov [rcx], rax
                                        ({0xC3})                            // ret
                                        .Place(img);
    const std::uintptr_t getPose = img.Function({0x48, 0x8D, 0x81, 0x98, 0x06, 0x00, 0x00,  // lea rax, [rcx+0x698]
                                                 0xC3});                                    // ret
    const std::uintptr_t getOther = img.Function({0x48, 0x8D, 0x81, 0x10, 0x01, 0x00, 0x00,  // lea rax, [rcx+0x110]
                                                  0xC3});                                    // ret
    const std::uintptr_t charVtable = Rtti(img, "CCharInstance", {ret, ret, ret, ret, getOther, getOther, getPose, getPose, ret});
    Asm charCtor;
    charCtor({0x48, 0x8B, 0xD9})                      // mov rbx, rcx
        ({0x48, 0x8D, 0x05}).Rel(charVtable)          // lea rax, [rip+CCharInstance's vtable]
        ({0x48, 0x8D, 0x8B, 0x98, 0x06, 0x00, 0x00})  // lea rcx, [rbx+0x698]
        ({0xE8}).Rel(poseCtor)                        // call CSkeletonPose's constructor
        ({0xC3});                                     // ret
    if (o.broken == GameOptions::Broken::Character) charCtor({0xF3, 0x0F, 0xB8, 0xC1});
    charCtor.Place(img);
    // entity->GetCharacter(0)->GetISkeletonPose()
    const auto character = [&](std::uint32_t slot) {
        Asm()({0x33, 0xD2})           // xor edx, edx
            ({0x48, 0x8B, 0xCB})      // mov rcx, rbx
            ({0x48, 0x8B, 0x03})      // mov rax, [rbx]
            ({0xFF, 0x90}).U32(slot)  // call [rax+slot]
            ({0x48, 0x8B, 0xC8})      // mov rcx, rax
            ({0x48, 0x8B, 0x00})      // mov rax, [rax]
            ({0xFF, 0x50, 0x30})      // call [rax+0x30]
            ({0xC3})                  // ret
            .Place(img);
    };
    for (int i = 0; i < o.characterCalls; ++i) character(0x328);
    for (int i = 0; i < o.rivalCalls; ++i) character(0x330);
    // The pose registers its look blender at +0xD0 by name.
    Asm blender;
    blender({0x48, 0x8D, 0x97, 0xD0, 0x00, 0x00, 0x00})                                 // lea rdx, [rdi+0xD0]
        ({0x48, 0x8D, 0x0D}).Rel(img.String("AnimationPoseModifier_PoseBlenderLook"))  // lea rcx, [rip+the name]
        ({0xC3});                                                                       // ret
    if (o.broken == GameOptions::Broken::Blender) blender({0xF3, 0x0F, 0xB8, 0xC1});
    blender.Place(img);
    // The blender's class: Prepare at +0x20 and SetTarget at +0x48 in the
    // shapes the finder reads, a Vec2 setter after them and a float setter.
    if (o.blenderRtti) {
        const std::uintptr_t impl = img.Function({0xB0, 0x01,  // mov al, 1
                                                  0xC3});      // ret
        g.prepare = Asm()({0x53})                    // push rbx
                        ({0x48, 0x83, 0xEC, 0x20})   // sub rsp, 0x20
                        ({0x48, 0x8B, 0xD9})         // mov rbx, rcx
                        ({0xE8}).Rel(impl)           // call impl
                        ({0x84, 0xC0})               // test al, al
                        ({0x75, 0x09})               // jne past the virtual call
                        ({0x48, 0x8B, 0x03})         // mov rax, [rbx]
                        ({0x48, 0x8B, 0xCB})         // mov rcx, rbx
                        ({0xFF, 0x50, 0x30})         // call [rax+0x30]
                        ({0x48, 0x83, 0xC4, 0x20})   // add rsp, 0x20
                        ({0x5B})                     // pop rbx
                        ({0xC3})                     // ret
                        .Place(img);
        g.setTarget = Asm()({0xF2, 0x0F, 0x10, 0x02})                    // movsd xmm0, [rdx]
                          ({0xF2, 0x0F, 0x11, 0x81, 0x70, 0x00, 0x00, 0x00})  // movsd [rcx+0x70], xmm0
                          ({0x8B, 0x42, 0x08})                            // mov eax, [rdx+8]
                          ({0x89, 0x81, 0x78, 0x00, 0x00, 0x00})          // mov [rcx+0x78], eax
                          ({0xC3})                                        // ret
                          .Place(img);
        const std::uintptr_t vec2 = Asm()({0x8B, 0x02})                          // mov eax, [rdx]
                                         ({0x89, 0x81, 0x84, 0x00, 0x00, 0x00})  // mov [rcx+0x84], eax
                                         ({0x8B, 0x42, 0x04})                    // mov eax, [rdx+4]
                                         ({0x89, 0x81, 0x88, 0x00, 0x00, 0x00})  // mov [rcx+0x88], eax
                                         ({0xC3})                                // ret
                                         .Place(img);
        const std::uintptr_t single = Asm()({0xF3, 0x0F, 0x11, 0x89, 0x7C, 0x00, 0x00, 0x00})  // movss [rcx+0x7C], xmm1
                                           ({0xC3})                                            // ret
                                           .Place(img);
        // A decoy at +0x28: two pointers out of its argument, then a qword
        // and a dword into the blender. Not a SetTarget.
        const std::uintptr_t pointers = Asm()({0x48, 0x8B, 0x02})                          // mov rax, [rdx]
                                             ({0x48, 0x8B, 0x72, 0x08})                    // mov rsi, [rdx+8]
                                             ({0x48, 0x89, 0x81, 0x70, 0x00, 0x00, 0x00})  // mov [rcx+0x70], rax
                                             ({0x8B, 0x06})                                // mov eax, [rsi]
                                             ({0x89, 0x81, 0x78, 0x00, 0x00, 0x00})        // mov [rcx+0x78], eax
                                             ({0xC3})                                      // ret
                                             .Place(img);
        std::vector<std::uintptr_t> entries(16, ret);
        entries[o.prepareSlot / 8 + 1] = pointers;
        entries[o.prepareSlot / 8] = g.prepare;
        entries[o.setTargetSlot / 8] = g.setTarget;
        entries[o.setTargetSlot / 8 + 2] = single;
        entries[o.setTargetSlot / 8 + 3] = vec2;
        Rtti(img, "CPoseBlenderLook", entries);
    }

    // The HUD: CursorCross at screen centre from the renderer's width (+0x238)
    // and height (+0x230), the height carried over the width's call in a
    // register that call keeps; CombatCursorCross and a second CursorCross at
    // a point already aimed, the last in mode 3.
    g.setter = img.Function({0xC3});
    g.renderer = img.Data(8);
    const std::uintptr_t half = img.Table(1);
    img.PutQword(half, 0x3F000000);
    const std::uintptr_t cursorCross = img.String("CursorCross");
    Asm centre;
    centre({0x48, 0x8D, 0x15}).Rel(cursorCross)  // lea rdx, [rip+"CursorCross"]
        ({0x48, 0x8B, 0xCB})                     // mov rcx, rbx
        ({0xFF, 0x90}).U32(0x238)                // call [rax+0x238]
        ({0x48, 0x8B, 0xD8})                     // mov rbx, rax
        ({0x48, 0x8B, 0x0D}).Rel(g.renderer)     // mov rcx, [rip+renderer]
        ({0x48, 0x8B, 0x11})                     // mov rdx, [rcx]
        ({0xFF, 0x92}).U32(0x230)                // call [rdx+0x230]
        ({0x48, 0x8B, 0x0D}).Rel(g.renderer)     // mov rcx, [rip+renderer]
        ({0x66, 0x0F, 0x6E, 0xF8})               // movd xmm7, eax
        ({0x48, 0x8B, 0x01})                     // mov rax, [rcx]
        ({0x0F, 0x5B, 0xFF});                    // cvtdq2ps xmm7, xmm7
    if (o.halveCentre) centre({0xF3, 0x0F, 0x59, 0x3D}).Rel(half);  // mulss xmm7, [rip+0.5]
    using Clobber = GameOptions::Clobber;
    if (o.clobber == Clobber::Called) centre({0xF3, 0x0F, 0x11, 0x7C, 0x24, 0x4C});  // movss [rsp+0x4C], xmm7
    centre({0xFF, 0x90}).U32(0x238)              // call [rax+0x238]
        ({0x41, 0xB9, 0x01, 0x00, 0x00, 0x00});  // mov r9d, 1
    if (o.clobber != Clobber::Called) centre({0xF3, 0x0F, 0x11, 0x7C, 0x24, 0x4C});  // movss [rsp+0x4C], xmm7
    centre({0x4C, 0x8D, 0x44, 0x24, 0x48})  // lea r8, [rsp+0x48]
        ({0x48, 0x8B, 0xD3})                // mov rdx, rbx
        ({0x48, 0x8B, 0xCF})                // mov rcx, rdi
        ({0x66, 0x0F, 0x6E, 0xC0})          // movd xmm0, eax
        ({0x0F, 0x5B, 0xC0});               // cvtdq2ps xmm0, xmm0
    if (o.halveCentre) centre({0xF3, 0x0F, 0x59, 0x05}).Rel(half);                     // mulss xmm0, [rip+0.5]
    if (o.shiftWidth) centre({0x66, 0x0F, 0x73, 0xD8, 0x08});                          // psrldq xmm0, 8
    centre({0xF3, 0x0F, 0x11, 0x44, 0x24, 0x48});                                      // movss [rsp+0x48], xmm0
    if (o.clobber == Clobber::Overlap) centre({0xF2, 0x0F, 0x11, 0x4C, 0x24, 0x44});   // movsd [rsp+0x44], xmm1
    if (o.clobber == Clobber::Beside) centre({0xF2, 0x0F, 0x11, 0x4C, 0x24, 0x50});    // movsd [rsp+0x50], xmm1
    if (o.clobber == Clobber::Inside) centre({0xC6, 0x44, 0x24, 0x4A, 0x00});          // mov byte [rsp+0x4A], 0
    if (o.clobber == Clobber::Indexed) centre({0x89, 0x44, 0x0C, 0x08});               // mov [rsp+rcx+8], eax
    if (o.clobber == Clobber::Repeated) centre({0xF3, 0x48, 0xAB});                    // rep stosq
    centre({0xE8}).Rel(g.setter);                                                      // call the setter
    const std::size_t centreReturn = centre.Size();
    centre({0xC3});  // ret
    g.returns.push_back(centre.Place(img) + centreReturn);
    Asm combat;
    combat({0x48, 0x8D, 0x15}).Rel(img.String("CombatCursorCross"))  // lea rdx, [rip+"CombatCursorCross"]
        ({0xFF, 0x90}).U32(0x238)                                    // call [rax+0x238]
        ({0x48, 0x8B, 0xD0})                                         // mov rdx, rax
        ({0x4C, 0x8D, 0x43, 0x20})                                   // lea r8, [rbx+0x20]
        ({0x41, 0xB9, 0x02, 0x00, 0x00, 0x00})                       // mov r9d, 2
        ({0x48, 0x8B, 0xCF})                                         // mov rcx, rdi
        ({0xE8}).Rel(o.secondSetter ? img.Function({0xC3}) : g.setter);  // call the setter, or a second one
    const std::size_t combatReturn = combat.Size();
    combat({0xC3});  // ret
    g.returns.push_back(combat.Place(img) + combatReturn);
    using Mode = GameOptions::Mode;
    Asm third;
    third({0x48, 0x8D, 0x15}).Rel(cursorCross)  // lea rdx, [rip+"CursorCross"]
        ({0xFF, 0x90}).U32(0x238)               // call [rax+0x238]
        ({0x48, 0x8B, 0xD0})                    // mov rdx, rax
        ({0x4C, 0x8D, 0x43, 0x20});             // lea r8, [rbx+0x20]
    if (o.thirdMode == Mode::Branched)
        third({0x41, 0xB9, 0x01, 0x00, 0x00, 0x00})  // mov r9d, 1
            ({0x84, 0xDB})                           // test bl, bl
            ({0x74, 0x06});                          // je over the next mov
    if (o.thirdMode == Mode::Guarded)
        third({0x84, 0xDB})  // test bl, bl
            ({0x74, 0x0E});  // je onto the ret
    if (o.thirdMode == Mode::OntoMode)
        third({0x84, 0xDB})  // test bl, bl
            ({0x74, 0x00});  // je onto the next mov
    if (o.thirdMode == Mode::Word) third({0x66, 0x41, 0xB9, 0x03, 0x00});          // mov r9w, 3
    else if (o.thirdMode == Mode::Zeroed) third({0x45, 0x33, 0xC9});               // xor r9d, r9d
    else if (o.thirdMode == Mode::WordXor) third({0x66, 0x45, 0x33, 0xC9});        // xor r9w, r9w
    else if (o.thirdMode == Mode::MemoryXor) third({0x45, 0x33, 0x09});            // xor r9d, [r9]
    else third({0x41, 0xB9, 0x03, 0x00, 0x00, 0x00});                              // mov r9d, 3
    if (o.thirdMode == Mode::Overwritten) third({0x45, 0x8B, 0xCE});               // mov r9d, r14d
    const std::size_t rejoin = third.Size();
    third({0x48, 0x8B, 0xCF})    // mov rcx, rdi
        ({0xE8}).Rel(g.setter);  // call the setter
    const std::size_t thirdReturn = third.Size();
    third({0xC3});  // ret
    if (o.thirdMode == Mode::Rejoined) {
        const auto back = static_cast<std::int8_t>(static_cast<std::ptrdiff_t>(rejoin) -
                                                   static_cast<std::ptrdiff_t>(third.Size() + 8));
        third({0x41, 0xB9, 0x01, 0x00, 0x00, 0x00})     // mov r9d, 1
            ({0xEB, static_cast<std::uint8_t>(back)});  // jmp back onto the mov rcx
    }
    if (o.thirdMode == Mode::Switched) third({0xFF, 0xE0});                 // jmp rax
    if (o.thirdMode == Mode::Undecodable) third({0xF3, 0x0F, 0xB8, 0xC1});  // popcnt eax, ecx
    g.modeThreeReturn = third.Place(img) + thirdReturn;
    using Walk = GameOptions::Walk;
    if (o.extraWalk != Walk::None) {
        Asm extra;
        if (o.extraWalk == Walk::JumpedInto)
            extra({0xEB, 0x05})                    // jmp over the next jmp
                ({0xE9, 0x0D, 0x00, 0x00, 0x00});  // jmp, off the walk, to the mov after the lookup
        extra({0x48, 0x8D, 0x15}).Rel(cursorCross)  // lea rdx, [rip+"CursorCross"]
            ({0xFF, 0x90}).U32(0x238)               // call [rax+0x238]
            ({0x48, 0x8B, 0xD0});                   // mov rdx, rax
        // jmp 0x100 on, past the end of the function
        if (o.extraWalk == Walk::Leaves) extra({0xE9, 0x00, 0x01, 0x00, 0x00});
        if (o.extraWalk == Walk::Back) extra({0xEB, 0xFE});                     // jmp onto itself
        if (o.extraWalk == Walk::Indirect) extra({0xFF, 0xE0});                 // jmp rax
        if (o.extraWalk == Walk::Undecodable) extra({0xF3, 0x0F, 0xB8, 0xC1});  // popcnt eax, ecx
        if (o.extraWalk == Walk::Long)
            for (int i = 0; i < 0x200; ++i) extra({0x90});  // nop
        if (o.extraWalk == Walk::TwoTested)
            extra({0x48, 0x85, 0xD0})                    // test rax, rdx
                ({0x0F, 0x84, 0x00, 0x04, 0x00, 0x00});  // je 0x400 on
        if (o.extraWalk == Walk::OtherTested)
            extra({0x48, 0x85, 0xDB})                    // test rbx, rbx
                ({0x0F, 0x84, 0x00, 0x04, 0x00, 0x00});  // je 0x400 on
        if (o.extraWalk == Walk::TestedThenCalled)
            extra({0x48, 0x8B, 0xD8})                   // mov rbx, rax
                ({0x48, 0x85, 0xDB})                    // test rbx, rbx
                ({0xFF, 0x50, 0x08})                    // call [rax+8]
                ({0x0F, 0x84, 0x00, 0x04, 0x00, 0x00})  // je 0x400 on
                ({0x48, 0x8B, 0xD3});                   // mov rdx, rbx
        if (o.extraWalk == Walk::Forked)
            extra({0x84, 0xDB})  // test bl, bl
                ({0x75, 0x01})   // jne over the ret
                ({0xC3});        // ret
        if (o.extraWalk == Walk::JumpedOver)
            extra({0xEB, 0x05})                    // jmp over the next jmp
                ({0xE9, 0x00, 0x04, 0x00, 0x00});  // jmp 0x400 on
        if (o.extraWalk == Walk::NullTaken)
            extra({0x48, 0x85, 0xC0})                    // test rax, rax
                ({0x0F, 0x84, 0x00, 0x04, 0x00, 0x00});  // je 0x400 on
        if (o.extraWalk == Walk::NullNotTaken)
            extra({0x48, 0x85, 0xC0})              // test rax, rax
                ({0x75, 0x05})                     // jne over the jmp
                ({0xE9, 0x00, 0x04, 0x00, 0x00});  // jmp 0x400 on
        extra({0x41, 0xB9, 0x03, 0x00, 0x00, 0x00})  // mov r9d, 3
            ({0x48, 0x8B, 0xCF})                     // mov rcx, rdi
            ({0xE8}).Rel(g.setter);                  // call the setter
        const std::size_t extraReturn = extra.Size();
        extra({0xC3});  // ret
        g.extraReturn = extra.Place(img) + extraReturn;
    }

    // The shooting expansion, type 4, which the actor's container at +0x280
    // hands back from its +0x70.
    const std::uintptr_t typeFour = img.Function({0xB0, 0x04,   // mov al, 4
                                                  0xC3});       // ret
    Rtti(img, "C_Exp@ns", {ret, typeFour, ret});
    const std::uintptr_t getter = Asm()({0xB2, 0x04})         // mov dl, 4
                                      ({0xFF, 0x50, 0x70})  // call [rax+0x70]
                                      ({0x3C, 0x04})        // cmp al, 4
                                      ({0xC3})              // ret
                                      .Place(img);
    // The queries the expansion asks its current state.
    const auto query = [&](std::uint32_t slot, std::uint8_t argument) {
        Asm q;
        q({0x48, 0x8B, 0x79, 0x50})  // mov rdi, [rcx+0x50]
            ({0x48, 0x8B, 0x07})     // mov rax, [rdi]
            ({0x48, 0x8B, 0xCF})     // mov rcx, rdi
            ({0xFF, 0x50, 0x28});    // call [rax+0x28]
        if (argument) q({0x48, 0x85, argument});  // test rdx, rax or test rax, rdx
        return q({0x48, 0x8B, 0x8F, 0x98, 0x00, 0x00, 0x00})  // mov rcx, [rdi+0x98]
            ({0x48, 0x8B, 0x01})                              // mov rax, [rcx]
            ({0xFF, 0x90}).U32(slot)                          // call [rax+slot]
            ({0xC3})                                          // ret
            .Place(img);
    };
    g.aimQuery = query(0x1C8, 0);
    g.reloadQuery = query(0x1C0, 0);
    for (int i = 0; i < 9 + o.rivalLoads; ++i) {
        Asm fetch;
        fetch({0x48, 0x8B, 0x8B}).U32(i < 9 ? 0x280 : 0x240)  // mov rcx, [rbx+0x280], or +0x240
            ({0xE8}).Rel(getter)                              // call the getter
            ({0xC3});                                         // ret
        if (i == 0 && o.broken == GameOptions::Broken::Fetch) fetch({0xF3, 0x0F, 0xB8, 0xC1});
        fetch.Place(img);
    }
    // The player's expansion fetched and asked each query, or the queries
    // called from code of their own.
    std::vector<std::uintptr_t> queries{g.aimQuery, g.reloadQuery};
    if (o.argumentQuery) queries.push_back(query(0x1D0, o.argumentQuery));
    for (const std::uintptr_t q : queries) {
        if (o.tiedQueries)
            Asm()({0x48, 0x8B, 0x8B}).U32(0x280)  // mov rcx, [rbx+0x280]
                ({0xE8}).Rel(getter)              // call the getter
                ({0x48, 0x8B, 0xC8})              // mov rcx, rax
                ({0xE8}).Rel(q)                   // call the query
                ({0xC3})                          // ret
                .Place(img);
        else
            Asm()({0x48, 0x8B, 0xCB})  // mov rcx, rbx
                ({0xE8}).Rel(q)        // call the query
                ({0xC3})               // ret
                .Place(img);
    }
    const std::uintptr_t no = img.Function({0x32, 0xC0,   // xor al, al
                                            0xC3});       // ret
    const std::uintptr_t yes = img.Function({0x8A, 0x81, 0x98, 0x00, 0x00, 0x00,  // mov al, [rcx+0x98]
                                             0xC3});                              // ret
    const auto state = [&](const char* name, std::uintptr_t at1C0, std::uintptr_t at1C8) {
        std::vector<std::uintptr_t> entries(0x3B, ret);
        entries[0x1C0 / 8] = at1C0;
        entries[0x1C8 / 8] = at1C8;
        entries[0x1D0 / 8] = no;
        return Rtti(img, name, entries);
    };
    const std::uintptr_t aiming = state("C_Aiming@ns", no, yes);
    img.PutQword(aiming + 0x1D0, yes);
    state("C_Reloading@ns", yes, no);
    if (o.bothStates) state("C_Both@ns", yes, yes);
    return g;
}

void WalkTests() {
    std::printf("walk\n");
    Image img;
    const std::uintptr_t global = img.Data(8);
    const std::uintptr_t x = img.Function({0xC3});
    Asm a;
    a({0x48, 0x8B, 0xD9})                             // mov rbx, rcx
        ({0x48, 0x8D, 0x93, 0x88, 0x02, 0x00, 0x00})  // lea rdx, [rbx+0x288]
        ({0x4C, 0x8B, 0x05}).Rel(global)              // mov r8, [rip+G]
        ({0x49, 0x83, 0xC0, 0x10})                    // add r8, 0x10
        ({0xE8}).Rel(x)                               // call x
        ({0x48, 0x8B, 0x43, 0x18})                    // mov rax, [rbx+0x18]
        ({0xB9, 0x07, 0x00, 0x00, 0x00})              // mov ecx, 7
        ({0x4C, 0x8D, 0x4C, 0x24, 0x20})              // lea r9, [rsp+0x20]
        ({0x48, 0x83, 0xC4, 0x28})                    // add rsp, 0x28
        ({0x5B})                                      // pop rbx
        ({0xC3})                                      // ret
        ({0x48, 0x8B, 0xD3});                         // mov rdx, rbx
    const std::size_t size = a.Size();
    const std::uintptr_t fn = a.Place(img);
    const std::vector<cry::Code> code = cry::ReadCode(img, img.module);
    const std::optional<std::vector<cry::Walked>> walked = cry::Walk(code, {fn, fn + size}, cry::EntryRegs());
    using Sym = cry::Sym;
    CHECK(walked && walked->size() == 12);
    if (walked && walked->size() == 12) {
        const std::vector<cry::Walked>& w = *walked;
        const Sym arg = cry::ArgSym(1);
        CHECK(w[1].before[3] == arg);
        CHECK(w[2].before[2] == arg.Plus(0x288));
        CHECK((w[3].before[8] == Sym{Sym::Root::GlobalLoad, Sym::Step::None, static_cast<std::int64_t>(global), 0}));
        CHECK((w[4].before[8] == Sym{Sym::Root::GlobalLoad, Sym::Step::Add, static_cast<std::int64_t>(global), 0x10}));
        // The call spoils rdx and r8 and keeps rbx.
        CHECK(!w[5].before[2].Known() && !w[5].before[8].Known() && w[5].before[3] == arg);
        CHECK(w[6].before[0] == arg.At(0x18));
        CHECK((w[7].before[1] == Sym{Sym::Root::Imm, Sym::Step::None, 7, 0}));
        CHECK((w[8].before[9] == Sym{Sym::Root::Stack, Sym::Step::None, 0x20, 0}));
        // Past the epilogue's pop, rbx still holds what the body gave it.
        CHECK(w[11].before[3] == arg);
        // One step only: a field of a field is unknown.
        CHECK(!arg.At(0x18).At(8).Known() && !arg.Plus(8).At(8).Known() && arg.Plus(0) == arg);
    }
    {
        // mov ax, 7 writes part of rax only, so rax is not known to hold 7; and
        // a part with a popcnt in it does not decode.
        Image other;
        const std::uintptr_t word = other.Function({0x66, 0xB8, 0x07, 0x00,  // mov ax, 7
                                                    0xC3});                  // ret
        const std::uintptr_t popcnt = other.Function({0xF3, 0x0F, 0xB8, 0xC1,  // popcnt eax, ecx
                                                      0xC3});                  // ret
        const std::vector<cry::Code> otherCode = cry::ReadCode(other, other.module);
        const auto moved = cry::Walk(otherCode, {word, word + 5}, cry::EntryRegs());
        CHECK(moved && moved->size() == 2 && !(*moved)[1].before[0].Known());
        CHECK(!cry::Walk(otherCode, {popcnt, popcnt + 5}, cry::EntryRegs()));
    }
    {
        // A reload of rdx before a jump inside the part is followed, the jump
        // forgets rdx and keeps rbx, and the epilogue's pop is not followed.
        Image other;
        const std::vector<std::uint8_t> body{0x48, 0x8B, 0xD9,              // mov rbx, rcx
                                             0x48, 0x8D, 0x53, 0x08,        // lea rdx, [rbx+8]
                                             0x48, 0x8B, 0x54, 0x24, 0x30,  // mov rdx, [rsp+0x30]
                                             0xEB, 0x00,                    // jmp +0
                                             0x48, 0x8B, 0xC2,              // mov rax, rdx
                                             0x48, 0x83, 0xC4, 0x28,        // add rsp, 0x28
                                             0x5B,                          // pop rbx
                                             0xC3};                         // ret
        const std::uintptr_t jumping = other.Function(body);
        const std::vector<cry::Code> otherCode = cry::ReadCode(other, other.module);
        const auto jumped = cry::Walk(otherCode, {jumping, jumping + body.size()}, cry::EntryRegs());
        CHECK(jumped && jumped->size() == 8);
        if (jumped && jumped->size() == 8) {
            const std::vector<cry::Walked>& w = *jumped;
            CHECK(!w[3].before[2].Known() && w[3].before[3] == cry::ArgSym(1));
            CHECK(!w[4].before[2].Known() && w[4].before[3] == cry::ArgSym(1));
            CHECK(w[7].before[3] == cry::ArgSym(1));
        }
    }
}

cry::profile::Profile GameProfile() {
    cry::profile::Profile p;
    p.hudCursor = cry::profile::HudCursorRecipe{{"CursorCross", "CombatCursorCross"}, {1, 2}, {"CursorCross"}};
    p.recipes["aiming"] = {"C_Exp@ns", "C_Aiming@ns"};
    p.recipes["reloading"] = {"C_Exp@ns", "C_Reloading@ns"};
    return p;
}

void GameDiscoveryTests() {
    std::printf("game discovery\n");
    using Step = cry::value::Step;
    {
        Image img;
        const GameShape s = BuildGame(img);
        const cry::Game g = cry::DiscoverGame(img, img.module, img, s.core, GameProfile());
        CHECK(cry::NamesContextTasks(img, img.module));
        CHECK(g.framework && g.framework->global == s.global && g.framework->vtable == s.frameworkVtable &&
              g.framework->getClientActor == 0x200 && g.framework->getClientEntity == 0x210u);
        if (!g.framework) std::printf("  why: %s\n", g.frameworkWhy.c_str());
        const std::uint32_t root = static_cast<std::uint32_t>(s.global - Image::kBase);
        const cry::value::Chain look{root,
                                     {{Step::Kind::VCall, 0x210, std::nullopt},
                                      {Step::Kind::VCall, 0x328, 0},
                                      {Step::Kind::VCall, 0x30, std::nullopt},
                                      {Step::Kind::Read, 0xD0, std::nullopt}}};
        CHECK((g.lookIk == cry::LookIk{look, static_cast<std::uint32_t>(s.prepare - Image::kBase),
                                       static_cast<std::uint32_t>(s.setTarget - Image::kBase), 0x20, 0x48}));
        if (!g.lookIk) std::printf("  why: %s\n", g.lookIkWhy.c_str());
        // The slots are read, not assumed: Prepare at +0x28 and SetTarget at +0x50.
        Image moved;
        const GameShape m = BuildGame(moved, {.prepareSlot = 0x28, .setTargetSlot = 0x50});
        const cry::Game mg = cry::DiscoverGame(moved, moved.module, moved, m.core, GameProfile());
        CHECK(mg.lookIk && mg.lookIk->prepareSlot == 0x28 && mg.lookIk->setTargetSlot == 0x50 &&
              mg.lookIk->prepare == m.prepare - Image::kBase && mg.lookIk->setTarget == m.setTarget - Image::kBase);
        // Prepare after SetTarget is refused.
        Image late;
        const GameShape l = BuildGame(late, {.prepareSlot = 0x60, .setTargetSlot = 0x20});
        const cry::Game lg = cry::DiscoverGame(late, late.module, late, l.core, GameProfile());
        CHECK(!lg.lookIk && lg.lookIkWhy.find("0 of CPoseBlenderLook's vtable entries ahead of SetTarget") != std::string::npos);
        CHECK(g.hudCursor.has_value());
        if (g.hudCursor) {
            CHECK(g.hudCursor->setter == s.setter - Image::kBase);
            CHECK(g.hudCursor->returns.size() == 2 && g.hudCursor->returns[0] == s.returns[0] - Image::kBase &&
                  g.hudCursor->returns[1] == s.returns[1] - Image::kBase);
            CHECK(g.hudCursor->dots == std::vector<std::uint32_t>{static_cast<std::uint32_t>(s.returns[0] - Image::kBase)});
            CHECK(g.hudCursor->renderer == s.renderer - Image::kBase && g.hudCursor->widthSlot == 0x238 &&
                  g.hudCursor->heightSlot == 0x230);
        } else {
            std::printf("  why: %s\n", g.hudCursorWhy.c_str());
        }
        CHECK((g.values.count("paused") && g.values.at("paused") == cry::value::Chain{root, {{Step::Kind::VCall, 0x78, std::nullopt}}}));
        CHECK((g.values.count("dead") &&
               g.values.at("dead") == cry::value::Chain{root,
                                                        {{Step::Kind::VCall, 0x200, std::nullopt},
                                                         {Step::Kind::VCall, 0x130, std::nullopt}}}));
        CHECK((g.values.count("cutscene") &&
               g.values.at("cutscene") == cry::value::Chain{root,
                                                            {{Step::Kind::VCall, 0xE8, std::nullopt},
                                                             {Step::Kind::VCall, 0x98, std::nullopt}}}));
        const auto shooting = [&](std::uintptr_t query) {
            return cry::value::Chain{root,
                                     {{Step::Kind::VCall, 0x200, std::nullopt},
                                      {Step::Kind::Read, 0x280, std::nullopt},
                                      {Step::Kind::VCall, 0x70, 4},
                                      {Step::Kind::Call, static_cast<std::uint32_t>(query - Image::kBase), std::nullopt}}};
        };
        CHECK(g.values.count("aiming") && g.values.at("aiming") == shooting(s.aimQuery));
        Step health{Step::Kind::VCall, 0xC0, std::nullopt};
        health.int32 = true;
        CHECK((g.values.count("health") &&
               g.values.at("health") == cry::value::Chain{root, {{Step::Kind::VCall, 0x200, std::nullopt}, health}}));
        Step itemSystem{Step::Kind::VCall, 0xB0, std::nullopt}, item{Step::Kind::VCall, 0x78, std::nullopt};
        itemSystem.on = std::uint8_t{0};
        item.argOf = std::uint8_t{3};
        CHECK((g.values.count("weapon_zoomed") &&
               g.values.at("weapon_zoomed") == cry::value::Chain{root,
                                                          {{Step::Kind::VCall, 0x200, std::nullopt},
                                                           {Step::Kind::VCall, 0xA8, std::nullopt},
                                                           {Step::Kind::VCall, 0x128, std::nullopt},
                                                           itemSystem,
                                                           item,
                                                           {Step::Kind::VCall, 0x1F8, std::nullopt},
                                                           {Step::Kind::VCall, 0x188, std::nullopt}}}));
        CHECK(g.values.count("reloading") && g.values.at("reloading") == shooting(s.reloadQuery));
        CHECK(g.missing.empty());
        for (const auto& [name, why] : g.missing) std::printf("  %s: %s\n", name.c_str(), why.c_str());
    }
    {
        // Nothing of the game's: every finding is refused with its reason.
        Image img;
        const cry::Discovery core = CameraCore(img);
        const cry::Game g = cry::DiscoverGame(img, img.module, img, core, GameProfile());
        CHECK(!cry::NamesContextTasks(img, img.module));
        CHECK(!g.framework && g.frameworkWhy.find("InitView.ClientActor") != std::string::npos);
        CHECK(!g.lookIk && g.lookIkWhy == "the framework was not found");
        CHECK(!g.hudCursor && g.hudCursorWhy.find("0 functions") != std::string::npos);
        CHECK(g.values.empty() && g.missing.size() == 7 && g.missing.at("health") == "the framework was not found" &&
              g.missing.at("weapon_zoomed") == "the framework was not found" && g.missing.at("aiming") == "the framework was not found" &&
              g.missing.at("cutscene") == "the framework was not found" && g.missing.at("dead") == "the framework was not found");
    }
    {
        // A health node that stores the slot's result as a float, and a zoom
        // node whose item system slot is no getter on the framework.
        Image img;
        const GameShape d = BuildGame(img, {.healthFloat = true, .itemSystemGetter = false});
        const cry::Game g = cry::DiscoverGame(img, img.module, img, d.core, GameProfile());
        CHECK(!g.values.count("health") && g.missing.count("health") &&
              g.missing.at("health").find("0 slots are what the actor health flow nodes ask") != std::string::npos);
        CHECK(!g.values.count("weapon_zoomed") && g.missing.count("weapon_zoomed") &&
              g.missing.at("weapon_zoomed").find("slot 0xb0, which the zoom node takes the item system through, is not a getter") !=
                  std::string::npos);
    }
    {
        // A zoom node that asks the entity it was handed for the item system.
        Image img;
        const GameShape d = BuildGame(img, {.itemSystemOffGame = false});
        const cry::Game g = cry::DiscoverGame(img, img.module, img, d.core, GameProfile());
        CHECK(g.values.count("health"));
        CHECK(!g.values.count("weapon_zoomed") && g.missing.count("weapon_zoomed") &&
              g.missing.at("weapon_zoomed").find("0 ways the weapon zoom node asks") != std::string::npos);
    }
    {
        Image img;
        const GameShape d = BuildGame(img, {.deadDirect = true});
        const cry::Game g = cry::DiscoverGame(img, img.module, img, d.core, GameProfile());
        CHECK((g.values.count("dead") &&
               g.values.at("dead") ==
                   cry::value::Chain{static_cast<std::uint32_t>(d.global - Image::kBase),
                                     {{Step::Kind::VCall, 0x200, std::nullopt},
                                      {Step::Kind::Call, static_cast<std::uint32_t>(d.isDead - Image::kBase), std::nullopt}}}));
        if (!g.values.count("dead") && g.missing.count("dead")) std::printf("  why: %s\n", g.missing.at("dead").c_str());
    }
    {
        Image img;
        const GameShape d = BuildGame(img, {.deadDirect = true, .deadOtherThis = true, .twoPlaying = true});
        const cry::Game g = cry::DiscoverGame(img, img.module, img, d.core, GameProfile());
        CHECK(!g.values.count("dead") && g.missing.count("dead") &&
              g.missing.at("dead").find("0 ways the CFlowPlayerIsDead@entitymodule@wh node asks") != std::string::npos);
        CHECK(!g.values.count("cutscene") && g.missing.count("cutscene") &&
              g.missing.at("cutscene").find("2 CViewSystem vtable entries are shaped as IsPlayingCutScene") !=
                  std::string::npos);
    }
    {
        Image img;
        const GameShape s = BuildGame(img, {.secondGlobal = true});
        const cry::Game g = cry::DiscoverGame(img, img.module, img, s.core, GameProfile());
        CHECK(!g.framework && g.frameworkWhy.find("2 framework globals") != std::string::npos);
    }
    {
        // GetCharacter by a vote with a clear margin, never by the larger count alone.
        Image img;
        const GameShape s = BuildGame(img, {.characterCalls = 9, .rivalCalls = 5});
        const cry::Game g = cry::DiscoverGame(img, img.module, img, s.core, GameProfile());
        CHECK(!g.lookIk && g.lookIkWhy.find("no entity slot is clearly GetCharacter (9 calls") != std::string::npos);
        CHECK(g.framework && g.values.count("aiming"));
    }
    {
        cry::profile::Profile p = GameProfile();
        p.headLook = false;
        Image img;
        const GameShape s = BuildGame(img);
        const cry::Game g = cry::DiscoverGame(img, img.module, img, s.core, p);
        CHECK(!g.lookIk && g.lookIkWhy == "the profile's [head] look is off");
    }
    {
        Image img;
        const GameShape s = BuildGame(img, {.secondSetter = true});
        const cry::Game g = cry::DiscoverGame(img, img.module, img, s.core, GameProfile());
        CHECK(!g.hudCursor && g.hudCursorWhy.find("2 functions are handed a HUD cursor element") != std::string::npos);
    }
    {
        cry::profile::Profile p = GameProfile();
        p.recipes["both"] = {"C_Exp@ns", "C_Both@ns"};
        p.recipes["nothing"] = {"C_Exp@ns", "C_Nothing@ns"};
        Image img;
        const GameShape s = BuildGame(img, {.bothStates = true});
        const cry::Game g = cry::DiscoverGame(img, img.module, img, s.core, p);
        CHECK(g.missing.count("both") &&
              g.missing.at("both").find("2 state queries called alongside the C_Exp@ns getter are answered by C_Both@ns") !=
                  std::string::npos);
        CHECK(g.missing.count("nothing") && g.missing.at("nothing").find("0 RTTI type descriptors named .?AVC_Nothing@ns@@") !=
                                                 std::string::npos);
        CHECK(g.values.count("aiming") && g.values.count("reloading"));
    }
    {
        // Every crosshair mode: the third CursorCross call too.
        cry::profile::Profile p = GameProfile();
        p.hudCursor->modes = {1, 2, 3};
        Image img;
        const GameShape s = BuildGame(img);
        const cry::Game g = cry::DiscoverGame(img, img.module, img, s.core, p);
        CHECK(g.hudCursor && g.hudCursor->returns.size() == 3 &&
              g.hudCursor->returns[2] == s.modeThreeReturn - Image::kBase);
        p.hudCursor->modes = {7};
        const cry::Game none = cry::DiscoverGame(img, img.module, img, s.core, p);
        CHECK(!none.hudCursor && none.hudCursorWhy == "none of the 3 cursor setter calls passes a mode [hud_cursor] names");
    }
    const auto refused = [](const GameOptions& o) {
        Image img;
        const GameShape s = BuildGame(img, o);
        return cry::DiscoverGame(img, img.module, img, s.core, GameProfile());
    };
    const auto says = [](const std::string& why, const char* part) {
        if (why.find(part) != std::string::npos) return true;
        std::printf("  said: %s\n", why.c_str());
        return false;
    };
    {
        const cry::Game g = refused({.frameworkCtor = false});
        CHECK(!g.framework && says(g.frameworkWhy, "0 vtables stored by a function that stores itself in the framework global"));
        CHECK(g.missing.count("paused") && g.missing.at("paused") == "the framework was not found");
    }
    {
        const cry::Game g = refused({.negatePaused = false});
        CHECK(g.missing.count("paused") &&
              says(g.missing.at("paused"), "the \"in game\" conditions do not make two framework calls and negate one"));
        CHECK(g.values.count("aiming") && g.lookIk);
    }
    {
        const cry::Game g = refused({.nameInGame = false});
        CHECK(g.missing.count("paused") &&
              says(g.missing.at("paused"), "no condition is registered as \"in game\", and 0 framework slots are called"));
    }
    {
        // No "in game" condition: the entry after the one the "PauseGame"
        // bind calls, when it tests the flag that one compares.
        Image img;
        const GameShape s = BuildGame(img, {.nameInGame = false, .pauseBind = true});
        const cry::Game g = cry::DiscoverGame(img, img.module, img, s.core, GameProfile());
        const std::uint32_t root = static_cast<std::uint32_t>(s.global - Image::kBase);
        using Step = cry::value::Step;
        CHECK((g.values.count("paused") && g.values.at("paused") == cry::value::Chain{root, {{Step::Kind::VCall, 0x70, std::nullopt}}}));
        if (g.missing.count("paused")) std::printf("  why: %s\n", g.missing.at("paused").c_str());
    }
    {
        const cry::Game g = refused({.nameInGame = false, .pauseBind = true, .pausedFlag = 0x09});
        CHECK(g.missing.count("paused") &&
              says(g.missing.at("paused"), "does not first test the flag PauseGame compares"));
    }
    {
        Image img;
        const GameShape s = BuildGame(img, {.crysisPlaying = true});
        const cry::Game g = cry::DiscoverGame(img, img.module, img, s.core, GameProfile());
        const std::uint32_t root = static_cast<std::uint32_t>(s.global - Image::kBase);
        using Step = cry::value::Step;
        CHECK((g.values.count("cutscene") &&
               g.values.at("cutscene") == cry::value::Chain{root,
                                                            {{Step::Kind::VCall, 0xE8, std::nullopt},
                                                             {Step::Kind::VCall, 0x98, std::nullopt}}}));
        if (g.missing.count("cutscene")) std::printf("  why: %s\n", g.missing.at("cutscene").c_str());
    }
    {
        // The framework stands without GetClientEntity; the look does not.
        Image img;
        const GameShape s = BuildGame(img, {.noClientEntity = true});
        const cry::Game g = cry::DiscoverGame(img, img.module, img, s.core, GameProfile());
        CHECK(g.framework && !g.framework->getClientEntity && g.values.count("dead"));
        CHECK(!g.lookIk && says(g.lookIkWhy, "the framework's GetClientEntity was not found (0 framework vtable entries"));
    }
    {
        const cry::Game g = refused({.blenderRtti = false});
        CHECK(!g.lookIk && says(g.lookIkWhy, "0 RTTI type descriptors named .?AVCPoseBlenderLook@@"));
    }
    {
        // A width and height stored as they came, not halved, are no centre.
        const cry::Game g = refused({.halveCentre = false});
        CHECK(!g.hudCursor && says(g.hudCursorWhy, "0 renderer globals and getter pairs give the HUD's centre"));
    }
    using Broken = GameOptions::Broken;
    {
        const cry::Game g = refused({.broken = Broken::Framework});
        CHECK(!g.framework && says(g.frameworkWhy, "the function storing to the framework global at RVA") &&
              says(g.frameworkWhy, "does not decode"));
    }
    for (const Broken broken : {Broken::InGameName, Broken::Condition}) {
        const cry::Game g = refused({.broken = broken});
        CHECK(g.missing.count("paused") &&
              says(g.missing.at("paused"), broken == Broken::InGameName ? "the function naming \"in game\" at RVA"
                                                                         : "the condition at RVA") &&
              says(g.missing.at("paused"), "does not decode"));
    }
    for (const Broken broken : {Broken::Character, Broken::Blender}) {
        const cry::Game g = refused({.broken = broken});
        CHECK(!g.lookIk &&
              says(g.lookIkWhy, broken == Broken::Character ? "the CCharInstance constructor at RVA"
                                                            : "the function naming AnimationPoseModifier_PoseBlenderLook at RVA") &&
              says(g.lookIkWhy, "does not decode"));
    }
    {
        const cry::Game g = refused({.broken = Broken::Fetch});
        CHECK(g.missing.count("aiming") && says(g.missing.at("aiming"), "the expansion getter's caller at RVA") &&
              says(g.missing.at("aiming"), "does not decode"));
    }
    using Mode = GameOptions::Mode;
    for (const Mode mode :
         {Mode::Overwritten, Mode::Branched, Mode::Switched, Mode::Word, Mode::WordXor, Mode::MemoryXor}) {
        const cry::Game g = refused({.thirdMode = mode});
        CHECK(!g.hudCursor && says(g.hudCursorWhy, "passes a mode that is not a constant"));
    }
    {
        // Code past the call jumping back in could hand the setter another element.
        const cry::Game g = refused({.thirdMode = Mode::Rejoined});
        CHECK(!g.hudCursor && says(g.hudCursorWhy, "is jumped towards from RVA"));
    }
    {
        const cry::Game g = refused({.thirdMode = Mode::Undecodable});
        CHECK(!g.hudCursor && says(g.hudCursorWhy, "the function holding the cursor setter call at RVA") &&
              says(g.hudCursorWhy, "does not decode"));
    }
    {
        // Mode 0 is a constant like any other.
        cry::profile::Profile p = GameProfile();
        p.hudCursor->modes = {0, 1};
        Image img;
        const GameShape s = BuildGame(img, {.thirdMode = Mode::Zeroed});
        const cry::Game g = cry::DiscoverGame(img, img.module, img, s.core, p);
        CHECK(g.hudCursor && g.hudCursor->returns.size() == 2 &&
              (g.hudCursor->returns[0] == s.modeThreeReturn - Image::kBase ||
               g.hudCursor->returns[1] == s.modeThreeReturn - Image::kBase));
        if (!g.hudCursor) std::printf("  why: %s\n", g.hudCursorWhy.c_str());
    }
    for (const Mode mode : {Mode::Guarded, Mode::OntoMode}) {
        // A jump that lands past the call, or on the mode's own move, leaves
        // the mode a constant.
        cry::profile::Profile p = GameProfile();
        p.hudCursor->modes = {1, 2, 3};
        Image img;
        const GameShape s = BuildGame(img, {.thirdMode = mode});
        const cry::Game g = cry::DiscoverGame(img, img.module, img, s.core, p);
        CHECK(g.hudCursor && g.hudCursor->returns.size() == 3 &&
              std::count(g.hudCursor->returns.begin(), g.hudCursor->returns.end(), s.modeThreeReturn - Image::kBase) == 1);
        if (!g.hudCursor) std::printf("  why: %s\n", g.hudCursorWhy.c_str());
    }
    {
        using Walk = GameOptions::Walk;
        const cry::Game back = refused({.extraWalk = Walk::Back});
        CHECK(!back.hudCursor && says(back.hudCursorWhy, "reaches a jump back at RVA"));
        const cry::Game indirect = refused({.extraWalk = Walk::Indirect});
        CHECK(!indirect.hudCursor && says(indirect.hudCursorWhy, "reaches a jump through a register at RVA"));
        const cry::Game long_ = refused({.extraWalk = Walk::Long});
        CHECK(!long_.hudCursor && says(long_.hudCursorWhy, "finds no setter call within 0x200 bytes"));
        const cry::Game undecodable = refused({.extraWalk = Walk::Undecodable});
        CHECK(!undecodable.hudCursor && says(undecodable.hudCursorWhy, "the walk from the element name taken at RVA") &&
              says(undecodable.hudCursorWhy, "does not decode at RVA"));
        for (const Walk walk : {Walk::TwoTested, Walk::OtherTested, Walk::TestedThenCalled}) {
            const cry::Game g = refused({.extraWalk = walk});
            CHECK(!g.hudCursor && says(g.hudCursorWhy, "finds no setter call within 0x200 bytes"));
        }
        const cry::Game leaves = refused({.extraWalk = Walk::Leaves});
        CHECK(!leaves.hudCursor && says(leaves.hudCursorWhy, "leaves its function at RVA"));
        const cry::Game into = refused({.extraWalk = Walk::JumpedInto});
        CHECK(!into.hudCursor && says(into.hudCursorWhy, "is jumped towards from RVA") &&
              says(into.hudCursorWhy, ", off the walk from the element name taken at RVA"));
        // A setter call on the taken side of a branch is found, and so is one
        // past a branch whose other side the lookup's result being null takes
        // out of the walk's length.
        for (const Walk walk : {Walk::Forked, Walk::JumpedOver, Walk::NullTaken, Walk::NullNotTaken}) {
            cry::profile::Profile p = GameProfile();
            p.hudCursor->modes = {1, 2, 3};
            Image img;
            const GameShape s = BuildGame(img, {.extraWalk = walk});
            const cry::Game g = cry::DiscoverGame(img, img.module, img, s.core, p);
            CHECK(g.hudCursor && g.hudCursor->returns.size() == 4 &&
                  std::count(g.hudCursor->returns.begin(), g.hudCursor->returns.end(), s.extraReturn - Image::kBase) == 1);
            if (!g.hudCursor) std::printf("  why: %s\n", g.hudCursorWhy.c_str());
        }
    }
    {
        const cry::Game shifted = refused({.shiftWidth = true});
        CHECK(!shifted.hudCursor && says(shifted.hudCursorWhy, "0 renderer globals"));
        using Clobber = GameOptions::Clobber;
        for (const Clobber clobber : {Clobber::Overlap, Clobber::Inside, Clobber::Indexed, Clobber::Repeated, Clobber::Called}) {
            const cry::Game g = refused({.clobber = clobber});
            CHECK(!g.hudCursor && says(g.hudCursorWhy, "0 renderer globals"));
        }
        const cry::Game beside = refused({.clobber = Clobber::Beside});
        CHECK(beside.hudCursor && beside.hudCursor->widthSlot == 0x238 && beside.hudCursor->heightSlot == 0x230);
    }
    for (const std::uint8_t modrm : {std::uint8_t{0xD0}, std::uint8_t{0xC2}}) {
        // A query that hands on an argument is not one, so aiming is still the one query.
        const cry::Game g = refused({.argumentQuery = modrm});
        CHECK(g.values.count("aiming") && g.values.count("reloading"));
        if (g.missing.count("aiming")) std::printf("  said: %s\n", g.missing.at("aiming").c_str());
    }
    {
        // The vtable stored last before the global, not one stored before it or after.
        Image img;
        const GameShape s = BuildGame(img, {.otherVtables = true});
        const cry::Game g = cry::DiscoverGame(img, img.module, img, s.core, GameProfile());
        CHECK(g.framework && g.framework->vtable == s.frameworkVtable && g.framework->getClientEntity == 0x210u);
        if (!g.framework) std::printf("  why: %s\n", g.frameworkWhy.c_str());
    }
    {
        const cry::Game g = refused({.characterCalls = 7, .rivalCalls = 0});
        CHECK(!g.lookIk && says(g.lookIkWhy, "(7 calls through the most used, 0 through the next)"));
    }
    {
        const cry::Game g = refused({.rivalLoads = 6});
        CHECK(g.missing.count("aiming") &&
              says(g.missing.at("aiming"), "no field is clearly where the expansion getter's callers load the container "
                                           "from (11 loads of the most used, 6 of the next)"));
        CHECK(g.missing.count("reloading") && g.missing.at("reloading") == g.missing.at("aiming"));
    }
    {
        const cry::Game g = refused({.tiedQueries = false});
        CHECK(g.missing.count("aiming") && says(g.missing.at("aiming"), "0 state queries called alongside the C_Exp@ns getter"));
    }
}

struct PassShape {
    cry::Discovery core;
    std::uintptr_t builder = 0, renderingCamera = 0, cullPrep = 0, magnetismTest = 0;
};

struct PassOptions {
    // CCamera::operator= also takes the address of a field past the last it stores.
    bool assignLeaPast = false;
    // A second global filled from the pass's camera, the straight way.
    bool secondRenderingCamera = false;
    // A second function loading both magnetism boxes.
    bool secondMagnetismTest = false;
    // CCamera::operator= jumping, branching past its ret, copying a block or
    // handing the camera to a call.
    enum class Assign {
        Straight, JumpsOn, JumpsBack, BranchesBefore, BranchesPast, Copies, HandsOn, HandsOnRdx, Added, LeaSelf,
        Indexed, Reloaded
    } assign = Assign::Straight;
    // A second global filled from the pass's camera by code with no unwind entry.
    bool looseRenderingCamera = false;
    // A thunk with no unwind entry copying a camera into its this + 0x288.
    bool looseThunk = false;
    // A part chained to a function copying into: an object it loads; a field
    // of one, which the walk does not follow; or what rcx held when the
    // function branched. Its function takes a global's address or does not.
    enum class Chained { None, Loaded, Field, Carried } chained = Chained::None;
    bool chainedTakesGlobal = false;
    // Code with no unwind entry: lea rax, global; mov rcx, rax; jmp.
    bool looseThroughRax = false;
};

// The render pass shapes discovery reads, written by hand from what the pass
// finders read, with offsets seen in Kingdom Come: Deliverance: the view camera at +0x288 of
// CSystem, the pass's camera at +0x18 of the pass info, the magnetism
// variables at +0x144 and +0x148 and their boxes at +0x244 and +0x258.
PassShape BuildPass(Image& img, const PassOptions& o = {}) {
    PassShape s;
    s.core.viewCamera = 0x288;
    s.core.getViewCameraSlot = 0x3A0;

    Asm assign;
    assign({0x48, 0x8B, 0x02})                         // mov rax, [rdx]
        ({0x48, 0x89, 0x01})                           // mov [rcx], rax
        ({0xF2, 0x0F, 0x10, 0x42, 0x08})               // movsd xmm0, [rdx+8]
        ({0xF2, 0x0F, 0x11, 0x41, 0x08})               // movsd [rcx+8], xmm0
        ({0x0F, 0x10, 0x42, 0x10})                     // movups xmm0, [rdx+0x10]
        ({0x0F, 0x11, 0x81, 0x50, 0x02, 0x00, 0x00});  // movups [rcx+0x250], xmm0
    if (o.assignLeaPast) assign({0x48, 0x8D, 0x81, 0x00, 0x03, 0x00, 0x00});  // lea rax, [rcx+0x300]
    using Assign = PassOptions::Assign;
    // jmp over a store at +0x2F8, which still counts
    if (o.assign == Assign::JumpsOn)
        assign({
            0xEB, 0x07,                               // jmp +7
            0x48, 0x89, 0x81, 0xF8, 0x02, 0x00, 0x00,  // mov [rcx+0x2F8], rax
        });
    // jmp onto itself
    if (o.assign == Assign::JumpsBack) assign({0xEB, 0xFE});
    // je 0x80 back, before the start
    if (o.assign == Assign::BranchesBefore) assign({0x74, 0x80});
    // rcx handed on in rdx to a call
    if (o.assign == Assign::HandsOnRdx)
        assign({
                   0x48, 0x8B, 0xD1,  // mov rdx, rcx
                   0x33, 0xC9,        // xor ecx, ecx
                   0xE8,              // call
               })
            .Rel(img.Function({0xC3}));
    // add rcx, 0x100
    if (o.assign == Assign::Added) assign({0x48, 0x81, 0xC1, 0x00, 0x01, 0x00, 0x00});
    // lea rcx, [rcx+0x100]
    if (o.assign == Assign::LeaSelf) assign({0x48, 0x8D, 0x89, 0x00, 0x01, 0x00, 0x00});
    // mov [rcx+rax*8+0x10], rdx
    if (o.assign == Assign::Indexed) assign({0x48, 0x89, 0x54, 0xC1, 0x10});
    // a store into what the camera points to
    if (o.assign == Assign::Reloaded)
        assign({0x48, 0x8B, 0x09})                         // mov rcx, [rcx]
            ({0x48, 0x89, 0x81, 0x00, 0x04, 0x00, 0x00});  // mov [rcx+0x400], rax
    if (o.assign == Assign::BranchesPast)
        assign({0x74, 0x01})                               // je over the ret
            ({0xC3})                                       // ret
            ({0x48, 0x89, 0x81, 0xF8, 0x02, 0x00, 0x00});  // mov [rcx+0x2F8], rax
    // rep movsq
    if (o.assign == Assign::Copies) assign({0xF3, 0x48, 0xA5});
    // call the copy of the first field, handed the camera
    if (o.assign == Assign::HandsOn) assign({0xE8}).Rel(img.Function({0xC3}));
    const std::uintptr_t assignAt = assign({0xC3}).Place(img);
    s.core.setViewCamera = Asm()({0x48, 0x81, 0xC1, 0x88, 0x02, 0x00, 0x00})  // add rcx, 0x288
                               ({0xE9}).Rel(assignAt)                        // jmp the assignment
                               .Place(img);

    // The pass info builder hands its own pass info and camera on to SetCamera,
    // which keeps the camera it is handed back at +0x18.
    const std::uintptr_t setCamera = Asm()({0x48, 0x8B, 0xD9})        // mov rbx, rcx
                                         ({0x48, 0x8B, 0xCA})        // mov rcx, rdx
                                         ({0x48, 0x8B, 0x02})        // mov rax, [rdx]
                                         ({0xFF, 0x50, 0x10})        // call [rax+0x10]
                                         ({0x48, 0x89, 0x43, 0x18})  // mov [rbx+0x18], rax
                                         ({0xC3})                    // ret
                                         .Place(img);
    s.builder = Asm()({0xE8}).Rel(setCamera)  // call SetCamera
                    ({0xC3})                  // ret
                    .Place(img);
    // ISystem::Render: the pass info built in a stack slot from this+0x288.
    s.core.render = Asm()({0x48, 0x8B, 0xD9})                         // mov rbx, rcx
                        ({0x48, 0x8D, 0x93, 0x88, 0x02, 0x00, 0x00})  // lea rdx, [rbx+0x288]
                        ({0x48, 0x8D, 0x4C, 0x24, 0x20})              // lea rcx, [rsp+0x20]
                        ({0xE8}).Rel(s.builder)                       // call the builder
                        ({0x48, 0x8D, 0x93, 0x88, 0x02, 0x00, 0x00})  // lea rdx, [rbx+0x288]
                        ({0x48, 0x8B, 0xCB})                          // mov rcx, rbx
                        ({0xE8}).Rel(setCamera)                       // call SetCamera
                        ({0xC3})                                      // ret
                        .Place(img);

    // The rendering camera, filled by a function handed the pass's camera.
    s.renderingCamera = img.Data(0x260);
    const std::uintptr_t fill = Asm()({0x48, 0x8B, 0xD1})                        // mov rdx, rcx
                                    ({0x48, 0x8D, 0x0D}).Rel(s.renderingCamera)  // lea rcx, [rip+the rendering camera]
                                    ({0xE9}).Rel(assignAt)                       // jmp CCamera::operator=
                                    .Place(img);
    Asm()({0x48, 0x8B, 0x49, 0x18})  // mov rcx, [rcx+0x18]
        ({0xE8}).Rel(fill)           // call the fill
        ({0xC3})                     // ret
        .Place(img);
    // Copies from other cameras into other globals are not it.
    Asm()({0x48, 0x8D, 0x0D}).Rel(img.Data(0x260))  // lea rcx, [rip+another global]
        ({0xE9}).Rel(assignAt)                      // jmp CCamera::operator=
        .Place(img);
    if (o.secondRenderingCamera)
        Asm()({0x48, 0x8B, 0x51, 0x18})                 // mov rdx, [rcx+0x18]
            ({0x48, 0x8D, 0x0D}).Rel(img.Data(0x260))   // lea rcx, [rip+another global]
            ({0xE9}).Rel(assignAt)                      // jmp CCamera::operator=
            .Place(img);
    if (o.looseRenderingCamera) {
        const std::uintptr_t at = img.Loose(16);
        std::vector<std::uint8_t> b{0x48, 0x8B, 0x51, 0x18,  // mov rdx, [rcx+0x18]
                                    0x48, 0x8D, 0x0D};       // lea rcx, [rip+another global]
        Append32(b, Rel(at + 7, img.Data(0x260)));
        b.push_back(0xE9);  // jmp CCamera::operator=
        Append32(b, Rel(at + 12, assignAt));
        img.Put(at, b);
    }
    if (o.looseThunk) {
        const std::uintptr_t at = img.Loose(16);
        std::vector<std::uint8_t> b{0x48, 0x81, 0xC1, 0x88, 0x02, 0x00, 0x00,  // add rcx, 0x288
                                    0xE9};                                     // jmp CCamera::operator=
        Append32(b, Rel(at + 8, assignAt));
        img.Put(at, b);
    }
    if (o.looseThroughRax) {
        const std::uintptr_t at = img.Loose(16);
        std::vector<std::uint8_t> b{0x48, 0x8D, 0x05};  // lea rax, [rip+another global]
        Append32(b, Rel(at + 3, img.Data(0x260)));
        b.insert(b.end(), {0x48, 0x8B, 0xC8,  // mov rcx, rax
                           0xE9});            // jmp CCamera::operator=
        Append32(b, Rel(at + 11, assignAt));
        img.Put(at, b);
    }
    using Chained = PassOptions::Chained;
    if (o.chained != Chained::None) {
        // Field is the shape seen in Kingdom Come. The function's head part
        // leas a writable global into rax, or is a bare ret.
        Asm part;
        if (o.chained != Chained::Carried) part({0x48, 0x8B, 0x0F});                         // mov rcx, [rdi]
        if (o.chained == Chained::Field) part({0x48, 0x8D, 0x91, 0xB8, 0x01, 0x00, 0x00});   // lea rdx, [rcx+0x1B8]
        if (o.chained != Chained::Loaded) part({0x48, 0x81, 0xC1, 0x18, 0x04, 0x00, 0x00});  // add rcx, 0x418
        part({0xE8}).Rel(assignAt)  // call CCamera::operator=
            ({0xC3});               // ret
        const std::uintptr_t head = o.chainedTakesGlobal ? Asm()({0x48, 0x8D, 0x05}).Rel(img.Data(8))  // lea rax, [rip+a global]
                                                               ({0xC3})                                // ret
                                                               .Place(img)
                                                         : img.Function({0xC3});  // ret
        img.Chain(part.Place(img), head);
    }

    // RenderWorld hands RenderScene its this and pass info; RenderScene reads
    // the pass's camera first, and in a part of its own hands the cull buffer
    // global and that camera to the prep.
    s.cullPrep = img.Function({0xC3});
    const std::uintptr_t cullBuffer = img.Data(8);
    const std::uintptr_t cold = img.Reserve(0x20);
    const std::uintptr_t scene = Asm()({0x49, 0x8B, 0xD8})        // mov rbx, r8
                                     ({0x49, 0x8B, 0x40, 0x18})  // mov rax, [r8+0x18]
                                     ({0x0F, 0x84}).Rel(cold)    // je the cold part
                                     ({0xC3})                    // ret
                                     .Place(img);
    std::vector<std::uint8_t> coldBody{0x48, 0x8B, 0x0D, 0,    0,    0,    0,     // mov rcx, [rip+the cull buffer]
                                       0x48, 0x81, 0xC1, 0x00, 0x01, 0x00, 0x00,  // add rcx, 0x100
                                       0x48, 0x8B, 0x53, 0x18,                    // mov rdx, [rbx+0x18]
                                       0xE8, 0,    0,    0,    0,                 // call the prep
                                       0xC3};                                     // ret
    const std::uint32_t buffer = Rel(cold + 3, cullBuffer), prep = Rel(cold + 19, s.cullPrep);
    std::memcpy(coldBody.data() + 3, &buffer, 4);
    std::memcpy(coldBody.data() + 19, &prep, 4);
    img.Put(cold, coldBody);
    img.Chain(cold, scene);
    const std::uintptr_t other = img.Function({0x48, 0x8B, 0x01,   // mov rax, [rcx]
                                               0xC3});             // ret
    Asm()({0x48, 0x8B, 0xD9})                                // mov rbx, rcx
        ({0x49, 0x8B, 0xF8})                                 // mov rdi, r8
        ({0x48, 0x8D, 0x15}).Rel(img.String("RenderWorld"))  // lea rdx, [rip+"RenderWorld"]
        ({0xE8}).Rel(other)                                  // call another function
        ({0x48, 0x8B, 0xCB})                                 // mov rcx, rbx
        ({0x4C, 0x8B, 0xC7})                                 // mov r8, rdi
        ({0xE8}).Rel(scene)                                  // call RenderScene
        ({0xC3})                                             // ret
        .Place(img);

    // The magnetism variables registered on their struct, read into two boxes
    // on the interactor, and the test that loads both boxes.
    const std::uintptr_t console = img.Data(8);
    Asm registration;
    registration({0x48, 0x8B, 0xD9})                                                 // mov rbx, rcx
        ({0x48, 0x8D, 0x15}).Rel(img.String("wh_player_InteractorMagnetismWidth"))   // lea rdx, [rip+the width's name]
        ({0x4C, 0x8D, 0x83, 0x44, 0x01, 0x00, 0x00})                                 // lea r8, [rbx+0x144]
        ({0x48, 0x8B, 0x0D}).Rel(console)                                            // mov rcx, [rip+console]
        ({0x48, 0x8B, 0x01})                                                         // mov rax, [rcx]
        ({0xFF, 0x50, 0x40})                                                         // call [rax+0x40]
        ({0x48, 0x8D, 0x15}).Rel(img.String("wh_player_InteractorMagnetismHeight"))  // lea rdx, [rip+the height's name]
        ({0x4C, 0x8D, 0x83, 0x48, 0x01, 0x00, 0x00})                                 // lea r8, [rbx+0x148]
        ({0x48, 0x8B, 0x0D}).Rel(console)                                            // mov rcx, [rip+console]
        ({0x48, 0x8B, 0x01})                                                         // mov rax, [rcx]
        ({0xFF, 0x50, 0x40})                                                         // call [rax+0x40]
        ({0xC3});                                                                    // ret
    const std::uintptr_t registered = registration.Place(img);
    const std::uintptr_t variables = img.Data(0x200);
    Asm()({0x48, 0x8D, 0x0D}).Rel(variables)  // lea rcx, [rip+the variables]
        ({0xE8}).Rel(registered)              // call the registration
        ({0xC3})                              // ret
        .Place(img);
    Asm boxes;
    boxes({0xF3, 0x0F, 0x10, 0x05}).Rel(variables + 0x144)   // movss xmm0, [rip+the width]
        ({0xF3, 0x0F, 0x10, 0x0D}).Rel(variables + 0x148);  // movss xmm1, [rip+the height]
    for (const std::uint32_t d : {0x244, 0x248, 0x24C, 0x250, 0x258, 0x25C, 0x260, 0x264})
        boxes({0xF3, 0x0F, 0x11, 0x81}).U32(d);  // movss [rcx+d], xmm0
    boxes({0xC3}).Place(img);                    // ret
    const auto test = [&] {
        Asm t;
        for (const std::uint32_t d : {0x244, 0x248, 0x24C, 0x250}) t({0xF3, 0x0F, 0x10, 0x81}).U32(d);  // movss xmm0, [rcx+d]
        t({0x0F, 0x28, 0xE0});                                                                          // movaps xmm4, xmm0
        for (const std::uint32_t d : {0x25C, 0x258, 0x264, 0x260}) t({0xF3, 0x0F, 0x10, 0x89}).U32(d);  // movss xmm1, [rcx+d]
        return t({0xC3}).Place(img);                                                                    // ret
    };
    s.magnetismTest = test();
    if (o.secondMagnetismTest) test();
    // Box A alone is not the test.
    Asm onlyA;
    for (const std::uint32_t d : {0x244, 0x248, 0x24C, 0x250}) onlyA({0xF3, 0x0F, 0x10, 0x81}).U32(d);  // movss xmm0, [rcx+d]
    onlyA({0xC3}).Place(img);                                                                           // ret
    return s;
}

cry::profile::Profile PassProfile() {
    cry::profile::Profile p;
    p.passInfo = true;
    p.magnetism = cry::profile::Magnetism{"wh_player_InteractorMagnetismWidth", "wh_player_InteractorMagnetismHeight"};
    return p;
}

void PassTests() {
    std::printf("pass\n");
    const auto discover = [](const PassOptions& o, const cry::profile::Profile& p) {
        Image img;
        const PassShape s = BuildPass(img, o);
        return std::pair{s, cry::DiscoverGame(img, img.module, img, s.core, p)};
    };
    const auto rva = [](std::uintptr_t at) { return static_cast<std::uint32_t>(at - Image::kBase); };
    {
        const auto [s, g] = discover({}, PassProfile());
        CHECK(g.cameraSize == 0x260);
        CHECK(g.pass.builder == rva(s.builder));
        CHECK(g.pass.renderingCamera == rva(s.renderingCamera));
        CHECK(g.pass.cullPrep == rva(s.cullPrep));
        CHECK(g.magnetismTest == rva(s.magnetismTest));
        if (!g.pass.cullPrep) std::printf("  said: %s\n", g.pass.cullPrepWhy.c_str());
        if (!g.magnetismTest) std::printf("  said: %s\n", g.magnetismTestWhy.c_str());
    }
    {
        const auto [s, g] = discover({}, cry::profile::Profile{});
        CHECK(g.cameraSize == 0x260 && !g.pass.builder && !g.pass.renderingCamera && !g.pass.cullPrep &&
              g.pass.builderWhy == "the profile's [view] pass_info is off");
        CHECK(!g.magnetismTest && g.magnetismTestWhy == "the profile has no [magnetism]");
    }
    {
        const auto [s, g] = discover({.assignLeaPast = true}, PassProfile());
        CHECK(!g.cameraSize && g.cameraSizeWhy.find("takes the address +0x300, past the last field it stores (+0x260)") !=
                                   std::string::npos);
        CHECK(!g.pass.builder && g.pass.builderWhy == "sizeof(CCamera) was not found");
    }
    {
        const auto [s, g] = discover({.secondRenderingCamera = true}, PassProfile());
        CHECK(!g.pass.renderingCamera &&
              g.pass.renderingCameraWhy == "2 module globals CCamera::operator= fills from a pass info's camera");
        CHECK(g.pass.builder == rva(s.builder) && g.pass.cullPrep == rva(s.cullPrep));
    }
    {
        const auto [s, g] = discover({.secondMagnetismTest = true}, PassProfile());
        CHECK(!g.magnetismTest && g.magnetismTestWhy == "2 functions load both magnetism boxes off the interactor");
    }
    {
        using Assign = PassOptions::Assign;
        const std::pair<Assign, const char*> refusals[] = {{Assign::JumpsBack, " jumps back at RVA "},
                                                           {Assign::BranchesBefore, " branches to before its start at RVA "},
                                                           {Assign::HandsOnRdx, " hands the camera to a call at RVA "},
                                                           {Assign::Added, " changes a register holding the camera's address at RVA "},
                                                           {Assign::LeaSelf, " changes a register holding the camera's address at RVA "},
                                                           {Assign::Indexed, " addresses the camera through an index at RVA "},
                                                           {Assign::BranchesPast, ", past its first ret"},
                                                           {Assign::Copies, " copies a block at RVA "},
                                                           {Assign::HandsOn, " hands the camera to a call at RVA "}};
        for (const auto& [assign, said] : refusals) {
            const auto [s, g] = discover({.assign = assign}, PassProfile());
            CHECK(!g.cameraSize && g.cameraSizeWhy.find(said) != std::string::npos && !g.pass.builder);
            if (g.cameraSizeWhy.find(said) == std::string::npos) std::printf("  said: %s\n", g.cameraSizeWhy.c_str());
        }
    }
    {
        const auto [s, g] = discover({.looseRenderingCamera = true}, PassProfile());
        CHECK(!g.pass.renderingCamera && g.pass.renderingCameraWhy.find("in no function the unwind table knows") !=
                                             std::string::npos);
        CHECK(g.pass.builder == rva(s.builder) && g.pass.cullPrep == rva(s.cullPrep));
    }
    {
        const auto [s, g] = discover({.assign = PassOptions::Assign::JumpsOn}, PassProfile());
        CHECK(g.cameraSize == 0x300u);
        const auto [r, reloaded] = discover({.assign = PassOptions::Assign::Reloaded}, PassProfile());
        CHECK(reloaded.cameraSize == 0x260u);
    }
    {
        const auto [s, g] = discover({.looseThunk = true}, PassProfile());
        CHECK(g.pass.renderingCamera == rva(s.renderingCamera));
    }
    {
        const auto [s, g] = discover({.looseThroughRax = true}, PassProfile());
        CHECK(!g.pass.renderingCamera && g.pass.renderingCameraWhy.find("in no function the unwind table knows") !=
                                             std::string::npos);
    }
    {
        using Chained = PassOptions::Chained;
        const std::tuple<Chained, bool, bool> cases[] = {
            {Chained::Loaded, true, true},   {Chained::Field, false, true},  {Chained::Field, true, false},
            {Chained::Carried, false, true}, {Chained::Carried, true, false}};
        for (const auto& [chained, takes, found] : cases) {
            const auto [s, g] = discover({.chained = chained, .chainedTakesGlobal = takes}, PassProfile());
            if (found) {
                CHECK(g.pass.renderingCamera == rva(s.renderingCamera));
            } else {
                CHECK(!g.pass.renderingCamera &&
                      g.pass.renderingCameraWhy.find(", in a part chained to a function, where it could copy into a global") !=
                          std::string::npos);
            }
        }
    }
}

struct OcclusionOptions {
    // A second function naming the job; a second call handing it the same
    // cull thread and a pass info's camera, as KCD2's other render paths do,
    // or handing it another global's object; the prep reached by a tail jump,
    // or handed a stack slot for its cull thread.
    bool secondNamer = false, passCaller = false, otherThread = false, tailJump = false, threadOnStack = false;
    // No function naming the job; no call to it from PrepareOcclusion; an E8
    // and a rel32 to it inside another instruction's immediate.
    bool unnamed = false, uncalled = false, hiddenCall = false;
    // The way in seen in Prey, through leaves the unwind table does not know: the 3D
    // engine's PrepareOcclusion loads the object manager and tail jumps to an
    // adjustor thunk, which adds the cull thread's offset and jumps to the prep.
    // The thunk adding an imm8, or KCD2's 0x690; entered by falling into it, or
    // after a ret; reached by nothing; held in a table; called from a function
    // the unwind table knows, with the global or a stack slot in rcx; reached by
    // a jump after neither shape; a branch landing on the leaf's jump; the leaf
    // jumping to the prep with no thunk; three thunks in a row.
    enum class Leaf {
        None, Prey, Imm8, Kcd2Offset, Fallen, AfterRet, Unreached, InTable, Called, CalledFromStack, NotGlobal,
        BranchedTo, Bare, ThreeThunks
    } leaf = Leaf::None;
    PassOptions pass;
};

// The 3D engine's PrepareOcclusion, written by hand from what
// FindOcclusionPrep reads, with the offset seen in Kingdom Come: Deliverance
// II: it loads the object manager from its global and hands the cull thread at
// +0x690 to the prep, which names the job it starts.
struct OcclusionShape {
    PassShape pass;
    std::uintptr_t prep = 0;
};

OcclusionShape BuildOcclusion(Image& img, const OcclusionOptions& o) {
    OcclusionShape s;
    s.pass = BuildPass(img, o.pass);
    const std::uintptr_t name = img.String("PrepareOcclusion");
    s.prep = o.unnamed ? Asm()({0x33, 0xC0})  // xor eax, eax
                             ({0xC3})         // ret
                             .Place(img)
                       : Asm()({0x48, 0x8D, 0x05}).Rel(name)  // lea rax, [rip+"PrepareOcclusion"]
                             ({0xC3})                         // ret
                             .Place(img);
    if (o.hiddenCall)
        Asm()({0x48, 0xB8, 0xE8}).Rel(s.prep)({0x00, 0x00, 0x00})  // mov rax, imm64 whose first five bytes read as call prep
            ({0xC3})                                               // ret
            .Place(img);
    // Another job's name that starts the same is not this one's.
    Asm()({0x48, 0x8D, 0x05}).Rel(img.String("PrepareOcclusion_ReprojectZBuffer"))  // lea rax, [rip+the name]
        ({0xC3})                                                                     // ret
        .Place(img);
    if (o.secondNamer)
        Asm()({0x48, 0x8D, 0x0D}).Rel(name)  // lea rcx, [rip+"PrepareOcclusion"]
            ({0xC3})                         // ret
            .Place(img);
    const std::uintptr_t objects = img.Data(8);
    Asm caller;
    if (o.threadOnStack) caller({0x48, 0x8D, 0x4C, 0x24, 0x20});  // lea rcx, [rsp+0x20]
    else
        caller({0x48, 0x8B, 0x0D}).Rel(objects)            // mov rcx, [rip+objects]
            ({0x48, 0x81, 0xC1, 0x90, 0x06, 0x00, 0x00});  // add rcx, 0x690
    if (o.tailJump) caller({0xE9}).Rel(s.prep);  // jmp prep
    else
        caller({0xE8}).Rel(s.prep)  // call prep
            ({0xC3});               // ret
    if (!o.uncalled) caller.Place(img);
    if (o.passCaller || o.otherThread)
        Asm()({0x48, 0x8B, 0x0D}).Rel(o.otherThread ? img.Data(8) : objects)  // mov rcx, [objects or another global]
            ({0x49, 0x8B, 0x55, 0x18})                                         // mov rdx, [r13+0x18]
            ({0x48, 0x81, 0xC1, 0x90, 0x06, 0x00, 0x00})                       // add rcx, 0x690
            ({0xE8}).Rel(s.prep)                                               // call prep
            ({0xC3})                                                           // ret
            .Place(img);
    using Leaf = OcclusionOptions::Leaf;
    if (o.leaf != Leaf::None) {
        // add rcx, imm; jmp to, as loose code after a byte `lead` standing in for
        // what comes before it (int3 padding, the end of mov rax, rcx or a ret).
        const auto thunk = [&](std::uintptr_t to, std::uint8_t lead, bool imm8, std::int32_t imm) {
            const std::uintptr_t at = img.Loose(16);
            std::vector<std::uint8_t> b{lead};
            if (imm8) {
                b.insert(b.end(), {0x48, 0x83, 0xC1, static_cast<std::uint8_t>(imm)});  // add rcx, imm8
            } else {
                b.insert(b.end(), {0x48, 0x81, 0xC1});  // add rcx, imm32
                Append32(b, static_cast<std::uint32_t>(imm));
            }
            b.push_back(0xE9);  // jmp to
            Append32(b, Rel(at + b.size(), to));
            img.Put(at, b);
            return at + 1;
        };
        const std::uint8_t lead = o.leaf == Leaf::Fallen ? 0xC1 : o.leaf == Leaf::AfterRet ? 0xC3 : 0xCC;
        std::uintptr_t first = s.prep;
        if (o.leaf != Leaf::Bare) {
            const std::int32_t imm = o.leaf == Leaf::Imm8 ? 0x40 : o.leaf == Leaf::Kcd2Offset ? 0x690 : 0x200;
            first = thunk(s.prep, lead, o.leaf == Leaf::Imm8, imm);
            if (o.leaf == Leaf::ThreeThunks) first = thunk(thunk(first, 0xCC, true, 0x10), 0xCC, true, 0x10);
        }
        if (o.leaf == Leaf::InTable) img.PutQword(img.Table(1), first);
        if (o.leaf == Leaf::Called || o.leaf == Leaf::CalledFromStack) {
            Asm leafCaller;
            if (o.leaf == Leaf::Called) leafCaller({0x48, 0x8B, 0x0D}).Rel(objects);  // mov rcx, [rip+objects]
            else
                leafCaller({0x48, 0x8D, 0x4C, 0x24, 0x20})  // lea rcx, [rsp+0x20]
                    ({0x90})                                // nop
                    ({0x90});                               // nop
            leafCaller({0xE8}).Rel(first)  // call the thunk
                ({0xC3})                   // ret
                .Place(img);
        } else if (o.leaf != Leaf::Unreached && o.leaf != Leaf::InTable) {
            const std::uintptr_t engine = img.Loose(32);
            std::vector<std::uint8_t> e;
            if (o.leaf == Leaf::NotGlobal) {
                e = {0x48, 0x8D, 0x4C, 0x24, 0x20,  // lea rcx, [rsp+0x20]
                     0x90,                          // nop
                     0x90};                         // nop
            } else {
                e = {0x48, 0x8B, 0x0D};  // mov rcx, [rip+objects]
                Append32(e, Rel(engine + 3, objects));
            }
            e.push_back(0xE9);  // jmp the thunk
            Append32(e, Rel(engine + e.size(), first));
            if (o.leaf == Leaf::BranchedTo)
                e.insert(e.end(), {0xCC, 0xCC, 0xCC, 0xCC,  // int3 x4
                                   0x33, 0xC9,              // xor ecx, ecx
                                   0xEB, 0xF3});            // jmp short back onto the jmp
            img.Put(engine, e);
        }
    }
    return s;
}

void OcclusionPrepTests() {
    std::printf("coverage buffer prep\n");
    cry::profile::Profile on;
    on.occlusionPrep = true;
    const auto discover = [](const OcclusionOptions& o, const cry::profile::Profile& p) {
        Image img;
        const OcclusionShape s = BuildOcclusion(img, o);
        return std::pair{s, cry::DiscoverGame(img, img.module, img, s.pass.core, p)};
    };
    const auto rva = [](std::uintptr_t at) { return static_cast<std::uint32_t>(at - Image::kBase); };
    const auto says = [](const std::string& why, const char* part) {
        const bool found = why.find(part) != std::string::npos;
        if (!found) std::printf("  said: %s\n", why.c_str());
        return found;
    };
    for (const OcclusionOptions o : {OcclusionOptions{}, OcclusionOptions{.passCaller = true},
                                     OcclusionOptions{.hiddenCall = true}}) {
        const auto [s, g] = discover(o, on);
        CHECK(g.occlusionPrep == rva(s.prep));
        if (!g.occlusionPrep) std::printf("  said: %s\n", g.occlusionPrepWhy.c_str());
    }
    {
        const auto [s, g] = discover({.unnamed = true}, on);
        CHECK(!g.occlusionPrep && says(g.occlusionPrepWhy, "0 functions name the job PrepareOcclusion"));
    }
    for (const OcclusionOptions o :
         {OcclusionOptions{.uncalled = true}, OcclusionOptions{.uncalled = true, .hiddenCall = true}}) {
        const auto [s, g] = discover(o, on);
        CHECK(!g.occlusionPrep && says(g.occlusionPrepWhy, " is never called directly"));
    }
    {
        const auto [s, g] = discover({.pass = {.assignLeaPast = true}}, on);
        CHECK(!g.occlusionPrep && says(g.occlusionPrepWhy, "sizeof(CCamera) was not found (") &&
              says(g.occlusionPrepWhy, "past the last field it stores (+0x260))"));
    }
    {
        const auto [s, g] = discover({}, cry::profile::Profile{});
        CHECK(!g.occlusionPrep && g.occlusionPrepWhy == "the profile's [view] occlusion_prep is off");
    }
    {
        // A tracked call in the profile leaves the prep to be found as without one.
        cry::profile::Profile both = on;
        both.tracked = cry::profile::TrackedRecipe{"markerUpdateArray", 2};
        const auto [s, g] = discover({}, both);
        CHECK(g.occlusionPrep == rva(s.prep));
        CHECK(!g.trackedCall && !g.trackedCallWhy.empty());
    }
    {
        const auto [s, g] = discover({.secondNamer = true}, on);
        CHECK(!g.occlusionPrep && says(g.occlusionPrepWhy, "2 functions name the job PrepareOcclusion"));
    }
    {
        const auto [s, g] = discover({.otherThread = true}, on);
        CHECK(!g.occlusionPrep && says(g.occlusionPrepWhy, " hand it 2 different cull threads"));
    }
    {
        using Leaf = OcclusionOptions::Leaf;
        for (const Leaf leaf : {Leaf::Prey, Leaf::Imm8, Leaf::Called}) {
            const auto [s, g] = discover({.uncalled = true, .leaf = leaf}, on);
            CHECK(g.occlusionPrep == rva(s.prep));
            if (!g.occlusionPrep) std::printf("  said: %s\n", g.occlusionPrepWhy.c_str());
        }
        // The thunk's +0x690 and the direct call's +0x690 are one cull thread;
        // its +0x200 and the call's +0x690 are two.
        {
            const auto [s, g] = discover({.leaf = Leaf::Kcd2Offset}, on);
            CHECK(g.occlusionPrep == rva(s.prep));
        }
        {
            const auto [s, g] = discover({.leaf = Leaf::Prey}, on);
            CHECK(!g.occlusionPrep && says(g.occlusionPrepWhy, " hand it 2 different cull threads"));
        }
        const std::pair<Leaf, const char*> refused[] = {
            {Leaf::Fallen, ", in no function the unwind table knows, not as a thunk adding to rcx nor straight after "
                           "loading rcx from a global"},
            {Leaf::AfterRet, "not as a thunk adding to rcx nor straight after loading rcx from a global"},
            {Leaf::NotGlobal, "not as a thunk adding to rcx nor straight after loading rcx from a global"},
            {Leaf::Unreached, "that nothing calls or jumps to directly"},
            {Leaf::InTable, "that a table holds, to be called with any rcx"},
            {Leaf::CalledFromStack, " other than by a call handing it a global's pointer plus an offset"},
            {Leaf::Bare, " other than by a call handing it a global's pointer plus an offset"},
            {Leaf::BranchedTo, "where a branch lands on the jump past what it loads into rcx"},
            {Leaf::ThreeThunks, ", past two thunks"},
        };
        for (const auto& [leaf, part] : refused) {
            const auto [s, g] = discover({.uncalled = true, .leaf = leaf}, on);
            CHECK(!g.occlusionPrep && says(g.occlusionPrepWhy, part));
        }
    }
    for (const OcclusionOptions o : {OcclusionOptions{.tailJump = true}, OcclusionOptions{.threadOnStack = true}}) {
        const auto [s, g] = discover(o, on);
        CHECK(!g.occlusionPrep &&
              says(g.occlusionPrepWhy, " other than by a call handing it a global's pointer plus an offset"));
    }
}

struct NamedShape {
    std::uintptr_t capture = 0, classVtable = 0, setPosRotScale = 0;
    std::uintptr_t element = 0, call = 0, yBlock = 0;
    std::uintptr_t tracked = 0, clean = 0;
    cry::Discovery core;
};

struct NamedOptions {
    // The brightness handler: named twice, handing the capture setter the
    // value it loaded and not its this, or loading a second pointer off its this.
    bool brightnessTwice = false, otherThis = false, secondLoad = false;
    // An indirect call between handing the this and the float and the capture call.
    bool indirectFirst = false;
    // A second factory registered under the component's name, or the factory
    // loaded before the name with the next component's registered after it,
    // which is not taken for it.
    bool secondFactory = false, factoryFirst = false;
    // A constructor that also stores a member's vtable off rcx moved on, after
    // a call, and a vtable left in rax across a call before it is stored.
    bool memberStore = false, staleVtable = false;
    // A second vtable with a position, rotation and scale getter run.
    bool secondEntity = false;
    // A second place naming the movie function with another element fetch.
    bool rivalElement = false;
    // The height's registration handing two fields, or its handler reading the
    // field off a second global.
    bool twoFields = false, twoBlocks = false;
    // A second function naming the tracked call's name, a second caller of the
    // level between, or a second callee of the tracked call reading the view camera.
    bool twoNamers = false, twoCallers = false, twoReaders = false;
    // No callee of the tracked call reading the view camera.
    bool noReader = false;
};

// The shapes the head light, the Flash reticle and the tracked HUD update are
// found by, written by hand from what the finders in cry_named.cpp read, with
// offsets seen in Prey: the light's entity at +0x38 of the component, the entity's
// position, rotation and scale getters at +0x38, +0x44 and +0x54, the
// reticle's height at +0x2D0, and GetViewCamera at +0x388.
NamedShape BuildNamed(Image& img, const NamedOptions& o) {
    NamedShape s;
    s.core = CameraCore(img);
    s.core.getViewCameraSlot = 0x388;
    const std::uintptr_t ret = img.Function({0xC3});

    // The light component's property handler.
    s.capture = img.Function({0xC3});
    const std::uintptr_t brightness = img.String("_fBrightness");
    Asm handler;
    handler({0x48, 0x8B, 0xD9})                           // mov rbx, rcx
        ({0x48, 0x8B, 0x43, 0x38});                       // mov rax, [rbx+0x38]
    if (o.secondLoad) handler({0x48, 0x8B, 0x53, 0x40});  // mov rdx, [rbx+0x40]
    handler({0x48, 0x8D, 0x15}).Rel(brightness)           // lea rdx, [rip+"_fBrightness"]
        ({0xFF, 0x50, 0x38})                              // call [rax+0x38], the property's getter
        ({0xF3, 0x0F, 0x10, 0x48, 0x10});                 // movss xmm1, [rax+0x10]
    if (o.otherThis) handler({0x48, 0x8B, 0xC8});         // mov rcx, rax
    else handler({0x48, 0x8B, 0xCB});                     // mov rcx, rbx
    if (o.indirectFirst) handler({0xFF, 0x50, 0x40});     // call [rax+0x40]
    handler({0xE8}).Rel(s.capture)                        // call the capture setter
        ({0xC3})                                          // ret
        .Place(img);
    if (o.brightnessTwice)
        Asm()({0x48, 0x8D, 0x15}).Rel(brightness)  // lea rdx, [rip+the name]
            ({0xC3})                               // ret
            .Place(img);

    // The factory registered under the component's name: its second entry
    // allocates the component and constructs it, and the constructor stores
    // the vtable.
    s.classVtable = img.Table(4);
    for (int k = 0; k < 4; ++k) img.PutQword(s.classVtable + k * 8, ret);
    const std::uintptr_t member = img.Table(1);
    img.PutQword(member, ret);
    Asm constructs;
    if (!o.staleVtable)
        constructs({0x48, 0x8D, 0x05}).Rel(s.classVtable)  // lea rax, [rip+vtable]
            ({0x48, 0x89, 0x01});                          // mov [rcx], rax
    else
        constructs({0x48, 0x8D, 0x05}).Rel(s.classVtable)  // lea rax, [rip+vtable]
            ({0xE8}).Rel(ret)                              // call ret
            ({0x48, 0x89, 0x01});                          // mov [rcx], rax
    if (o.memberStore)
        constructs({0x48, 0x8D, 0x49, 0x40})  // lea rcx, [rcx+0x40]
            ({0x48, 0x8D, 0x05}).Rel(member)  // lea rax, [rip+member vtable]
            ({0x48, 0x89, 0x01});             // mov [rcx], rax
    const std::uintptr_t ctor = constructs({0x48, 0x8B, 0xC1})  // mov rax, rcx
                                    ({0xC3})                    // ret
                                    .Place(img);
    const std::uintptr_t alloc = img.Function({0xC3});
    const std::uintptr_t create = Asm()({0xB9, 0x00, 0x02, 0x00, 0x00})  // mov ecx, 0x200
                                      ({0xE8}).Rel(alloc)                // call the allocator
                                      ({0x48, 0x85, 0xC0})               // test rax, rax
                                      ({0x74, 0x08})                     // je past the constructor
                                      ({0x48, 0x8B, 0xC8})               // mov rcx, rax
                                      ({0xE8}).Rel(ctor)                 // call the constructor
                                      ({0xC3})                           // ret
                                      .Place(img);
    const std::uintptr_t factoryVtable = img.Table(3);
    img.PutQword(factoryVtable, ret);
    img.PutQword(factoryVtable + 8, create);
    img.PutQword(factoryVtable + 16, ret);
    const std::uintptr_t component = img.String("ArkLight");
    for (int k = 0; k < (o.secondFactory ? 2 : 1); ++k) {
        const std::uintptr_t factory = img.Data(8);
        img.PutQword(factory, factoryVtable);
        if (o.factoryFirst) {
            const std::uintptr_t next = img.Data(8);
            img.PutQword(next, factoryVtable);
            Asm()({0x4C, 0x8D, 0x05}).Rel(factory)            // lea r8, [rip+factory]
                ({0x48, 0x8D, 0x15}).Rel(component)           // lea rdx, [rip+"ArkLight"]
                ({0xE8}).Rel(ret)                             // call register
                ({0x4C, 0x8D, 0x05}).Rel(next)                // lea r8, [rip+the next factory]
                ({0x48, 0x8D, 0x15}).Rel(img.String("Next"))  // lea rdx, [rip+"Next"]
                ({0xE8}).Rel(ret)                             // call register
                ({0xC3})                                      // ret
                .Place(img);
        } else {
            // The name kept in rbx across a call for the registry, the order
            // seen in Prey.
            Asm()({0x48, 0x8D, 0x1D}).Rel(component)    // lea rbx, [rip+"ArkLight"]
                ({0xFF, 0x90, 0xB0, 0x00, 0x00, 0x00})  // call [rax+0xB0], the registry
                ({0x48, 0x8B, 0xD3})                    // mov rdx, rbx
                ({0x4C, 0x8D, 0x05}).Rel(factory)       // lea r8, [rip+factory]
                ({0x41, 0xFF, 0x52, 0x58})              // call [r10+0x58]
                ({0xC3})                                // ret
                .Place(img);
        }
    }

    // IEntity's vtable: the position, rotation and scale getters every other
    // entry, then SetPosRotScale.
    for (int k = 0; k < (o.secondEntity ? 2 : 1); ++k) {
        const std::uintptr_t pos = img.Function({0x48, 0x8D, 0x41, 0x38,   // lea rax, [rcx+0x38]
                                                 0xC3});                   // ret
        const std::uintptr_t rot = img.Function({0x48, 0x8D, 0x41, 0x44,   // lea rax, [rcx+0x44]
                                                 0xC3});                   // ret
        const std::uintptr_t scale = img.Function({0x48, 0x8D, 0x41, 0x54,  // lea rax, [rcx+0x54]
                                                   0xC3});                  // ret
        const std::uintptr_t set = img.Function({0xC3});
        if (k == 0) s.setPosRotScale = set;
        const std::uintptr_t vt = img.Table(7);
        const std::uintptr_t entries[7] = {ret, pos, ret, rot, ret, scale, set};
        for (int e = 0; e < 7; ++e) img.PutQword(vt + e * 8, entries[e]);
    }

    // The free-aim reticle update.
    s.element = img.Function({0x33, 0xC0,   // xor eax, eax
                              0xC3});       // ret
    s.call = img.Function({0xC3});
    const std::uintptr_t function = img.String("reticlePosition");
    for (int k = 0; k < (o.rivalElement ? 2 : 1); ++k) {
        const std::uintptr_t element = k == 0 ? s.element
                                              : img.Function({0x33, 0xC0,   // xor eax, eax
                                                              0xC3});       // ret
        Asm()({0xE8}).Rel(element)              // call the element's fetch
            ({0x48, 0x85, 0xC0})                // test rax, rax
            ({0x74, 0x0F})                      // je past the call
            ({0x48, 0x8D, 0x15}).Rel(function)  // lea rdx, [rip+"reticlePosition"]
            ({0x48, 0x8B, 0xC8})                // mov rcx, rax
            ({0xE8}).Rel(s.call)                // call invoke
            ({0xC3})                            // ret
            .Place(img);
    }

    // The height's handler reads +0x2D0 off the block a global points to; its
    // registration hands lea r8, [rbx+0x2D0] and the change callback, which
    // jumps on to the handler, to an indirect call.
    s.yBlock = img.Data(8);
    Asm reads;
    reads({0x48, 0x8B, 0x05}).Rel(s.yBlock)                  // mov rax, [rip+the block]
        ({0xF3, 0x0F, 0x10, 0x80, 0xD0, 0x02, 0x00, 0x00});  // movss xmm0, [rax+0x2D0]
    if (o.twoBlocks)
        reads({0x48, 0x8B, 0x05}).Rel(img.Data(8))               // mov rax, [rip+another block]
            ({0xF3, 0x0F, 0x10, 0x80, 0xD0, 0x02, 0x00, 0x00});  // movss xmm0, [rax+0x2D0]
    const std::uintptr_t yHandler = reads({0xC3}).Place(img);                // ret
    const std::uintptr_t callback = Asm()({0xE9}).Rel(yHandler).Place(img);  // jmp the handler
    Asm registers;
    registers({0x48, 0x8D, 0x15}).Rel(img.String("g_reticleYPercentage"))    // lea rdx, [rip+the variable's name]
        ({0x4C, 0x8D, 0x83, 0xD0, 0x02, 0x00, 0x00});                        // lea r8, [rbx+0x2D0]
    if (o.twoFields) registers({0x4C, 0x8D, 0x83, 0xD4, 0x02, 0x00, 0x00});  // lea r8, [rbx+0x2D4]
    registers({0x4C, 0x8D, 0x0D}).Rel(callback)                              // lea r9, [rip+the change callback]
        ({0x48, 0x8B, 0xCF})                                                 // mov rcx, rdi
        ({0xFF, 0x50, 0x48})                                                 // call [rax+0x48]
        ({0xC3})                                                             // ret
        .Place(img);

    // The tracked HUD update calls the level that calls the function naming
    // markerUpdateArray, and the focus update, which calls GetViewCamera.
    const std::uintptr_t marker = img.String("markerUpdateArray");
    const std::uintptr_t namer = Asm()({0x48, 0x8D, 0x15}).Rel(marker)  // lea rdx, [rip+the name]
                                     ({0xC3})                            // ret
                                     .Place(img);
    if (o.twoNamers)
        Asm()({0x48, 0x8D, 0x15}).Rel(marker)  // lea rdx, [rip+the name]
            ({0xC3})                            // ret
            .Place(img);
    const std::uintptr_t level = Asm()({0xE8}).Rel(namer)  // call the namer
                                     ({0xC3})               // ret
                                     .Place(img);
    if (o.twoCallers)
        Asm()({0xE8}).Rel(level)  // call the level
            ({0xC3})               // ret
            .Place(img);
    const std::vector<std::uint8_t> readsViewCamera{
        0x48, 0x8B, 0x01,                    // mov rax, [rcx]
        0xFF, 0x90, 0x88, 0x03, 0x00, 0x00,  // call [rax+0x388]
        0xC3,                                // ret
    };
    s.clean = img.Function(readsViewCamera);
    Asm tracked;
    tracked({0xE8}).Rel(level)                     // call the level
        ({0xE8}).Rel(o.noReader ? ret : s.clean);  // call the focus update
    // call another function that reads the view camera
    if (o.twoReaders) tracked({0xE8}).Rel(img.Function(readsViewCamera));
    s.tracked = tracked({0xC3}).Place(img);  // ret
    return s;
}

void NamedTests() {
    std::printf("named\n");
    const cry::profile::Profile prey = cry::profile::Parse(
        "schema = 1\n[light]\ncomponent = \"ArkLight\"\nbrightness = \"_fBrightness\"\n"
        "[flash_reticle]\nfunction = \"reticlePosition\"\ny_variable = \"g_reticleYPercentage\"\nstage = [16, 9]\nscale = \"no_border\"\n"
        "[view]\ntracked = { name = \"markerUpdateArray\", callers = 2 }\n",
        "prey.toml");
    const auto discoverWith = [](const cry::profile::Profile& profile, const NamedOptions& o, NamedShape* shape) {
        Image img;
        const NamedShape s = BuildNamed(img, o);
        if (shape) *shape = s;
        return cry::DiscoverGame(img, img.module, img, s.core, profile);
    };
    const auto discover = [&](const NamedOptions& o, NamedShape* shape = nullptr) { return discoverWith(prey, o, shape); };
    const auto says = [](const std::string& why, const char* text) {
        const bool found = why.find(text) != std::string::npos;
        if (!found) std::printf("  why: %s\n", why.c_str());
        return found;
    };
    {
        NamedShape s;
        const cry::Game g = discover({}, &s);
        const auto rva = [](std::uintptr_t at) { return static_cast<std::uint32_t>(at - Image::kBase); };
        CHECK(g.headLight && g.headLight->capture == rva(s.capture) && g.headLight->entityOffset == 0x38 &&
              g.headLight->classVtable == rva(s.classVtable) && g.headLight->setPosRotScale == rva(s.setPosRotScale) &&
              g.headLight->transform == 0x38);
        if (!g.headLight) std::printf("  why: %s\n", g.headLightWhy.c_str());
        CHECK(g.flashReticle && g.flashReticle->element == rva(s.element) && g.flashReticle->call == rva(s.call) &&
              g.flashReticle->function == "reticlePosition" && g.flashReticle->yBlock == rva(s.yBlock) &&
              g.flashReticle->yOffset == 0x2D0);
        if (!g.flashReticle) std::printf("  why: %s\n", g.flashReticleWhy.c_str());
        CHECK(g.trackedCall == rva(s.tracked) && g.cleanCall == rva(s.clean));
        if (!g.trackedCall) std::printf("  why: %s\n", g.trackedCallWhy.c_str());
    }
    {
        Image img;
        const cry::Discovery core = CameraCore(img);
        const cry::Game none = cry::DiscoverGame(img, img.module, img, core, cry::profile::Parse("schema = 1\n", "x.toml"));
        CHECK(!none.headLight && none.headLightWhy == "the profile names no light worn on the head ([light] component and brightness)");
        CHECK(!none.flashReticle && none.flashReticleWhy == "the profile has no [flash_reticle]");
        CHECK(!none.trackedCall && none.trackedCallWhy == "the profile's [view] names no tracked call");
    }
    const cry::Game twice = discover({.brightnessTwice = true});
    CHECK(!twice.headLight && says(twice.headLightWhy, "\"_fBrightness\" is taken 2 times"));
    const cry::Game other = discover({.otherThis = true});
    CHECK(!other.headLight && says(other.headLightWhy, "is not handed the handler's this and a float"));
    const cry::Game loads = discover({.secondLoad = true});
    CHECK(!loads.headLight && says(loads.headLightWhy, "2 pointers the _fBrightness handler loads off its this"));
    const cry::Game indirect = discover({.indirectFirst = true});
    CHECK(!indirect.headLight && says(indirect.headLightWhy, "is not handed the handler's this and a float"));
    {
        NamedShape s;
        const cry::Game g = discover({.memberStore = true}, &s);
        CHECK(g.headLight && g.headLight->classVtable == static_cast<std::uint32_t>(s.classVtable - Image::kBase));
        if (!g.headLight) std::printf("  why: %s\n", g.headLightWhy.c_str());
    }
    const cry::Game first = discover({.factoryFirst = true});
    CHECK(!first.headLight && says(first.headLightWhy, "0 factories are registered under \"ArkLight\""));
    const cry::Game stale = discover({.staleVtable = true});
    CHECK(!stale.headLight && says(stale.headLightWhy, "0 vtables the ArkLight constructor stores"));
    const cry::Game factories = discover({.secondFactory = true});
    CHECK(!factories.headLight && says(factories.headLightWhy, "2 factories are registered under \"ArkLight\""));
    const cry::Game entities = discover({.secondEntity = true});
    CHECK(!entities.headLight && says(entities.headLightWhy, "2 vtables hold getters of a position, rotation and scale"));
    const cry::Game rival = discover({.rivalElement = true});
    CHECK(!rival.flashReticle && says(rival.flashReticleWhy, "the 2 places reticlePosition is named do not agree"));
    const cry::Game fields = discover({.twoFields = true});
    CHECK(!fields.flashReticle && says(fields.flashReticleWhy, "1 places g_reticleYPercentage is named hand a field's"));
    const cry::Game blocks = discover({.twoBlocks = true});
    CHECK(!blocks.flashReticle && says(blocks.flashReticleWhy, "2 module globals the handler of g_reticleYPercentage reads +0x2d0"));
    const cry::Game namers = discover({.twoNamers = true});
    CHECK(!namers.trackedCall && !namers.cleanCall && says(namers.trackedCallWhy, "2 functions name markerUpdateArray"));
    const cry::Game callers = discover({.twoCallers = true});
    CHECK(!callers.trackedCall && says(callers.trackedCallWhy, "has 2 callers, not the one"));
    const cry::Game readers = discover({.twoReaders = true});
    CHECK(!readers.trackedCall && !readers.cleanCall &&
          says(readers.trackedCallWhy, "the call inside it handed the game's own camera was not found: 2 functions the "
                                       "tracked call at RVA"));
    const cry::Game unread = discover({.noReader = true});
    CHECK(!unread.trackedCall && !unread.cleanCall &&
          says(unread.trackedCallWhy, "was not found: 0 functions the tracked call at RVA"));
    const cry::Game missing = discoverWith(
        cry::profile::Parse("schema = 1\n[light]\ncomponent = \"ArkLight\"\nbrightness = \"_fMissing\"\n"
                            "[flash_reticle]\nfunction = \"reticlePosition\"\ny_variable = \"g_missing\"\nstage = [16, 9]\nscale = \"no_border\"\n"
                            "[view]\ntracked = { name = \"markerUpdateArray\", callers = 3 }\n",
                            "missing.toml"),
        {}, nullptr);
    CHECK(!missing.headLight && says(missing.headLightWhy, "\"_fMissing\" is in the module 0 times"));
    CHECK(!missing.flashReticle && says(missing.flashReticleWhy, "\"g_missing\" is in the module 0 times"));
    CHECK(!missing.trackedCall && says(missing.trackedCallWhy, "has 0 callers, not the one"));
}

cry::profile::Profile ShippedProfile(const char* file) {
    std::ifstream in(std::filesystem::path(UHT_PROFILES_DIR) / file, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return cry::profile::Parse(text.str(), file);
}

// Prey's shipped stage draws its reticle where prey-headtracking measured it:
// 0.575 down at 0.6495 down a 5120x1440 screen, 0.3949 across at 0.3594 across a
// 1440x1080 one.
void PreyStageMeasuredTests() {
    std::printf("prey stage as measured\n");
    const cry::profile::Profile prey = ShippedProfile("Prey.toml");
    CHECK(prey.flashReticle.has_value());
    if (!prey.flashReticle) return;
    const auto& stage = prey.flashReticle->stage;
    const auto wide = ::cameraunlock::rendering::HudToBackBuffer({0.5 * stage.width, 0.575 * stage.height}, 5120, 1440, stage);
    CHECK(Near(wide.y / 1440, 0.6495, 0.001));
    const auto square = ::cameraunlock::rendering::HudToBackBuffer({0.3949 * stage.width, 0.5 * stage.height}, 1440, 1080, stage);
    CHECK(Near(square.x / 1440, 0.3594, 0.001));
}

// The HUD's world projection, written by hand from what FindHudProjection
// reads, with the slots seen in Kingdom Come: Deliverance II:
// C_UIHudBubbles' update, in the vtable of its base at +0x58, asks the
// renderer for its width (+0x238) and then calls its ProjectToScreen (+0x308),
// which first asks ISystem for its view camera (+0x438).
struct ProjectionShape {
    cry::Discovery core;
    std::uintptr_t renderer = 0, system = 0, projector = 0, returnTo = 0;
};

struct ProjectionOptions {
    // The getter ProjectToScreen first calls on ISystem.
    std::uint32_t asks = 0x438;
    // A second renderer class whose ProjectToScreen reads another ISystem global.
    bool otherSystem = false;
};

std::uintptr_t Projector(Image& img, std::uintptr_t system, std::uint32_t asks) {
    return Asm()({0x48, 0x8B, 0x0D}).Rel(system)  // mov rcx, [rip+system]
        ({0x48, 0x8B, 0x01})                      // mov rax, [rcx]
        ({0xFF, 0x90}).U32(asks)                  // call [rax+asks]
        ({0xC3})                                  // ret
        .Place(img);
}

ProjectionShape BuildProjection(Image& img, const ProjectionOptions& o = {}) {
    ProjectionShape s;
    s.core = CameraCore(img);
    s.core.getViewCameraSlot = 0x438;
    const std::uintptr_t ret = img.Function({0xC3});
    s.renderer = img.Data(8);
    s.system = img.Data(8);
    s.projector = Projector(img, s.system, o.asks);
    std::vector<std::uintptr_t> entries(0x308 / 8 + 4, ret);
    entries[0x308 / 8] = s.projector;
    Rtti(img, "CD3D9Renderer", entries);
    if (o.otherSystem) {
        entries[0x308 / 8] = Projector(img, img.Data(8), o.asks);
        Rtti(img, "CNULLRenderer", entries);
    }
    Asm update;
    update({0x48, 0x8B, 0x0D}).Rel(s.renderer)  // mov rcx, [rip+renderer]
        ({0x48, 0x8B, 0x01})                    // mov rax, [rcx]
        ({0xFF, 0x90}).U32(0x238)               // call [rax+0x238]
        ({0x48, 0x8B, 0x0D}).Rel(s.renderer)    // mov rcx, [rip+renderer]
        ({0x48, 0x8B, 0x01})                    // mov rax, [rcx]
        ({0xFF, 0x90}).U32(0x308);              // call [rax+0x308]
    const std::size_t after = update.Size();
    update({0xC3});  // ret
    const std::uintptr_t at = update.Place(img);
    s.returnTo = at + after;
    const std::uintptr_t td = TypeDescriptor(img, "C_UIHudBubbles@guimodule@wh");
    ClassVtable(img, td, 0, {ret, ret});
    ClassVtable(img, td, 0x58, {ret, at});
    return s;
}

void HudProjectionTests() {
    std::printf("hud projection\n");
    const auto rva = [](std::uintptr_t at) { return static_cast<std::uint32_t>(at - Image::kBase); };
    const auto discover = [](const ProjectionOptions& o, ProjectionShape* shape, const char* cls) {
        Image img;
        const ProjectionShape s = BuildProjection(img, o);
        if (shape) *shape = s;
        cry::profile::Profile p;
        p.hudProjection = cry::profile::HudProjectionRecipe{{cls}};
        return cry::DiscoverGame(img, img.module, img, s.core, p);
    };
    const auto says = [](const std::string& why, const char* text) {
        const bool found = why.find(text) != std::string::npos;
        if (!found) std::printf("  why: %s\n", why.c_str());
        return found;
    };
    {
        ProjectionShape s;
        const cry::Game g = discover({}, &s, "C_UIHudBubbles@guimodule@wh");
        CHECK((g.hudProjection == cry::HudProjection{rva(s.renderer), 0x308, rva(s.system), {rva(s.projector)},
                                                     {rva(s.returnTo)}}));
        if (!g.hudProjection) std::printf("  why: %s\n", g.hudProjectionWhy.c_str());
    }
    {
        const cry::Game g = discover({.asks = 0x440}, nullptr, "C_UIHudBubbles@guimodule@wh");
        CHECK(!g.hudProjection && says(g.hudProjectionWhy, "0 of the 2 vtable calls"));
    }
    {
        const cry::Game g = discover({.otherSystem = true}, nullptr, "C_UIHudBubbles@guimodule@wh");
        CHECK(!g.hudProjection && says(g.hudProjectionWhy, "0 of the 2 vtable calls") &&
              says(g.hudProjectionWhy, "read the view camera through 2 module globals"));
    }
    {
        const cry::Game g = discover({}, nullptr, "C_Nothing@ns");
        CHECK(!g.hudProjection && says(g.hudProjectionWhy, "0 RTTI type descriptors named .?AVC_Nothing@ns@@"));
    }
    {
        Image img;
        const ProjectionShape s = BuildProjection(img);
        const cry::Game g = cry::DiscoverGame(img, img.module, img, s.core, cry::profile::Profile{});
        CHECK(!g.hudProjection && g.hudProjectionWhy == "the profile has no [hud_projection]");
    }
}

// What a build that keeps the engine in its own DLLs is read for (Crysis):
// SetViewCamera's memcpy form, the multiplayer flag and the physical world
// through a module's gEnv pointer, and RTTI written with signature 0.
void SplitBuildTests() {
    std::printf("split builds\n");
    {
        Image img;
        const Engine e = BuildEngine(img, 0x3d8, 0x278, false, false, {.memcpySet = true});
        const cry::Result r = cry::Discover(img, img.module, img);
        CHECK(r.found && r.found->viewCamera == 0x3d8 && r.found->setViewCameraSlot == 0x278 && r.found->render == e.render);
        // The camera's size is the one that form hands memcpy.
        if (r.found) CHECK(cry::DiscoverGame(img, img.module, img, *r.found, GameProfile()).cameraSize == 0x218);
        if (!r.found) std::printf("  why: %s\n", r.why.c_str());
    }
    // A size past the copies the backend keeps is refused, as the stores of an operator= are.
    {
        Image img;
        BuildEngine(img, 0x3d8, 0x278, false, false, {.memcpySet = true, .memcpySize = 0x408});
        const cry::Result r = cry::Discover(img, img.module, img);
        CHECK(r.found.has_value());
        if (r.found) {
            const cry::Game g = cry::DiscoverGame(img, img.module, img, *r.found, GameProfile());
            CHECK(g.cameraSize == 0 && g.cameraSizeWhy == "SetViewCamera copies 0x408 bytes, more than a CCamera is");
        }
    }
    // An "IsMultiplayer" bind: `mov rax, [rip+gEnv]; movzx ecx, byte
    // [rax+field]; ret`, its address taken just before the name's.
    const auto multiplayerBind = [](Image& img, std::uintptr_t env, std::uint32_t field) {
        const std::uintptr_t bind = Asm()({0x48, 0x8B, 0x05}).Rel(env)     // mov rax, [rip+gEnv]
                                        ({0x0F, 0xB6, 0x88}).U32(field)  // movzx ecx, byte [rax+field]
                                        ({0xC3})                         // ret
                                        .Place(img);
        Asm()({0x48, 0x8D, 0x05}).Rel(bind)                        // lea rax, [rip+the bind]
            ({0x48, 0x8D, 0x15}).Rel(img.String("IsMultiplayer"))  // lea rdx, [rip+the name]
            ({0xC3})                                               // ret
            .Place(img);
    };
    {
        Image img;
        const std::uintptr_t env = img.Data(8);
        multiplayerBind(img, env, 0xd2);
        std::string why;
        const auto f = cry::MultiplayerThroughEnv(img, img.module, why);
        CHECK(f && f->global == env && f->offset == 0xd2);
        if (!f) std::printf("  why: %s\n", why.c_str());
    }
    {
        Image img;
        const std::uintptr_t env = img.Data(8);
        multiplayerBind(img, env, 0xd2);
        multiplayerBind(img, env, 0xd3);
        std::string why;
        CHECK(!cry::MultiplayerThroughEnv(img, img.module, why) && why.find("2 different bytes") != std::string::npos);
    }
    {
        Image img;
        std::string why;
        CHECK(!cry::MultiplayerThroughEnv(img, img.module, why) && why == "no \"IsMultiplayer\" string");
    }
    {
        // The bind registered just before it is not taken for it.
        Image img;
        const std::uintptr_t env = img.Data(8);
        const auto bind = [&](std::uint32_t field) {
            return Asm()({0x48, 0x8B, 0x05}).Rel(env)  // mov rax, [rip+env]
                ({0x0F, 0xB6, 0x88}).U32(field)        // movzx ecx, byte [rax+field]
                ({0xC3})                               // ret
                .Place(img);
        };
        const std::uintptr_t other = bind(0xd3);
        const std::uintptr_t mine = bind(0xd2);
        Asm()({0x48, 0x8D, 0x05}).Rel(other)                       // lea rax, [rip+another bind]
            ({0x48, 0x8D, 0x15}).Rel(img.String("IsEditing"))      // lea rdx, [rip+its name]
            ({0x48, 0x8D, 0x05}).Rel(mine)                         // lea rax, [rip+the bind]
            ({0x48, 0x8D, 0x15}).Rel(img.String("IsMultiplayer"))  // lea rdx, [rip+the name]
            ({0xC3})                                               // ret
            .Place(img);
        std::string why;
        const auto f = cry::MultiplayerThroughEnv(img, img.module, why);
        CHECK(f && f->global == env && f->offset == 0xd2);
        if (!f) std::printf("  why: %s\n", why.c_str());
    }
    // A CryEngine 2 ray query: the tag in r12 stored as the twelfth argument,
    // the caller as the fourteenth (ahead of the tag's lea when `callerFirst`,
    // from a register when `caller` is empty), then the world read off gEnv.
    struct FlatQuery {
        std::optional<std::int32_t> caller = 1;
        bool callerFirst = false;
        std::uint8_t field = 0x58;
        std::uint32_t slot = 0xE8;
        bool storeTag = true;
        // The call goes through rdx, not the register loaded from [rcx].
        bool otherRegister = false;
    };
    const auto flatQuery = [](Image& img, std::uintptr_t env, std::uintptr_t tag, const FlatQuery& q) {
        Asm a;
        const auto storeCaller = [&] {
            if (q.caller) a({0xC7, 0x44, 0x24, 0x68}).U32(static_cast<std::uint32_t>(*q.caller));  // mov dword [rsp+0x68], caller
            else a({0x44, 0x89, 0x7C, 0x24, 0x68});                                              // mov [rsp+0x68], r15d
        };
        if (q.callerFirst) storeCaller();
        a({0x4C, 0x8D, 0x25}).Rel(tag);  // lea r12, [rip+tag]
        if (!q.callerFirst) storeCaller();
        if (q.storeTag) a({0x4C, 0x89, 0x64, 0x24, 0x58});  // mov [rsp+0x58], r12
        a({0x48, 0x8B, 0x05}).Rel(env)                                   // mov rax, [rip+gEnv]
            ({0x48, 0x8B, 0x48, q.field})                                // mov rcx, [rax+field]
            ({0x48, 0x8B, 0x01})                                         // mov rax, [rcx]
            ({0xFF, static_cast<std::uint8_t>(q.otherRegister ? 0x92 : 0x90)}).U32(q.slot)  // call [rax or rdx+slot]
            ({0xC3})                                                     // ret
            .Place(img);
    };
    {
        Image img;
        const std::uintptr_t env = img.Data(8);
        const std::uintptr_t tag = img.String("RayWorldIntersection(Game)");
        flatQuery(img, env, tag, {});
        flatQuery(img, env, tag, {.callerFirst = true});
        flatQuery(img, env, tag, {.caller = std::nullopt});
        std::string why;
        const auto w = cry::PhysicalWorldThroughEnv(img, img.module, why);
        CHECK(w && w->global == env && w->envOffset == 0x58u && w->slot == 0xE8 && w->caller == 1 && w->flatArgs);
        if (!w) std::printf("  why: %s\n", why.c_str());
    }
    {
        // Two fields of the environment called as the query: neither is taken.
        Image img;
        const std::uintptr_t env = img.Data(8);
        const std::uintptr_t tag = img.String("RayWorldIntersection(Game)");
        flatQuery(img, env, tag, {});
        flatQuery(img, env, tag, {.field = 0x60});
        std::string why;
        CHECK(!cry::PhysicalWorldThroughEnv(img, img.module, why) &&
              why.find("2 different slots, globals or fields") != std::string::npos);
    }
    {
        // Callers 1 and 2 once each: neither is taken.
        Image img;
        const std::uintptr_t env = img.Data(8);
        const std::uintptr_t tag = img.String("RayWorldIntersection(Game)");
        flatQuery(img, env, tag, {});
        flatQuery(img, env, tag, {.caller = 2});
        std::string why;
        CHECK(!cry::PhysicalWorldThroughEnv(img, img.module, why) &&
              why.find("no caller as an immediate more often than any other") != std::string::npos);
    }
    {
        // No tag stored as the twelfth argument, a gEnv in read-only data, a
        // call through a register not loaded from [rcx]: none is a query.
        const std::string none = "no tagged ray query passes its tag as the twelfth argument";
        Image img;
        const std::uintptr_t env = img.Data(8);
        const std::uintptr_t tag = img.String("RayWorldIntersection(Game)");
        flatQuery(img, env, tag, {.storeTag = false});
        flatQuery(img, img.Table(1), tag, {});
        flatQuery(img, env, tag, {.otherRegister = true});
        std::string why;
        CHECK(!cry::PhysicalWorldThroughEnv(img, img.module, why) && why.find(none) == 0);
    }
    // RTTI with signature 0 and no RVA of its own in the locator, its class
    // descriptor naming `bases` bases and starting with `chdFirst`, its type
    // descriptor's name decorated as MSVC does or not.
    const auto oldRtti = [](Image& img, std::uint32_t bases, std::uint32_t chdFirst = 0, bool decorated = true) {
        const auto put = [&](std::uintptr_t at, std::initializer_list<std::uint32_t> words) {
            std::vector<std::uint8_t> b;
            for (const std::uint32_t w : words) Append32(b, w);
            img.Put(at, b);
        };
        std::uintptr_t td = 0;
        if (decorated) {
            td = TypeDescriptor(img, "CViewSystem");
        } else {
            td = img.Data(0x20);
            img.Put(td + 0x10, {'C', 'V', 'i', 'e', 'w', 0});
        }
        const std::uintptr_t array = img.Table(1);
        put(array, {0x10});
        const std::uintptr_t chd = img.Table(2);
        put(chd, {chdFirst, 0, bases, static_cast<std::uint32_t>(array - Image::kBase)});
        const std::uintptr_t col = img.Table(3);
        put(col, {0, 0, 0, static_cast<std::uint32_t>(td - Image::kBase), static_cast<std::uint32_t>(chd - Image::kBase), 0});
        const std::uintptr_t vt = img.Table(2) + 8;
        img.PutQword(vt - 8, col);
        img.PutQword(vt, img.Function({0xC3}));
        return vt;
    };
    {
        Image img;
        const std::uintptr_t vt = oldRtti(img, 1);
        std::string why;
        CHECK(cry::RttiVtable(img, img.module, "CViewSystem", why) == vt);
        CHECK(cry::AllRttiVtables(img, img.module) == std::vector<std::uintptr_t>{vt});
        if (!why.empty()) std::printf("  why: %s\n", why.c_str());
    }
    {
        // A class descriptor naming no bases is none.
        Image img;
        oldRtti(img, 0);
        std::string why;
        CHECK(cry::RttiVtable(img, img.module, "CViewSystem", why) == 0 &&
              why.find("0 complete object locators at offset 0") != std::string::npos);
    }
    {
        // A class descriptor not starting with 0 is none.
        Image img;
        oldRtti(img, 1, 1);
        std::string why;
        CHECK(cry::RttiVtable(img, img.module, "CViewSystem", why) == 0 &&
              why.find("0 complete object locators at offset 0") != std::string::npos);
    }
    {
        // A type descriptor whose name is not decorated is none.
        Image img;
        oldRtti(img, 1, 0, false);
        CHECK(cry::AllRttiVtables(img, img.module).empty());
    }
}

// The places that drawing the world twice takes (cry_eye_sites.h).
void EyeSitesTests() {
    std::printf("eye sites\n");
    const auto why = [](const Image& img, const char* shape) -> std::string {
        const std::vector<cry::Code> code = cry::ReadCode(img, img.module);
        try {
            cry::eye_sites::Only({img, img.module, img, code}, shape, "the thing");
        } catch (const std::runtime_error& e) {
            return e.what();
        }
        return "";
    };
    Image img;
    const std::uintptr_t at = img.Function({0x48, 0x48, 0x8B, 0x0D, 1, 2, 3, 4, 0xC3});
    const std::vector<cry::Code> code = cry::ReadCode(img, img.module);
    CHECK(cry::eye_sites::Only({img, img.module, img, code}, "48 8B 0D ? ? ? ? C3", "the thing") == at + 1);
    CHECK(why(img, "48 8B 0E ? ? ? ? C3") == "nothing in the game looks like the thing");
    // A shape that would run past the end of the code is not looked for there.
    img.Put(Image::kBase + Image::kCode - 3, {0x48, 0x8B, 0x0D});
    CHECK(why(img, "48 8B 0D ? ? ? ? C3").empty());
    img.Function({0x48, 0x8B, 0x0D, 9, 9, 9, 9, 0xC3});
    CHECK(why(img, "48 8B 0D ? ? ? ? C3") == "more than one place looks like the thing");
    // An engine with none of it says what is missing first, and nothing is drawn twice.
    const std::vector<cry::Code> all = cry::ReadCode(img, img.module);
    std::string first;
    try {
        cry::eye_sites::Find({img, img.module, img, all});
    } catch (const std::runtime_error& e) {
        first = e.what();
    }
    CHECK(first == "nothing draws the world by its name");
    std::string movies;
    try {
        cry::eye_sites::FindMovies({img, img.module, img, all});
    } catch (const std::runtime_error& e) {
        movies = e.what();
    }
    CHECK(movies == "nothing in the game looks like the drawing of a Flash movie");
}

struct InstalledBuild {
    const char* game;
    std::uint32_t timeDateStamp, sizeOfImage;
    const char* profile;
    std::uint32_t framework, getClientActor, getClientEntity;  // an RVA, vtable byte offsets
    std::optional<cry::LookIk> look;
    std::optional<cry::HudCursor> hud;
    std::map<std::string, cry::value::Chain> values;
    std::uint32_t cameraSize;
    std::uint32_t passInfo, renderingCamera, cullPrep, magnetismTest;
    std::optional<cry::HeadLight> light;
    std::optional<cry::FlashReticle> reticle;
    std::uint32_t trackedCall, cleanCall, cleanReader;
    std::uint32_t occlusionPrep;
    std::optional<cry::HudProjection> hudProjection;
};

// What game discovery must find on the builds installed here: the values the
// profiles once pinned for them. KCD2's chains were pinned from the game interface
// global 0x549D388 and its framework at +0x8; CCryAction's constructor stores
// itself both in 0x5497F70 (at 0x1865EBB) and at that +0x8 (at 0x1865EDF), so
// discovery's root is the same object one read sooner. KCD2's pinned
// "charging" query is answered only by the reloading state, and is named for
// it. KCD2's HUD has a fourth cursor call, returning to 0x2A02B08 in mode 3,
// which its pin left out and its profile's modes leave out; KCD1's pin and
// modes hold the same call (0x1072392). The look blender's Prepare and
// SetTarget, KCD1's `paused`, KCD2's sizeof(CCamera) and Prey's framework were
// never pinned: those are what discovery found when this was written. KCD2's
// HUD projection was not pinned either; it is the bubble update's call of
// CD3D9Renderer +0x308, read in the exe file by hand (2026-11-07).
// The Game Pass (GDK) rows hold the fleet mods' src/builds/gdk_offsets.cpp pins
// (KCD1 kGdkProfile_20260401, KCD2 kGdkProfile_20260622), which discovery found
// value for value on 2026-11-26. Where the fleet pinned nothing, the value was
// checked against the Steam build's: the look blender's Prepare and SetTarget
// and KCD2's HUD projection decode to the same instructions, KCD1's rendering
// camera, magnetism test and IsDead have the same references and callers, and
// KCD2's framework root is stored by the CCryAction constructor (0x1324CBB),
// which writes the same object at +0x8 of the game interface global 0x555BBB8.
std::vector<InstalledBuild> InstalledBuilds() {
    using Step = cry::value::Step;
    const auto vcall = [](std::uint32_t slot, std::optional<std::int64_t> arg = std::nullopt) {
        return Step{Step::Kind::VCall, slot, arg};
    };
    const auto read = [](std::uint32_t field) { return Step{Step::Kind::Read, field, std::nullopt}; };
    const auto call = [](std::uint32_t rva) { return Step{Step::Kind::Call, rva, std::nullopt}; };
    return {
        {"Kingdom Come: Deliverance II, Steam", 0x6A350E20, 0x05B2D000, "KingdomComeDeliverance2.toml", 0x5497F70, 0x200,
         0x210,
         cry::LookIk{cry::value::Chain{0x5497F70, {vcall(0x210), vcall(0x328, 0), vcall(0x30), read(0xD0)}}, 0x4BCC40, 0xC4F088,
                     0x20, 0x48},
         cry::HudCursor{0x9A85D4, {0x7F44F0, 0x89B715, 0x89B998}, 0x492D908, 0x238, 0x230, {0x7F44F0, 0x89B998}},
         {{"paused", {0x5497F70, {vcall(0x78)}}},
          {"cutscene", {0x5497F70, {vcall(0xE8), vcall(0x98)}}},
          {"dead", {0x5497F70, {vcall(0x200), vcall(0x130)}}},
          {"aiming", {0x5497F70, {vcall(0x200), read(0x280), vcall(0x70, 4), call(0x14DBD20)}}},
          {"reloading", {0x5497F70, {vcall(0x200), read(0x280), vcall(0x70, 4), call(0x13453D4)}}}},
         0x310, 0, 0, 0, 0, std::nullopt, std::nullopt, 0, 0, 0, 0x4E4C50,
         cry::HudProjection{0x492D908, 0x308, 0x492D8C8, {0x9356D8}, {0x5E0647}}},
        {"Kingdom Come: Deliverance, Steam", 0x69CCD815, 0x039EB000, "KingdomComeDeliverance.toml", 0x3785D88, 0x220, 0x230,
         cry::LookIk{cry::value::Chain{0x3785D88, {vcall(0x230), vcall(0x2F0, 0), vcall(0x30), read(0xD0)}}, 0x4AEFC4,
                     0x594214, 0x20, 0x48},
         cry::HudCursor{0x61BB20, {0x20AC4A, 0x1071ED5, 0x107223B, 0x1072392}, 0x29D17C0, 0x230, 0x228},
         {{"paused", {0x3785D88, {vcall(0x78)}}}, {"cutscene", {0x3785D88, {vcall(0xE8), vcall(0x98)}}},
          {"dead", {0x3785D88, {vcall(0x220), call(0x36DB90)}}}},
         0x260, 0x353CD8, 0x3018510, 0x2D7E34, 0x2DFF98, std::nullopt, std::nullopt, 0, 0, 0, 0, std::nullopt},
        {"Kingdom Come: Deliverance II, Game Pass", 0x6A391F7B, 0x05BF2000, "KingdomComeDeliverance2.toml", 0x55567C0, 0x200,
         0x210,
         cry::LookIk{cry::value::Chain{0x55567C0, {vcall(0x210), vcall(0x328, 0), vcall(0x30), read(0xD0)}}, 0x4950F0, 0x9832C8,
                     0x20, 0x48},
         cry::HudCursor{0x907154, {0x8A3D8C, 0xCA0F05, 0xCA1188}, 0x49D7008, 0x238, 0x230, {0x8A3D8C, 0xCA1188}},
         {{"paused", {0x55567C0, {vcall(0x78)}}},
          {"cutscene", {0x55567C0, {vcall(0xE8), vcall(0x98)}}},
          {"dead", {0x55567C0, {vcall(0x200), vcall(0x130)}}},
          {"aiming", {0x55567C0, {vcall(0x200), read(0x280), vcall(0x70, 4), call(0x14BA1F4)}}},
          {"reloading", {0x55567C0, {vcall(0x200), read(0x280), vcall(0x70, 4), call(0x13361CC)}}}},
         0x310, 0, 0, 0, 0, std::nullopt, std::nullopt, 0, 0, 0, 0x4B0040,
         cry::HudProjection{0x49D7008, 0x308, 0x49D6FC8, {0x81AB10}, {0x594F67}}},
        {"Kingdom Come: Deliverance, Game Pass", 0x69CCF8C1, 0x03A77000, "KingdomComeDeliverance.toml", 0x380D978, 0x220, 0x230,
         cry::LookIk{cry::value::Chain{0x380D978, {vcall(0x230), vcall(0x2F0, 0), vcall(0x30), read(0xD0)}}, 0x4BFBD4,
                     0x5810C4, 0x20, 0x48},
         cry::HudCursor{0x620930, {0x20B34A, 0x10D389D, 0x10D3C03, 0x10D3D5A}, 0x2A55C40, 0x230, 0x228},
         {{"paused", {0x380D978, {vcall(0x78)}}}, {"cutscene", {0x380D978, {vcall(0xE8), vcall(0x98)}}},
          {"dead", {0x380D978, {vcall(0x220), call(0x38D170)}}}},
         0x260, 0x3733B8, 0x30A0110, 0x2F8014, 0x300178, std::nullopt, std::nullopt, 0, 0, 0, 0, std::nullopt},
        {"Prey, Steam", 0x5D1CB240, 0x02E1D000, "Prey.toml", 0x24AB2C8, 0x228, 0x238, std::nullopt, std::nullopt, {}, 0x240,
         0, 0, 0, 0, cry::HeadLight{0x14737B0, 0x38, 0x1E405E8, 0x90AF90, 0x38},
         cry::FlashReticle{0x1665780, 0x11797C0, "reticlePosition", 0x2C16830, 0x2D0}, 0x1667440, 0x1585320, 0x974575, 0x23FFB0,
         std::nullopt},
    };
}

void InstalledGame(const std::string& path) {
    std::printf("installed game %s\n", path.c_str());
    const std::uintptr_t base = cry::tools::MapImage(std::filesystem::path(path).wstring());
    const auto u32 = [&](std::uintptr_t at) {
        std::uint32_t v;
        std::memcpy(&v, reinterpret_cast<const void*>(base + at), 4);
        return v;
    };
    const std::uint32_t nt = u32(0x3C);
    const std::uint32_t stamp = u32(nt + 8), size = u32(nt + 0x50);
    const std::vector<InstalledBuild> builds = InstalledBuilds();
    const auto b = std::find_if(builds.begin(), builds.end(),
                                [&](const InstalledBuild& x) { return x.timeDateStamp == stamp && x.sizeOfImage == size; });
    if (b == builds.end()) {
        CHECK(!"the build is one of those with values to compare");
        std::printf("   time_date_stamp 0x%08X, size_of_image 0x%08X\n", stamp, size);
        return;
    }
    std::printf("   %s\n", b->game);
    const cameraunlock::memory::LoadedModule module(base, cameraunlock::memory::Pages::Copied);
    const cameraunlock::memory::ProcessMemory mem;
    const cry::Result core = cry::Discover(mem, module.Map(), module);
    CHECK(core.found.has_value());
    if (!core.found) {
        std::printf("   core: %s\n", core.why.c_str());
        return;
    }
    // Every build here: Render at +0x48, the FOV drawn with at +0x30 (KCD
    // stores the one asked at +0x34) and width / height at +0x40, the values
    // the fleet mods pinned (found 2026-11-06).
    for (const std::string& line : cry::Describe(*core.found, base)) std::printf("   %s\n", line.c_str());
    CHECK(core.found->renderSlot == 0x48 && core.found->fovField == 0x30 && core.found->ratioField == 0x40);
    // Every build here: the ray query at +0x118 with caller 4, and the
    // physical world 0x78 ahead of the console in gEnv (found 2026-11-04).
    CHECK(core.found->physicalWorld && core.found->physicalWorld->slot == 0x118 &&
          core.found->physicalWorld->caller == 4 && core.found->console && core.found->physicalWorld->global + 0x78 == core.found->console->global);
    // Every build here: GetCVar +0xB8, GetFVal +0x20 and Set(float) +0x40.
    CHECK(core.found->console && core.found->console->getCVar == 0xB8 && core.found->console->getFVal == 0x20 &&
          core.found->console->setFloat == 0x40);
    const cry::Game g = cry::DiscoverGame(mem, module.Map(), module, *core.found, ShippedProfile(b->profile));
    for (const std::string& line : cry::Describe(g, base)) std::printf("   %s\n", line.c_str());
    CHECK(g.framework && g.framework->global - base == b->framework && g.framework->getClientActor == b->getClientActor &&
          g.framework->getClientEntity == b->getClientEntity);
    CHECK(g.lookIk == b->look);
    CHECK(g.hudCursor.has_value() == b->hud.has_value());
    if (g.hudCursor && b->hud)
        CHECK(g.hudCursor->setter == b->hud->setter && g.hudCursor->returns == b->hud->returns && g.hudCursor->dots == b->hud->dots &&
              g.hudCursor->renderer == b->hud->renderer && g.hudCursor->widthSlot == b->hud->widthSlot &&
              g.hudCursor->heightSlot == b->hud->heightSlot);
    CHECK(g.values == b->values);
    CHECK(g.cameraSize == b->cameraSize);
    CHECK(g.pass.builder == b->passInfo && g.pass.renderingCamera == b->renderingCamera && g.pass.cullPrep == b->cullPrep);
    CHECK(g.magnetismTest == b->magnetismTest);
    CHECK(g.headLight == b->light);
    CHECK(g.flashReticle == b->reticle);
    CHECK(g.trackedCall == b->trackedCall && g.cleanCall == b->cleanCall);
    CHECK(g.occlusionPrep == b->occlusionPrep);
    CHECK(g.hudProjection == b->hudProjection);
    CHECK((core.found->body ? core.found->body->viewCameraReturn - base : 0) == b->cleanReader);
    const std::vector<cry::Code> code = cry::ReadCode(mem, module.Map());
    std::string eyes;
    try {
        const cry::eye_sites::Sites s = cry::eye_sites::Find({mem, module.Map(), module, code});
        for (const std::string& line : cry::eye_sites::Describe(s, base)) std::printf("   %s\n", line.c_str());
        CHECK(b->hudProjection && s.renderer - base == b->hudProjection->renderer);
        const cry::eye_sites::MovieSites movies = cry::eye_sites::FindMovies({mem, module.Map(), module, code});
        std::printf("   two eyes: a movie is drawn at RVA %s and begins at RVA %s\n", cry::Hex(movies.draw - base).c_str(), cry::Hex(movies.begin - base).c_str());
        if (b->timeDateStamp == 0x6A350E20) CHECK(movies.draw - base == 0x3FA7D4 && movies.begin - base == 0x4E901C);
        // Read by hand in the Steam build, and what the world was drawn a second time through in it (2026-12-29).
        if (b->timeDateStamp == 0x6A350E20)
            CHECK(s.drawWorld - base == 0x43EBC8 && s.makePass - base == 0x43E940 && s.giveOutput - base == 0x864A30 && s.copyShared - base == 0x39AE88 &&
                  s.lookAtOutput - base == 0xC1931C && s.sizeView - base == 0xC19470 && s.viewport - base == 0x4E88F8 && s.drawView - base == 0x864728 &&
                  s.step - base == 0x749774 && s.askScreen - base == 0x8968C8 && s.makeEffects - base == 0x747590 && s.effectsOwner - base == 0x547DB60 &&
                  s.culls - base == 0x42F5C4 && s.askedToWait - base == 0x4E6115 && s.addFog - base == 0x65ABC4 && s.fogOf - base == 0x576200 && s.jobs - base == 0x492D928 && s.objects - base == 0x5496FB0 && s.screenOf - base == 0x4E8BB0 && s.lightReads[0][0] - base == 0x57829D && s.lightReads[1][1] - base == 0x57A927 && s.lightReads[2][1] - base == 0x57C22B && s.resize - base == 0xC1A0B4 && s.upscales - base == 0xC18E74 && s.drawnWidth - base == 0x547DB50 && s.drawnHeight - base == 0x547DB54 && s.keepDrawn - base == 0x43FEA4 && s.beginPipeline - base == 0xC17A1C && s.lightDone - base == 0x491D2E8 && s.copyCamera - base == 0x4FC660 && s.assignCamera - base == 0x426E80 && s.makeTexture - base == 0x89135C &&
                  s.makeOutput - base == 0x1DEFB30 && s.newPipeline == 0x118 && s.sizePipeline == 0x120 && s.pipelineOf == 0x140);
    } catch (const std::runtime_error& e) {
        eyes = e.what();
        std::printf("   two eyes: %s\n", e.what());
    }
    CHECK(eyes.empty() == (std::string(b->profile) == "KingdomComeDeliverance2.toml"));
}

// Every shipped profile parses and names its game and executable.
void ShippedProfileTests() {
    std::printf("shipped profiles\n");
    int shipped = 0;
    for (const auto& entry : ShippedProfiles(UHT_PROFILES_DIR)) {
        if (entry.path().extension() != ".toml") continue;
        ++shipped;
        std::ifstream in(entry.path(), std::ios::binary);
        std::ostringstream text;
        text << in.rdbuf();
        try {
            const cry::profile::Profile p = cry::profile::Parse(text.str(), entry.path().filename().string());
            CHECK(!p.name.empty());
            CHECK(p.exes.size() == 1);
        } catch (const std::exception& e) {
            CHECK(!"a shipped profile parses");
            std::printf("   %s: %s\n", entry.path().filename().string().c_str(), e.what());
        }
    }
    CHECK(shipped > 0);
    // Each game that runs KingdomCome.exe is told apart by its ProductName.
    const std::wstring dir = std::filesystem::path(UHT_PROFILES_DIR).wstring();
    const auto product = [](const char* name) {
        return [name] { return uht::profile::ExeFacts{L"C:\\no such folder", name}; };
    };
    CHECK(cry::profile::Load(dir, L"KingdomCome.exe", product("KCD")).name == "Kingdom Come: Deliverance");
    CHECK(cry::profile::Load(dir, L"kingdomcome.exe", product("KCD2")).name == "Kingdom Come: Deliverance II");
    // What an eye's last picture hides is left out. Moved by the engine's own way, that took a wall out of a headset's view. With
    // nothing hidden the engine drew five times as much, at less than half the speed.
    {
        using cry::profile::Eyes;
        const cry::profile::Profile p = cry::profile::Load(dir, L"kingdomcome.exe", product("KCD2"));
        const auto moved = std::ranges::find(p.cvars, "wh_e_CoverageBufferReprojMethod", &cry::profile::CVarHold::name);
        CHECK(moved != p.cvars.end() && moved->value == 0.0 && cry::profile::Holds(*moved, true, 1, Eyes::Vr) && !cry::profile::Holds(*moved, true, 1, Eyes::Stereo) &&
              !cry::profile::Holds(*moved, true, 1, Eyes::Flat));
        CHECK(std::ranges::find(p.cvars, "e_CoverageBufferReproj", &cry::profile::CVarHold::name) == p.cvars.end());
    }
    const cry::profile::Profile unknown = cry::profile::Load(dir, L"KingdomCome.exe", product("KCD3"));
    CHECK(unknown.source == "engine defaults");
    CHECK(unknown.gates.size() == 1 && unknown.gates[0].path == "multiplayer" &&
          unknown.gates[0].kind == cry::profile::Gate::Kind::WhileTrue);
    CHECK(cry::profile::Load(dir, L"Prey.exe", product("")).name == "Prey");
    CHECK(cry::profile::Load(dir, L"Prey.exe", product("")).body.has_value());
}

}  // namespace

// The head's place, the lens around both eyes, and the panel that the HUD hangs on, by numbers worked out by hand.
// The engine's callers go on with the rcx, rdx, r8 and r9 that they had before the call.
void ScreenStubTests() {
    // mov rax, rcx; ret, as the renderer's own answer: of what it is given.
    // Then: mov rdx, r9; mov r8, r9; call [stub]; cmp rdx, r9; jne; cmp r8, r9; jne; ret; and 0 where one was written.
    auto* const at = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    const cry::ScreenDetour detour = cry::ScreenDetour::Make();
    const std::uint8_t own[] = {0x48, 0x89, 0xC8, 0xC3};
    std::vector<std::uint8_t> caller = {0x48, 0x83, 0xEC, 0x28, 0x4C, 0x89, 0xCA, 0x4D, 0x89, 0xC8, 0x49, 0xBA};
    for (int i = 0; i < 8; ++i) caller.push_back(static_cast<std::uint8_t>(reinterpret_cast<std::uintptr_t>(detour.code) >> (8 * i)));
    for (const int b : {0x41, 0xFF, 0xD2, 0x48, 0x83, 0xC4, 0x28, 0x4C, 0x39, 0xCA, 0x75, 0x06, 0x4D, 0x39, 0xC8, 0x75, 0x01, 0xC3, 0x31, 0xC0, 0xC3})
        caller.push_back(static_cast<std::uint8_t>(b));
    std::memcpy(at, own, sizeof own);
    std::memcpy(at + 0x100, caller.data(), caller.size());
    detour.data->original = at;
    const auto ask = reinterpret_cast<void*(__fastcall*)(const void*, void*, void*, std::uintptr_t)>(at + 0x100);
    int theirs = 0, ours = 0;
    CHECK(ask(&theirs, nullptr, nullptr, 0x1122334455667788) == &theirs);
    detour.data->screen = &ours;
    CHECK(ask(&theirs, nullptr, nullptr, 0x1122334455667788) == &theirs);
    detour.data->thread = GetCurrentThreadId();
    CHECK(ask(&theirs, nullptr, nullptr, 0x1122334455667788) == &ours);
    void* elsewhere = nullptr;
    std::thread([&] { elsewhere = ask(&theirs, nullptr, nullptr, 0x1122334455667788); }).join();
    CHECK(elsewhere == &theirs);
    detour.data->thread = 0;
    CHECK(ask(&theirs, nullptr, nullptr, 0x1122334455667788) == &theirs);
    VirtualFree(at, 0, MEM_RELEASE);
}

// With the head turned and leant, each eye's mark is where that eye sees the point the clean aim goes to.
void AimMarkTests() {
    namespace cu = ::cameraunlock::unreal;
    vr::View v;
    v.id = 1;
    const double half = 25 * std::numbers::pi / 360;
    v.head.turn[1] = static_cast<float>(std::sin(half)), v.head.turn[3] = static_cast<float>(std::cos(half));
    v.head.at[0] = -0.25f;
    v.eyes[0].fromHead.turn[3] = v.eyes[1].fromHead.turn[3] = 1;
    v.eyes[0].fromHead.at[0] = -0.032f, v.eyes[1].fromHead.at[0] = 0.032f;
    const cu::FVector from{100, 200, 300};
    for (const double metres : {1.5, 20.0}) {
        const headset::Place head = headset::Head(v, {0, 0, 0, 1}, from, headset::Lean(v, {0, 0, 0, 1}, 100));
        const std::array eyes{headset::EyeOf(v, 0, head, 100), headset::EyeOf(v, 1, head, 100)};
        CHECK(std::fabs(head.at.Y - from.Y + 25) < 0.01);
        vr::AimDepth depth;
        const auto marks = headset::AimMarks(eyes, from, {1, 0, 0}, 100, metres * 100, depth, 1000);
        for (std::size_t i = 0; i < 2; ++i) {
            const cu::FVector there = cu::QuatRotateVec(eyes[i].turn, {1, marks[i].right, marks[i].up});
            const double times = (from.X + metres * 100 - eyes[i].at.X) / there.X;
            CHECK(marks[i].shown && marks[i].right > 0.3f && std::fabs(eyes[i].at.Y + there.Y * times - from.Y) < 0.05 &&
                  std::fabs(eyes[i].at.Z + there.Z * times - from.Z) < 0.05);
        }
    }

    // Eyes that are raised look through a panel that is where it was.
    const auto panelOf = [&] { return cry::eyes::PanelOf(v, {0, 0, 0, 1}, headset::Head(v, {0, 0, 0, 1}, from, headset::Plus(headset::Rise(v, {0, 0, 0, 1}, 100), headset::Lean(v, {0, 0, 0, 1}, 100))), 16.0f / 9); };
    const cry::eyes::Panel low = panelOf();
    v.head.at[1] += 0.2f, v.raise = 0.2f;
    const cry::eyes::Panel high = panelOf();
    CHECK(std::fabs(high.edges.up - low.edges.up) < 1e-6f && std::fabs(high.edges.down - low.edges.down) < 1e-6f);
    CHECK(std::fabs(high.camera[11] - low.camera[11]) > 0.1f);

    using cry::hud::OnThePanel;
    CHECK((OnThePanel(true, 0.5f, 0.5f, 640, 360, 8) == std::array{-640.0f, -360.0f}));
    CHECK((OnThePanel(false, 0.25f, 0.5f, 640, 360, 8) == std::array{160.0f, 180.0f}));
    CHECK((OnThePanel(false, -3, 7, 640, 360, 8) == std::array{8.0f, 352.0f}));
}

// mov eax, [number]; ret: it reads another number once it is told to.
// A thing that both eyes share has the place that the eye drawn last gave it. It is to be good for the other eye as well.
void FogListTests() {
    using namespace cry::eyes;
    const auto fog = [](int n) { return Fog{static_cast<float>(n), 1, 2, 0.5f}; };
    auto list = std::make_unique<FogList>();
    list->Next();
    std::uint16_t thing = list->Add(fog(1).data());
    const std::uint16_t left = thing;
    // The right eye has more in it than the left.
    for (int n = 2; n < 40; ++n) thing = list->Add(fog(n).data());
    CHECK(FogList::Has(left) && FogList::Has(thing) && thing != left);
    CHECK(list->At(left) == fog(1) && list->At(thing) == fog(39));
    // The renderer reads them up to three frames later.
    for (std::uint32_t frame = 1; frame < FogList::kFrames; ++frame) {
        list->Next();
        const std::uint16_t other = list->Add(fog(100).data());
        CHECK(other != left && list->At(other) == fog(100) && list->At(left) == fog(1) && list->At(thing) == fog(39));
    }
    list->Next();
    std::uint16_t last = 0;
    for (std::uint32_t n = 0; n < FogList::kMost; ++n) last = list->Add(fog(7).data());
    CHECK(FogList::Has(last) && list->At(last) == fog(7) && list->Add(fog(8).data()) == 0);
    CHECK(list->Next() && !list->Next());
    // Whatever a place says, it is one in the list.
    CHECK((list->At(0xFFFF), true) && (0xFFFF & ~FogList::kOurs) < static_cast<int>(FogList::kFrames * FogList::kMost));
    CHECK(!InList(0, 5) && InList(1, 5) && InList(5, 5) && !InList(6, 5) && !InList(1, 0));
}

// What is detoured to writes every register that a function may. Its caller still has all but rax.
void KeptRegistersTests() {
    auto* const at = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    // rcx, rdx, r8 to r11 and xmm0 to xmm5 at 0, and 0x1234 back.
    const std::uint8_t writes[] = {0x31, 0xC9, 0x31, 0xD2, 0x45, 0x31, 0xC0, 0x45, 0x31, 0xC9, 0x45, 0x31, 0xD2, 0x45, 0x31, 0xDB, 0x0F, 0x57, 0xC0, 0x0F, 0x57, 0xC9,
                                   0x0F, 0x57, 0xD2, 0x0F, 0x57, 0xDB, 0x0F, 0x57, 0xE4, 0x0F, 0x57, 0xED, 0xB8, 0x34, 0x12, 0, 0, 0xC3};
    std::memcpy(at, writes, sizeof writes);
    const auto asks = [at](const void* function, std::size_t to) {
        // Puts its fourth argument in rbx, rcx, rdx, r8 to r11, xmm0 and xmm5, and calls.
        std::vector<std::uint8_t> c = {0x53, 0x48, 0x83, 0xEC, 0x20, 0x4C, 0x89, 0xCB, 0x4D, 0x89, 0xCA, 0x4D, 0x89, 0xCB, 0x4C, 0x89, 0xC9, 0x4C, 0x89, 0xCA,
                                       0x4D, 0x89, 0xC8, 0x66, 0x49, 0x0F, 0x6E, 0xC1, 0x66, 0x49, 0x0F, 0x6E, 0xE9, 0x48, 0xB8};
        for (int i = 0; i < 8; ++i) c.push_back(static_cast<std::uint8_t>(reinterpret_cast<std::uintptr_t>(function) >> (8 * i)));
        // rax as it came back, or 0 if any of those is not what rbx has.
        for (const int b : {0xFF, 0xD0, 0x48, 0x31, 0xD9, 0x48, 0x31, 0xDA, 0x49, 0x31, 0xD8, 0x49, 0x31, 0xD9, 0x49, 0x31, 0xDA, 0x49, 0x31, 0xDB, 0x48, 0x09, 0xD1,
                            0x4C, 0x09, 0xC1, 0x4C, 0x09, 0xC9, 0x4C, 0x09, 0xD1, 0x4C, 0x09, 0xD9, 0x66, 0x48, 0x0F, 0x7E, 0xC2, 0x48, 0x31, 0xDA, 0x48, 0x09, 0xD1,
                            0x66, 0x48, 0x0F, 0x7E, 0xEA, 0x48, 0x31, 0xDA, 0x48, 0x09, 0xD1, 0x48, 0x85, 0xC9, 0x74, 0x02, 0x31, 0xC0, 0x48, 0x83, 0xC4, 0x20, 0x5B, 0xC3})
            c.push_back(static_cast<std::uint8_t>(b));
        std::memcpy(at + to, c.data(), c.size());
        return reinterpret_cast<int(__fastcall*)(void*, void*, void*, std::uint64_t)>(at + to)(nullptr, nullptr, nullptr, 0x1122334455667788);
    };
    CHECK(asks(at, 0x100) == 0);
    CHECK(asks(cry::KeepingRegisters(at), 0x200) == 0x1234);
    VirtualFree(at, 0, MEM_RELEASE);
}

// The picture that the world is culled by is never one from before the last change, however short that was.
void CulledByTests() {
    cry::eyes::CulledBy by;
    const auto draws = [&by](bool eye, int frames) { for (int i = 0; i < frames; ++i) by.Drew(eye); };
    constexpr int kFrames = cry::eyes::CulledBy::kFrames;
    CHECK(!by.Eye());
    draws(false, 100);
    CHECK(!by.Eye());
    draws(true, kFrames - 1);
    CHECK(!by.Eye());
    draws(true, 1);
    CHECK(by.Eye());
    // A menu that is up for a moment.
    draws(false, kFrames - 1);
    CHECK(by.Eye());
    draws(true, 1);
    CHECK(by.Eye());
    draws(false, kFrames);
    CHECK(!by.Eye());
    // And VR that is on for a moment.
    draws(true, kFrames - 1);
    draws(false, 1);
    CHECK(!by.Eye());
}

void NearNumbersTests() {
    auto* const code = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    const std::uint8_t reads[] = {0x8B, 0x05, 0xFA, 0x07, 0, 0, 0xC3};
    std::memcpy(code, reads, sizeof reads);
    const int theirs = 1280;
    std::memcpy(code + 0x800, &theirs, 4);
    DWORD old = 0;
    CHECK(VirtualProtect(code, 0x1000, PAGE_EXECUTE_READ, &old));
    const auto read = reinterpret_cast<int (*)()>(code);
    CHECK(read() == 1280);
    auto* const ours = static_cast<int*>(cry::near_numbers::Page(reinterpret_cast<std::uintptr_t>(code), 0x1000));
    ours[1] = 2064;
    cry::near_numbers::Name(code + 2, &ours[1]);
    CHECK(read() == 2064);
    MEMORY_BASIC_INFORMATION is{};
    CHECK(VirtualQuery(code, &is, sizeof is) && is.Protect == PAGE_EXECUTE_READ);
    CHECK(!std::memcmp(code + 0x800, &theirs, 4));
    bool refused = false;
    try {
        cry::near_numbers::Name(code + 2, code + 0x100000000);
    } catch (const std::runtime_error&) {
        refused = true;
    }
    CHECK(refused && read() == 2064);
}

void EyesMathTests() {
    namespace eyes = cry::eyes;
    const auto near2 = [](double a, double b) { return std::fabs(a - b) < 1e-3; };
    vr::View v;
    v.id = 1;
    v.head.turn[3] = v.eyes[0].fromHead.turn[3] = v.eyes[1].fromHead.turn[3] = 1;
    v.eyes[0].fromHead.at[0] = -0.032f;
    v.eyes[1].fromHead.at[0] = 0.032f;
    const auto edge = [](double tangent) { return static_cast<float>(std::atan(tangent)); };
    v.eyes[0].fov = {edge(-1.2), edge(0.9), edge(1.0), edge(-1.1)};
    v.eyes[1].fov = {edge(-0.9), edge(1.2), edge(1.0), edge(-1.1)};
    const vr::Edges around = eyes::Around(v);
    CHECK(near2(around.left, -1.2) && near2(around.right, 1.2) && near2(around.up, 1.1) && near2(around.down, -1.1));

    // Two and a half metres east and up of the origin, facing north as an unturned CryEngine camera does.
    float north[12]{1, 0, 0, 2.5f, 0, 1, 0, 0, 0, 0, 1, 2.5f};
    Vec3 eye;
    Rot facing;
    cry::frame::FromMatrix(north, eye, facing);
    const ::cameraunlock::unreal::FQuat4d base = headset::Base({facing.pitch, facing.yaw, facing.roll});
    const headset::Place head = headset::Head(v, base, {eye.x, eye.y, eye.z}, headset::Lean(v, base, 100));
    const eyes::Matrix middle = eyes::MatrixOf(head);
    for (std::size_t i = 0; i < 12; ++i) CHECK(near2(middle[i], north[i]));
    // The right eye is to the right, which is east here.
    CHECK(near2(eyes::MatrixOf(headset::EyeOf(v, 0, head, 100))[3], 2.5 - 0.032));
    CHECK(near2(eyes::MatrixOf(headset::EyeOf(v, 1, head, 100))[3], 2.5 + 0.032));

    // What the game lays over its whole screen reaches every edge of both eyes, and its middle is straight ahead for either.
    v.width = 2100, v.height = 2100;
    const auto covers = [&] {
        const std::array<eyes::Cover, 2> all = eyes::CoversOf(v);
        for (const eyes::Cover& c : all) CHECK(c.left < 0.01f && c.top < 0.01f && c.left + c.width > 2099.99f && c.top + c.height > 2099.99f);
        return all;
    };
    const std::array<eyes::Cover, 2> even = covers();
    CHECK(near2(even[0].left, 0) && near2(even[0].width, 2400) && near2(even[1].left, -300) && near2(even[1].width, 2400));
    CHECK(near2(even[0].left + even[0].width / 2, 1200) && near2(even[1].left + even[1].width / 2, 900));
    CHECK(near2(even[0].top, -100) && near2(even[0].height, 2200) && near2(even[1].top, -100) && near2(even[1].height, 2200));
    // Displays that are turned out by five degrees: straight ahead is nearer to the nose in each.
    const float half = 2.5f * 3.14159265f / 180;
    v.eyes[0].fromHead.turn[1] = std::sin(half), v.eyes[1].fromHead.turn[1] = -std::sin(half);
    v.eyes[0].fromHead.turn[3] = v.eyes[1].fromHead.turn[3] = std::cos(half);
    const std::array<eyes::Cover, 2> turned = covers();
    const double aside = 1000 * std::tan(2 * half);
    CHECK(near2((turned[0].left + turned[0].width / 2 - 1200 - aside) / 1000, 0) && near2((turned[1].left + turned[1].width / 2 - 900 + aside) / 1000, 0));
    v.eyes[0].fromHead.turn[1] = v.eyes[1].fromHead.turn[1] = 0;
    v.eyes[0].fromHead.turn[3] = v.eyes[1].fromHead.turn[3] = 1;
    CHECK((eyes::Covering(even[1], {0, 0, 1920, 1080}, {1920, 1080}) == std::array{-300, -100, 2400, 2200}));
    CHECK((eyes::Covering(even[1], {480, 0, 960, 1080}, {1920, 1080}) == std::array{300, -100, 1200, 2200}));
    CHECK(eyes::CoversTheScreen("Libs/UI/Overlay.gfx") && eyes::CoversTheScreen("libs\\ui\\overlay.gfx") && eyes::CoversTheScreen("Overlay.gfx"));
    CHECK(!eyes::CoversTheScreen("Libs/UI/HUD.gfx") && !eyes::CoversTheScreen("Libs/UI/MenuHelpOverlay.gfx") && !eyes::CoversTheScreen("") && !eyes::CoversTheScreen(nullptr));

    CHECK((eyes::Drawn(2000, 1000, false, 0.5f, 0.5f) == std::array{2000, 1000}));
    CHECK((eyes::Drawn(2001, 1000, true, 0.5f, 0.5f) == std::array{1001, 500}));

    // Neither the left eye's number nor the one it had in the frame before.
    CHECK(eyes::RightNumber(1001) != 1001 && eyes::RightNumber(1001) != 1000);

    // An eye in an eye, as a view that draws another would have it: each goes back to what was there before it.
    int width = 1280, height = 720;
    {
        const eyes::SizeHeld large(width, height, {2064, 2208});
        CHECK(width == 2064 && height == 2208);
        {
            const eyes::SizeHeld smaller(width, height, {1032, 1104});
            CHECK(width == 1032 && height == 1104);
        }
        CHECK(width == 2064 && height == 2208);
    }
    CHECK(width == 1280 && height == 720);

    // What is straight ahead is at the panel's middle, and what is right of it and above it lies right and high.
    const eyes::Panel panel = eyes::PanelOf(v, base, head, 16.0f / 9);
    float x = 0, y = 0;
    const float ahead[3] = {2.5f, 10, 2.5f}, off[3] = {3.5f, 10, 3.0f}, behind[3] = {2.5f, -10, 2.5f};
    CHECK(eyes::OnPanel(panel, ahead, x, y) && near2(x, 0.5) && near2(y, 0.5));
    CHECK(eyes::OnPanel(panel, off, x, y) && x > 0.5f && y < 0.5f);
    CHECK(!eyes::OnPanel(panel, behind, x, y));

    // PointAt is the way back through an even lens.
    const float fov = 1.0f, ratio = 2.0f, up = std::tan(fov / 2);
    const eyes::Panel lens{middle, {-up * ratio, up * ratio, up, -up}};
    for (const auto& [px, py] : {std::pair{0.5f, 0.5f}, std::pair{0.1f, 0.8f}, std::pair{0.95f, 0.2f}}) {
        float point[3];
        eyes::PointAt(middle.data(), fov, ratio, px, py, 10, point);
        CHECK(eyes::OnPanel(lens, point, x, y) && near2(x, px) && near2(y, py));
    }
}

int main() {
    // A crash part way through would otherwise take the buffered FAIL lines with it.
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const auto run = [](const char* name, void (*group)()) {
        try {
            group();
        } catch (const std::exception& e) {
            ++test::g_failures;
            std::printf("FAIL %s threw: %s\n", name, e.what());
        }
    };
    run("CodeTests", CodeTests);
    run("WalkTests", WalkTests);
    run("DiscoveryTests", DiscoveryTests);
    run("PhysicalWorldTests", PhysicalWorldTests);
    run("FrameTests", FrameTests);
    run("ProfileTests", ProfileTests);
    run("StateTests", StateTests);
    run("AimTests", AimTests);
    run("CrosshairAtEveryShapeTests", CrosshairAtEveryShapeTests);
    run("LensTests", LensTests);
    run("EyeLensTests", EyeLensTests);
    run("EyesSwitchTests", EyesSwitchTests);
    run("ScreenStubTests", ScreenStubTests);
    run("EyesMathTests", EyesMathTests);
    run("AimMarkTests", AimMarkTests);
    run("NearNumbersTests", NearNumbersTests);
    run("FogListTests", FogListTests);
    run("CulledByTests", CulledByTests);
    run("KeptRegistersTests", KeptRegistersTests);
    run("EyeSitesTests", EyeSitesTests);
    run("BodyTests", BodyTests);
    run("LightTests", LightTests);
    run("ValueTests", ValueTests);
    run("GameDiscoveryTests", GameDiscoveryTests);
    run("PassTests", PassTests);
    run("OcclusionPrepTests", OcclusionPrepTests);
    run("NamedTests", NamedTests);
    run("HudProjectionTests", HudProjectionTests);
    run("SplitBuildTests", SplitBuildTests);
    run("ShippedProfileTests", ShippedProfileTests);
    run("PreyStageMeasuredTests", PreyStageMeasuredTests);
    const char* dlls = std::getenv("CRY_GAME_DLLS");
    if (!dlls || !*dlls) {
        std::printf("No game DLL named in CRY_GAME_DLLS: the installed-game check did not run.\n");
    } else {
        const std::string list = dlls;
        for (std::size_t start = 0; start <= list.size();) {
            const std::size_t end = list.find(';', start);
            const std::string one = list.substr(start, end == std::string::npos ? std::string::npos : end - start);
            if (!one.empty()) {
                try {
                    InstalledGame(one);
                } catch (const std::exception& e) {
                    ++test::g_failures;
                    std::printf("FAIL InstalledGame %s threw: %s\n", one.c_str(), e.what());
                }
            }
            if (end == std::string::npos) break;
            start = end + 1;
        }
    }
    return test::Tally();
}
