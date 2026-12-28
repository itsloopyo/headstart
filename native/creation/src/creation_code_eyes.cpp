// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "creation_code_internal.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace uht::creation::code {

namespace {

// mov reg, [rip + global], a global in .data; 0 for anything else.
std::uint32_t GlobalInto(const Image& img, const Insn* in, int reg) {
    return in && insn::IsMovRegFromMem(*in, reg) && in->IsRipRelative() && img.Data().Contains(in->RipTarget(), 8) ? in->RipTarget() : 0;
}

bool IsDirectCall(const Image& img, const Insn& in) {
    return in.map == 0 && in.opcode == 0xE8 && in.relative && img.Text().Contains(in.target);
}

std::set<std::uint32_t> Callees(const Image& img, const Insns& body) {
    std::set<std::uint32_t> out;
    for (const Insn& in : body)
        if (IsDirectCall(img, in)) out.insert(in.target);
    return out;
}

// The static of three floats that `body` copies to the translation at `at` of the object a global holds, and that global.
std::pair<std::uint32_t, std::uint32_t> CopiedEye(const Image& img, const Insns& body, std::int64_t at) {
    std::set<std::uint32_t> floats, globals;
    std::set<std::int64_t> stored;
    for (const Insn& in : body) {
        if (insn::IsCall(in)) return {};
        if (IsFloatLoad(in) && in.IsRipRelative()) floats.insert(in.RipTarget());
        else if (IsFloatStore(in) && !in.IsRipRelative()) stored.insert(in.disp);
        else if (const std::uint32_t g = GlobalInto(img, &in, in.reg)) globals.insert(g);
    }
    if (floats.size() != 3 || globals.size() != 1 || stored != std::set<std::int64_t>{at, at + 4, at + 8}) return {};
    const std::uint32_t first = *floats.begin();
    if (floats != std::set<std::uint32_t>{first, first + 4, first + 8} || !img.Data().Contains(first, 12)) return {};
    return {first, *globals.begin()};
}

// A 16-byte store at `at` of an object.
bool StoresFour(const Insns& body, std::int64_t at) {
    for (const Insn& in : body)
        if (in.map == 1 && (in.opcode2 == 0x11 || in.opcode2 == 0x29) && in.rep == 0 && !in.opsize16 && in.HasMemory() && !in.IsRipRelative() &&
            in.disp == at)
            return true;
    return false;
}

// What `body` says of pictures kept in pairs, where it is the function that swaps them.
std::optional<History> ReadHistory(const Insns& body) {
    History h;
    std::array<std::set<std::uint32_t>, 16> numbers;  // the constants a register may hold
    std::array<std::uint32_t, 16> statics{};
    std::optional<std::uint64_t> times;  // the last multiplication by a constant
    int flips = Insn::kNone;
    bool turns = false;
    for (const Insn& in : body) {
        const bool registers = in.has_modrm && in.mod == 3;
        const int written = in.reg;
        if (in.map == 0 && in.opcode == 0x2B && in.HasMemory() && in.base == flips && flips != Insn::kNone && in.index == Insn::kNone && in.disp == 0) {
            const std::set<std::uint32_t>& from = numbers[written];
            if (from == std::set<std::uint32_t>{1}) turns = true;
            else
                for (const std::uint32_t last : from) h.targets.insert({last - 1, last});
        }
        if (in.map == 0 && in.rex_w && registers && (in.opcode == 0x01 || in.opcode == 0x03) && flips == Insn::kNone) {
            const int sum = in.opcode == 0x01 ? in.rm : in.reg;
            if (!numbers[sum].empty()) flips = sum, h.flips = numbers[sum];
        }
        if (in.map == 0 && in.opcode == 0x8B && in.rex_w && in.HasMemory() && in.index >= 0 && in.disp > 0) {
            const auto at = static_cast<std::uint64_t>(in.disp);
            const auto table = [&](int r) { return r >= 0 && r < 16 ? statics[r] : 0; };
            if (in.scale == 8 && table(in.base)) {
                h.table = table(in.base);
                h.readAt = h.readAt ? std::min(h.readAt, at) : at;
            } else if (in.scale == 1 && times && (table(in.base) || table(in.index))) {
                h.depthAt = at;
                h.depthBytes = *times;
            }
        }
        std::set<std::uint32_t> number;
        int to = Insn::kNone;
        std::uint32_t lea = 0;
        if (in.map == 0 && in.opcode >= 0xB8 && in.opcode <= 0xBF && !in.rex_w) {
            to = (in.opcode & 7) | (in.rex_b ? 8 : 0);
            number = {static_cast<std::uint32_t>(in.imm)};
        } else if (in.map == 1 && in.opcode2 >= 0x40 && in.opcode2 <= 0x4F && registers) {
            to = in.reg;
            number = numbers[in.reg];
            number.insert(numbers[in.rm].begin(), numbers[in.rm].end());
        } else if (in.map == 0 && in.opcode == 0x8D && in.IsRipRelative()) {
            to = in.reg;
            lea = in.RipTarget();
        } else if (in.map == 0 && in.opcode == 0x69 && in.has_imm) {
            times = static_cast<std::uint64_t>(in.imm);
        }
        for (int r = 0; r < 16; ++r)
            if (r == to || insn::Clobbers(in, r)) numbers[r].clear(), statics[r] = 0;
        if (to != Insn::kNone) numbers[to] = number, statics[to] = lea;
    }
    if (!turns || h.targets.empty() || !h.table || !h.readAt) return std::nullopt;
    return h;
}

// A call through slot `slot` of a vtable that a register holds.
bool CallsSlot(const Insns& body, int slot) {
    return std::any_of(body.begin(), body.end(), [&](const Insn& in) {
        return in.map == 0 && in.opcode == 0xFF && (in.reg & 7) == 2 && in.HasMemory() && !in.IsRipRelative() && in.index == Insn::kNone && in.disp == slot * 8;
    });
}

// ID3D11DeviceContext's and IDXGISwapChain's.
constexpr int kClearState = 110, kFlush = 111, kResizeBuffers = 13;

}  // namespace

bool FindScreenSize(const Image& img, const Analysis& an, std::uint32_t draw, ScreenSize& out, Fail& fail) {
    ScreenSize s;
    std::set<std::uint32_t> firsts;
    for (const auto& ref : an.RelTo(draw))
        if (const std::uint32_t fn = an.PrimaryOf(ref.site)) firsts.merge(Callees(img, an.Function(fn)));
    std::set<std::pair<std::uint32_t, std::uint32_t>> found;
    for (const std::uint32_t frame : firsts)
        for (const std::uint32_t fn : Callees(img, an.Body(frame)))
            if (const Insns& body = an.Body(fn); CallsSlot(body, kFlush) && CallsSlot(body, kClearState) && CallsSlot(body, kResizeBuffers))
                found.insert({frame, fn});
    if (found.size() != 1) return fail("two eyes: expected one function that starts a frame and has the back buffers resized, found %zu", found.size());
    s.frame = found.begin()->first;
    s.resize = found.begin()->second;
    std::set<std::int64_t> kept;
    for (const Insn& in : an.Function(s.resize)) {
        if (in.map != 0 || !in.HasMemory() || in.index < 0 || in.scale != 8) continue;
        if (!s.swapAt && in.opcode == 0x83 && (in.reg & 7) == 7 && in.rex_w && in.imm == 0) s.swapAt = static_cast<std::uint64_t>(in.disp);
        if (in.opcode == 0x3B && !in.rex_w) kept.insert(in.disp);
    }
    if (!s.swapAt || kept.size() != 2 || *kept.begin() + 4 != *kept.rbegin())
        return fail("two eyes: where %s keeps its window's size was not read (%zu members)", Hex(s.resize).c_str(), kept.size());
    s.windowAt = static_cast<std::uint64_t>(*kept.begin());

    for (const auto& [k, site] : Calls(an.Function(s.frame)))
        if (IsDirectCall(img, an.Function(s.frame)[k])) s.size = StaticArgs(site).first;
    if (!s.size) return fail("two eyes: where %s puts the size it draws at was not read", Hex(s.frame).c_str());
    out = s;
    return true;
}

bool FindHistory(const Image& img, const Analysis& an, std::uint32_t view, History& out, Fail& fail) {
    std::set<std::uint32_t> seen{view}, next{view};
    std::vector<History> found;
    constexpr int kDeep = 4;
    for (int deep = 0; deep < kDeep; ++deep) {
        std::set<std::uint32_t> now;
        for (const std::uint32_t fn : next)
            for (const std::uint32_t callee : Callees(img, an.Function(fn)))
                if (seen.insert(callee).second) now.insert(callee);
        for (const std::uint32_t fn : now)
            if (std::optional<History> h = ReadHistory(an.Function(fn))) {
                h->draw = fn;
                found.push_back(*h);
            }
        next = std::move(now);
    }
    if (found.size() != 1) return fail("two eyes: expected one function that swaps the pictures it keeps, found %zu", found.size());
    out = found.front();
    return true;
}

bool FindEyePasses(const Image& img, const Analysis& an, std::uint64_t frustumAt, std::uint64_t translateAt, EyePasses& out, Fail& fail) {
    EyePasses e;
    std::set<std::uint32_t> found;
    for (const std::uint32_t text : Strings(img, "Clear Lists"))
        for (const auto& ref : an.RipTo(text))
            if (const std::uint32_t fn = an.PrimaryOf(ref.site)) found.insert(fn);
    if (found.size() != 1) return fail("two eyes: expected one function that queues \"Clear Lists\", found %zu", found.size());
    e.view = *found.begin();

    found.clear();
    for (const auto& ref : an.RelTo(e.view))
        if (const std::uint32_t fn = an.PrimaryOf(ref.site)) found.insert(fn);
    if (found.size() != 1) return fail("two eyes: expected one caller of the world's view at %s, found %zu", Hex(e.view).c_str(), found.size());
    e.draw = *found.begin();

    std::set<std::pair<std::uint32_t, std::uint32_t>> eyes;
    for (const std::uint32_t fn : Callees(img, an.Body(e.draw)))
        if (const auto eye = CopiedEye(img, an.Body(fn), static_cast<std::int64_t>(translateAt)); eye.first) eyes.insert(eye);
    if (eyes.size() != 1)
        return fail("two eyes: expected one function that %s calls to put a static eye on a camera, found %zu", Hex(e.draw).c_str(), eyes.size());
    e.armsEye = eyes.begin()->first;
    e.armsCamera = eyes.begin()->second;

    const Insns& view = an.Function(e.view);
    found.clear();
    for (const std::uint32_t fn : Callees(img, view)) {
        const Insns& body = an.Body(fn);
        bool arms = false;
        for (const Insn& in : body) arms = arms || GlobalInto(img, &in, in.reg) == e.armsCamera;
        if (!arms) continue;
        for (const std::uint32_t callee : Callees(img, body))
            if (StoresFour(an.Body(callee), static_cast<std::int64_t>(frustumAt))) found.insert(callee);
    }
    if (found.size() != 1)
        return fail("two eyes: expected one function that sets a camera's frustum for the arms' camera (%s), found %zu (%s)", Hex(e.armsCamera).c_str(),
                    found.size(), List(found).c_str());
    e.setFrustum = *found.begin();
    for (const Insn& in : an.Body(e.setFrustum))
        if (IsDirectCall(img, in)) e.update = in.target;
    if (!e.update) return fail("two eyes: %s, which sets a camera's frustum, updates no camera", Hex(e.setFrustum).c_str());

    std::set<std::pair<std::uint32_t, std::uint32_t>> kept;
    for (const auto& [k, site] : Calls(view)) {
        const Insn* const state = site.writer[kRcx];
        if (!IsDirectCall(img, view[k]) || !state || state->opcode != 0x8D || !state->IsRipRelative()) continue;
        if (GlobalInto(img, site.writer[kRdx], kRdx) == e.armsCamera) kept.insert({state->RipTarget(), view[k].target});
    }
    if (kept.size() != 1) return fail("two eyes: expected one function that keeps the arms' camera's view, found %zu", kept.size());
    e.viewState = kept.begin()->first;
    std::set<std::int64_t> lists, strides;
    Regs regs = Regs::Entry();
    for (const Insn& in : an.Body(kept.begin()->second)) {
        if (in.map == 0 && in.opcode == 0x8D && in.HasMemory() && in.base >= 0 && in.base < 16 && regs.off[in.base] && *regs.off[in.base] == 0 && in.disp > 0)
            lists.insert(in.disp);
        if (in.map == 0 && in.opcode == 0x69 && in.has_imm) strides.insert(in.imm);
        regs.Step(in);
    }
    if (lists.size() != 1 || strides.size() != 1)
        return fail("two eyes: the list of views in %s was not read (%zu members, %zu sizes)", Hex(kept.begin()->second).c_str(), lists.size(), strides.size());
    e.viewsAt = static_cast<std::uint64_t>(*lists.begin());
    e.viewBytes = static_cast<std::uint64_t>(*strides.begin());
    out = e;
    return true;
}

}  // namespace uht::creation::code
