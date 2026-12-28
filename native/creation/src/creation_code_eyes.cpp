// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "creation_code_internal.h"

#include <cstdint>
#include <set>
#include <string>
#include <utility>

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

}  // namespace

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
