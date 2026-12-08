// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "draw_view_find.h"

#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "dti.h"
#include "insn.h"

namespace uht::mtf::draw_view {
namespace {

// The most slots a vtable is read for.
constexpr int kMaxSlots = 96;
// How many instructions in the view getter takes the addresses of its three
// fields, and the projection getter reads the FOV.
constexpr int kViewInsns = 16;
constexpr int kProjectionInsns = 8;
// How many instructions a function is read for its first return.
constexpr int kReturnInsns = 1024;

bool IsCall(const insn::Insn& in) { return in.op == 0xE8 || (in.op == 0xFF && in.modrm && in.reg == 2); }

// The functions of a vtable, up to where the next class's begins.
std::vector<std::uintptr_t> SlotsOf(const image::Image& img, std::uint32_t vtable, const std::set<std::uint32_t>& everyVtable) {
    std::vector<std::uintptr_t> out;
    for (int s = 0; s < kMaxSlots; ++s) {
        const std::uint32_t at = vtable + 4 * s;
        std::uint32_t fn = 0;
        if ((s && everyVtable.count(at)) || !img.U32(at, fn) || !img.InCode(fn)) break;
        out.push_back(fn);
    }
    return out;
}

// The bytes the function's first return pops, or none when it is not reached.
std::optional<std::uint32_t> Pops(const image::Image& img, std::uintptr_t fn) {
    std::uintptr_t at = fn;
    for (int i = 0; i < kReturnInsns && img.InCode(at); ++i) {
        const insn::Insn in = insn::Decode(at);
        if (in.error || in.op == 0xCC) return std::nullopt;
        if (in.Ret()) return in.op == 0xC2 ? in.imm : 0;
        at = in.Next();
    }
    return std::nullopt;
}

// lea reg, [reg + field] off a register that is not the stack's, or
// add reg, field.
bool TakesAddress(const insn::Insn& in, std::uint32_t field) {
    if (in.op == 0x8D)
        return in.Memory() && in.base >= 0 && in.base != insn::kEsp && in.base != insn::kEbp && in.index < 0 && in.hasDisp &&
               static_cast<std::uint32_t>(in.disp) == field;
    return (in.op == 0x83 || in.op == 0x81) && in.modrm && in.mod == 3 && in.reg == 0 && in.hasImm && in.imm == field;
}

bool BuildsTheView(const image::Image& img, std::uintptr_t fn, const CameraFields& f) {
    bool eye = false, target = false, up = false;
    std::uintptr_t at = fn;
    for (int i = 0; i < kViewInsns && img.InCode(at) && !(eye && target && up); ++i) {
        const insn::Insn in = insn::Decode(at);
        if (in.error || in.Ret() || IsCall(in)) return false;
        eye = eye || TakesAddress(in, f.eye);
        target = target || TakesAddress(in, f.target);
        up = up || TakesAddress(in, f.up);
        at = in.Next();
    }
    return eye && target && up && Pops(img, fn) == 4u;
}

bool BuildsTheProjection(const image::Image& img, std::uintptr_t fn, const CameraFields& f) {
    std::uintptr_t at = fn;
    for (int i = 0; i < kProjectionInsns && img.InCode(at); ++i) {
        const insn::Insn in = insn::Decode(at);
        if (in.error || in.Ret() || IsCall(in)) return false;
        const bool onThis = in.Memory() && in.base >= 0 && in.base != insn::kEsp && in.base != insn::kEbp && in.index < 0;
        if (onThis && in.hasDisp && static_cast<std::uint32_t>(in.disp) == f.fov) return Pops(img, fn) == 4u;
        at = in.Next();
    }
    return false;
}

}  // namespace

Getters FindGetters(const image::Image& img, const std::set<std::uint32_t>& cameraVtables, const std::set<std::uint32_t>& everyVtable,
                    const CameraFields& fields, int getDtiSlot) {
    Getters found;
    for (std::uint32_t vt : cameraVtables) {
        const std::vector<std::uintptr_t> slots = SlotsOf(img, vt, everyVtable);
        for (int s = getDtiSlot + 1; s + 1 < static_cast<int>(slots.size()); ++s) {
            if (!BuildsTheView(img, slots[s], fields) || !BuildsTheProjection(img, slots[s + 1], fields)) continue;
            if (found.slot && found.slot != s)
                throw std::runtime_error("the cameras build their view at vtable slots " + std::to_string(found.slot) + " and " + std::to_string(s));
            found.slot = s;
        }
    }
    if (!found.slot) throw std::runtime_error("no camera's vtable holds a view built from its eye, target and up beside a projection from its FOV");
    for (std::uint32_t vt : cameraVtables) {
        const std::vector<std::uintptr_t> slots = SlotsOf(img, vt, everyVtable);
        if (found.slot + 1 >= static_cast<int>(slots.size()) || Pops(img, slots[found.slot]) != 4u || Pops(img, slots[found.slot + 1]) != 4u) {
            ++found.without;
            continue;
        }
        const std::uintptr_t view = slots[found.slot], projection = slots[found.slot + 1];
        found.view.insert(view);
        found.projection.insert(projection);
    }
    return found;
}

}  // namespace uht::mtf::draw_view
