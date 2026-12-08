// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discovery.h"

#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "discovery_steps.h"

namespace uht::bugbear {
namespace {

using namespace insn;
using detail::Steps;

struct RigSteps : Steps {
    // A skin build's loop, around its one call:
    //   mov rA, [rig+bones] ; add rA, model ; lea rX, [rI+rI*4] ; shl rX, n ;
    //   add rB, [rig+binds] ; call multiply ; ... ; cmp i, [rig+count] ; jl loop
    // (the "..." stores the product, after adding an offset to it in one of the two)
    struct SkinShape {
        std::uint32_t bones = 0, model = 0, stride = 0, count = 0;
        bool operator==(const SkinShape&) const = default;
    };

    static bool IsAddImm(const cameraunlock::memory::Insn& in, int reg) {
        if (in.opcode == 0x05 && in.rex_w && !in.has_modrm) return reg == kRax && in.imm > 0;  // add rax, imm32
        return (in.opcode == 0x83 || in.opcode == 0x81) && in.has_modrm && in.rex_w && in.mod == 3 && in.reg == 0 && in.rm == reg &&
               in.imm > 0;
    }

    static bool IsFieldLoad(const cameraunlock::memory::Insn& in) { return in.opcode == 0x8B && in.rex_w && IsField(in); }

    bool IsSkinBuild(std::uint32_t fn, SkinShape& out) {
        const Insns& body = an.Body(fn);
        for (std::size_t c = 0; c < body.size(); ++c) {
            if (!IsCall(body[c])) continue;
            SkinShape sh;
            int rig = cameraunlock::memory::Insn::kNone;
            std::uint32_t rigAt = 0;
            bool bind = false;
            const std::size_t first = c > 14 ? c - 14 : 0;
            for (std::size_t k = first; k < c; ++k) {
                const cameraunlock::memory::Insn& in = body[k];
                if (IsFieldLoad(in) && in.reg != in.base && sh.bones == 0) {
                    for (std::size_t a = k + 1; a < c; ++a) {
                        if (IsAddImm(body[a], in.reg)) {
                            if (!Held(fn, in.reg, {in.rva})[a]) break;
                            sh.bones = static_cast<std::uint32_t>(in.disp);
                            sh.model = static_cast<std::uint32_t>(body[a].imm);
                            rig = in.base;
                            rigAt = in.rva;
                            break;
                        }
                        if (Clobbers(body[a], in.reg)) break;
                    }
                }
                if (in.opcode == 0xC1 && in.rex_w && in.mod == 3 && in.reg == 4 && in.imm > 0 && in.imm < 16) {
                    for (std::size_t m = k; m-- > first;) {
                        const cameraunlock::memory::Insn& lea = body[m];
                        if (lea.opcode == 0x8D && lea.reg == in.rm) {
                            if (lea.rex_w && lea.base >= 0 && lea.base == lea.index && lea.scale == 4 && lea.disp == 0 &&
                                Held(fn, in.rm, {lea.rva})[k])
                                sh.stride = 5u << in.imm;
                            break;
                        }
                        if (Clobbers(lea, in.rm)) break;
                    }
                }
                if (in.opcode == 0x03 && in.rex_w && IsField(in)) bind = true;
            }
            if (sh.bones == 0 || sh.stride == 0 || !bind) continue;
            for (std::size_t k = c + 1; k + 1 < body.size() && k <= c + 24; ++k) {
                const cameraunlock::memory::Insn& cmp = body[k];
                const cameraunlock::memory::Insn& jl = body[k + 1];
                const bool back = jl.relative && jl.target < body[c].rva && (IsTwoByte(jl, 0x8C) || jl.opcode == 0x7C);
                if (cmp.opcode == 0x3B && !cmp.rex_w && cmp.IsMem(rig) && cmp.disp > 0 && back && Held(fn, rig, {rigAt})[k]) {
                    sh.count = static_cast<std::uint32_t>(cmp.disp);
                    out = sh;
                    return true;
                }
            }
        }
        return false;
    }

    // The field loaded into rcx for the call at an.Body(fn)[i].
    bool RcxField(std::uint32_t fn, std::size_t i, std::uint32_t& field) const {
        const Insns& body = an.Body(fn);
        for (std::size_t k = i; k-- > 0 && i - k <= 64;) {
            const cameraunlock::memory::Insn& in = body[k];
            if (!Clobbers(in, kRcx)) continue;
            if (!IsFieldLoad(in) || in.reg != kRcx || !Held(fn, kRcx, {in.rva})[i]) return false;
            field = static_cast<std::uint32_t>(in.disp);
            return true;
        }
        return false;
    }

    // Per function naming `name`: the int32 field it stores right after the
    // call that compares the name.
    std::map<std::uint32_t, std::set<std::uint32_t>> FieldsAfterName(const std::string& name) {
        std::map<std::uint32_t, std::set<std::uint32_t>> out;
        for (std::uint32_t str : img.Find(img.Rdata(), name.c_str(), name.size() + 1)) {
            for (const Ref& r : an.RipTo(str)) {
                const std::uint32_t fn = an.PrimaryOf(r.site);
                if (fn == 0) continue;
                const Insns& body = an.Function(fn);
                const std::size_t i = Analysis::IndexOf(body, r.site);
                if (i == SIZE_MAX) continue;
                std::size_t c = i + 1;
                while (c < body.size() && c <= i + 10 && !IsCall(body[c])) ++c;
                if (c >= body.size() || !IsCall(body[c])) continue;
                for (std::size_t k = c + 1; k < body.size() && k <= c + 8; ++k) {
                    const cameraunlock::memory::Insn& in = body[k];
                    if (in.opcode == 0x8D && in.IsRipRelative()) break;  // the next name
                    if (in.opcode == 0x89 && !in.rex_w && !in.opsize16 && in.HasMemory() && in.index == cameraunlock::memory::Insn::kNone &&
                        in.base >= 0 && in.base != kRsp && in.base != cameraunlock::memory::Insn::kRip && in.disp >= 0) {
                        out[fn].insert(static_cast<std::uint32_t>(in.disp));
                        break;
                    }
                }
            }
        }
        return out;
    }

    bool FindDriverRig(const profile::Head& head, DriverRig& out) {
        const std::string what = head.driver + " rig";
        std::uint32_t vt = 0;
        if (!FindVtable(img, MangledClass(head.driver), vt, fail)) return false;
        std::set<std::uint32_t> slots;
        for (std::uint32_t at = vt; img.Rdata().Contains(at, 8); at += 8) {
            const std::uint64_t ptr = img.U32(at) | (static_cast<std::uint64_t>(img.U32(at + 4)) << 32);
            if (ptr < img.PointerBase()) break;
            const std::uint64_t rva = ptr - img.PointerBase();
            if (!img.Text().Contains(rva)) break;
            slots.insert(static_cast<std::uint32_t>(rva));
        }

        std::map<std::uint32_t, std::optional<SkinShape>> shapes;
        const auto skin = [&](std::uint32_t fn) -> const std::optional<SkinShape>& {
            auto it = shapes.find(fn);
            if (it == shapes.end()) {
                SkinShape sh;
                it = shapes.emplace(fn, IsSkinBuild(fn, sh) ? std::optional<SkinShape>(sh) : std::nullopt).first;
            }
            return it->second;
        };
        struct Site {
            std::uint32_t slot, build, fn, at;
        };
        std::vector<Site> sites;
        for (std::uint32_t slot : slots) {
            for (const cameraunlock::memory::Insn& call : an.Body(slot)) {
                if (!IsCall(call) || !call.relative) continue;
                if (skin(call.target)) {
                    sites.push_back({slot, call.target, slot, call.rva});
                    continue;
                }
                if (!an.IsFunctionStart(call.target)) continue;
                for (const cameraunlock::memory::Insn& inner : an.Body(call.target))
                    if (IsCall(inner) && inner.relative && skin(inner.target)) sites.push_back({slot, inner.target, call.target, inner.rva});
            }
        }
        std::set<std::uint32_t> updates, builds;
        for (const Site& s : sites) {
            updates.insert(s.slot);
            builds.insert(s.build);
        }
        if (updates.size() != 1) return fail("%s: expected one vtable slot that builds the skin, found %zu", what.c_str(), updates.size());
        if (builds.size() > 2) return fail("%s: expected one or two skin builds, found %zu", what.c_str(), builds.size());
        const SkinShape shape = *skin(*builds.begin());
        for (std::uint32_t b : builds)
            if (!(*skin(b) == shape))
                return fail("%s: the skin builds at 0x%X and 0x%X read different bone layouts", what.c_str(), *builds.begin(), b);

        std::set<std::uint32_t> rigs;
        for (const Site& s : sites) {
            const std::size_t i = Analysis::IndexOf(an.Body(s.fn), s.at);
            std::uint32_t field = 0;
            if (i == SIZE_MAX || !RcxField(s.fn, i, field))
                return fail("%s: the skin build call at 0x%X is not handed a field of the driver", what.c_str(), s.at);
            rigs.insert(field);
        }
        if (rigs.size() != 1) return fail("%s: the skin builds are handed %zu different fields", what.c_str(), rigs.size());

        // mov rA, [driver+node] ; ... ; add rA, matrix
        std::set<std::pair<std::uint32_t, std::uint32_t>> nodes;
        const Insns& update = an.Body(*updates.begin());
        for (std::size_t i = 0; i < update.size(); ++i) {
            const cameraunlock::memory::Insn& load = update[i];
            if (!IsFieldLoad(load)) continue;
            for (std::size_t j = i + 1; j < update.size() && j <= i + 5; ++j) {
                if (IsAddImm(update[j], load.reg)) {
                    if (Held(*updates.begin(), load.reg, {load.rva})[j])
                        nodes.insert({static_cast<std::uint32_t>(load.disp), static_cast<std::uint32_t>(update[j].imm)});
                    break;
                }
                if (Clobbers(update[j], load.reg)) break;
            }
        }
        if (nodes.size() != 1)
            return fail("%s: expected the update to offset one field to its node's matrix, found %zu", what.c_str(), nodes.size());

        const auto neckFields = FieldsAfterName(head.neck);
        const auto headFields = FieldsAfterName(head.head);
        std::vector<std::pair<std::uint32_t, std::uint32_t>> indices;
        for (const auto& [fn, fields] : neckFields) {
            const auto h = headFields.find(fn);
            if (h != headFields.end() && fields.size() == 1 && h->second.size() == 1)
                indices.push_back({*fields.begin(), *h->second.begin()});
        }
        if (indices.size() != 1)
            return fail("%s: expected one setup storing the '%s' and '%s' bone indices, found %zu", what.c_str(), head.neck.c_str(),
                        head.head.c_str(), indices.size());

        out.driverUpdate = *updates.begin();
        out.skinBuilds.assign(builds.begin(), builds.end());
        out.rig = *rigs.begin();
        out.node = nodes.begin()->first;
        out.nodeMatrix = nodes.begin()->second;
        out.bones = shape.bones;
        out.boneStride = shape.stride;
        out.boneModel = shape.model;
        out.boneCount = shape.count;
        out.neck = indices[0].first;
        out.head = indices[0].second;
        return true;
    }
};

}  // namespace

bool DiscoverDriverRig(const Image& img, const Analysis& an, const profile::Head& head, DriverRig& out, Fail& fail) {
    RigSteps s{{img, an, fail}};
    return s.FindDriverRig(head, out);
}

}  // namespace uht::bugbear
