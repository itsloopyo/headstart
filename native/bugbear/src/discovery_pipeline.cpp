// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discovery.h"

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "discovery_steps.h"

namespace uht::bugbear {
namespace {

using namespace insn;
using detail::Steps;

// BCORE::Camera's constructor seeds near 0.1, far 1000.0 and a vertical field
// of view of 1.024779 rad as three consecutive floats.
constexpr std::uint32_t kSeedNear = 0x3DCCCCCD;
constexpr std::uint32_t kSeedFar = 0x447A0000;
constexpr std::uint32_t kSeedFov = 0x3F832BF5;
constexpr unsigned kTransformBytes = 16 * 4;

struct PipelineSteps : Steps {
    // The one function that stores the three seeds through one register.
    bool CameraCtor(std::uint32_t& ctor) {
        std::set<std::uint32_t> fns;
        for (std::uint32_t hit : img.Find(img.Text(), &kSeedFov, 4)) {
            const std::uint32_t fn = an.PrimaryOf(hit);
            if (fn == 0) continue;
            const Insns& body = an.Function(fn);
            for (const cameraunlock::memory::Insn& fov : body) {
                if (!IsMovDwordImm(fov) || static_cast<std::uint32_t>(fov.imm) != kSeedFov || fov.index != cameraunlock::memory::Insn::kNone) continue;
                bool nearOk = false, farOk = false;
                for (const cameraunlock::memory::Insn& in : body) {
                    if (!IsMovDwordImm(in) || in.base != fov.base || in.index != cameraunlock::memory::Insn::kNone) continue;
                    if (static_cast<std::uint32_t>(in.imm) == kSeedNear && in.disp == fov.disp - 8) nearOk = true;
                    if (static_cast<std::uint32_t>(in.imm) == kSeedFar && in.disp == fov.disp - 4) farOk = true;
                }
                if (nearOk && farOk) fns.insert(fn);
            }
        }
        if (fns.size() != 1) return fail("camera constructor: expected one function seeding near/far/fov, found %zu", fns.size());
        ctor = *fns.begin();
        return true;
    }

    // The view manager's constructor builds the cameras, embedded in the view
    // manager (four back to back, `lea rcx, [vm+camera] ; call ctor`) or, when
    // the profile says they are held, each allocated and held by pointer
    // (`call ctor ; mov [vm+camera], rax`, four or more at a stride of 8).
    // Exactly one function may do so.
    struct ViewManager {
        std::uint32_t ctor = 0;
        int base = cameraunlock::memory::Insn::kNone;
        bool held = false;
        std::vector<std::uint32_t> cameras;  // ascending
    };

    bool FindViewManager(std::uint32_t cameraCtor, bool held, ViewManager& out) {
        std::vector<Ref> calls;
        if (!CallsTo(cameraCtor, "camera constructor", calls)) return false;
        // (function, base) -> each camera's offset and the instruction placing it
        std::map<std::pair<std::uint32_t, int>, std::vector<std::pair<std::uint32_t, std::size_t>>> groups;
        for (const Ref& r : calls) {
            const std::uint32_t fn = an.PrimaryOf(r.site);
            if (fn == 0) continue;
            const Insns& body = an.Function(fn);
            const std::size_t i = Analysis::IndexOf(body, r.site);
            if (i == SIZE_MAX || !IsCall(body[i])) continue;
            if (!held && i > 0 && IsLea(body[i - 1], kRcx) && IsField(body[i - 1]) && Held(fn, kRcx, {body[i - 1].rva})[i])
                groups[{fn, body[i - 1].base}].push_back({static_cast<std::uint32_t>(body[i - 1].disp), i - 1});
            if (held)
                if (const cameraunlock::memory::Insn* store = ResultStore(body, i, &IsField))
                    groups[{fn, store->base}].push_back({static_cast<std::uint32_t>(store->disp), static_cast<std::size_t>(store - body.data())});
        }
        std::vector<ViewManager> found;
        for (const auto& [key, uses] : groups) {
            if (held ? uses.size() < 4 : uses.size() != 4) continue;
            const std::vector<bool> self = ThisIn(key.first, key.second);
            if (!std::all_of(uses.begin(), uses.end(), [&](const auto& u) { return self[u.second]; })) continue;
            std::vector<std::uint32_t> offs;
            for (const auto& u : uses) offs.push_back(u.first);
            std::sort(offs.begin(), offs.end());
            const std::uint32_t stride = held ? 8 : offs[1] - offs[0];
            bool even = stride != 0;
            for (std::size_t k = 1; k < offs.size(); ++k) even = even && offs[k] - offs[k - 1] == stride;
            if (even) found.push_back({key.first, key.second, held, offs});
        }
        if (found.size() != 1)
            return fail(held ? "view manager: expected one constructor holding four or more cameras by pointer at a stride of 8, found %zu"
                             : "view manager: expected one constructor building four evenly spaced cameras, found %zu",
                        found.size());
        out = found[0];
        return true;
    }

    // Camera::UpdateViewMatrix inverts the camera-to-world transform into the
    // view matrix just ahead of the call or tail jump that does it:
    //   lea rdx, [cam+transform] ; lea rcx, [cam+view]  (cam a copy of rcx)
    //   lea rdx, [rcx+transform] ; add rcx, view        (rcx untouched since entry)
    // with cam or rcx holding the camera on every path to the two, and rdx and
    // rcx what they left there on every path to the call.
    bool TransformInversion(std::uint32_t fn, std::uint32_t& transform) {
        int self = cameraunlock::memory::Insn::kNone;
        std::uint32_t copy = 0;
        if (an.IsFunctionStart(fn)) {
            const std::map<int, std::uint32_t> selves = RcxCopies(fn);
            if (selves.size() == 1) std::tie(self, copy) = *selves.begin();
        }
        const Insns& body = an.Body(fn);
        const std::vector<bool> camera = Held(fn, kRcx, {}, true);
        const std::vector<bool> selfHeld = self == cameraunlock::memory::Insn::kNone ? std::vector<bool>(body.size(), false) : Held(fn, self, {copy});
        std::set<std::uint32_t> found;
        for (std::size_t i = 0; i + 2 < body.size(); ++i) {
            const cameraunlock::memory::Insn& a = body[i];
            const cameraunlock::memory::Insn& b = body[i + 1];
            const cameraunlock::memory::Insn& c = body[i + 2];
            const bool tail = c.relative && c.len == 5 && (c.opcode == 0xE8 || c.opcode == 0xE9);
            if (!tail || !IsLea(a, kRdx) || a.index != cameraunlock::memory::Insn::kNone || a.disp < 0) continue;
            const std::int64_t least = a.disp + static_cast<std::int64_t>(kTransformBytes);
            const bool viaSelf = selfHeld[i] && selfHeld[i + 1] && a.IsMem(self) && IsLea(b, kRcx) && b.IsMem(self) && b.disp >= least;
            const bool addRcx = (b.opcode == 0x81 || b.opcode == 0x83) && b.rex_w && b.mod == 3 && b.reg == 0 && b.rm == kRcx;
            const bool viaRcx = camera[i] && camera[i + 1] && a.IsMem(kRcx) && addRcx && b.imm >= least;
            if ((viaSelf || viaRcx) && Held(fn, kRdx, {a.rva})[i + 2] && Held(fn, kRcx, {b.rva})[i + 2])
                found.insert(static_cast<std::uint32_t>(a.disp));
        }
        if (found.size() != 1) return fail("view matrix: expected one transform-to-view inversion in 0x%X, found %zu", fn, found.size());
        transform = *found.begin();
        return true;
    }

    // The update's one caller loads the view manager from a .data static:
    //   mov rcx, [rip + static], then nothing but moves into other registers.
    bool UpdateCallerStatic(std::uint32_t update, std::uint32_t& vmStatic) {
        std::vector<Ref> callers;
        if (!CallsTo(update, "view manager update", callers)) return false;
        if (callers.size() != 1) return fail("view manager update: expected one caller, found %zu", callers.size());
        const std::uint32_t callerFn = an.PrimaryOf(callers[0].site);
        if (callerFn == 0) return fail("view manager update: its caller has no unwind data");
        const Insns& cbody = an.Function(callerFn);
        const std::size_t ci = Analysis::IndexOf(cbody, callers[0].site);
        if (ci == SIZE_MAX || !IsCall(cbody[ci])) return fail("view manager update: its caller is not a call");
        vmStatic = 0;
        for (std::size_t k = ci; k-- > 0 && ci - k <= 3;) {
            const cameraunlock::memory::Insn& in = cbody[k];
            if (IsMovRegFromMem(in, kRcx) && in.IsRipRelative()) {
                if (Held(callerFn, kRcx, {in.rva})[ci]) vmStatic = in.RipTarget();
                break;
            }
            const int dst = RegRegDst(in);
            if (dst == cameraunlock::memory::Insn::kNone || dst == kRcx) break;
        }
        if (vmStatic == 0 || !img.Data().Contains(vmStatic, 8))
            return fail("view manager: the update's caller does not load it from a static in .data");
        return true;
    }

    static bool IsEpilogue(const cameraunlock::memory::Insn& in) {
        if (in.opcode == 0x8B && in.rex_w && in.IsMem(kRsp) && in.reg != kRcx) return true;  // mov reg, [rsp+x]
        if (in.vex && in.map == 1 && in.opcode2 == 0x28 && in.IsMem(kRsp)) return true;                    // vmovaps xmm, [rsp+x]
        if ((in.opcode == 0x83 || in.opcode == 0x81) && in.rex_w && in.mod == 3 && in.rm == kRsp && in.reg == 0)
            return true;                                                                     // add rsp, n
        if (in.opcode >= 0x58 && in.opcode <= 0x5F && in.opcode != 0x59) return true;        // pop, not rcx
        return false;
    }

    // ViewManager::Update hands the embedded render camera to
    // Camera::UpdateViewMatrix. Up to the build of 2026-12-10 it ends by
    // restoring its saved registers and tail-jumping there with rcx at the
    // camera. From that build it goes on to the cameras of three more
    // viewports after the render camera's, so it calls it instead:
    //   lea rcx, [vm+camera] ; call
    //   lea reg, [vm+camera] ; mov rcx, reg ; call   (reg kept for later)
    //   lea rcx, [vm+camera] ; mov reg, rcx ; call
    // and the viewports' cameras go through the derivation too, by calls and
    // by a tail jump of their own, which the hook tells apart by the camera's
    // address. The view manager's constructor and destructor call on the
    // camera with the same lea, so either shape counts only into another
    // function that inverts the transform, and the two together make one
    // hand-off.
    bool HookTargets(profile::Pipeline& p) {
        const std::uint32_t rc = p.renderCamera;
        struct Handoff {
            std::uint32_t site;
            std::uint32_t target;
        };
        std::vector<Handoff> handoffs;
        std::set<std::uint32_t> seen;
        std::map<std::uint32_t, bool> inverts;  // target -> whether it is a transform-to-view inversion
        const auto Inverts = [&](std::uint32_t target) {
            const auto [it, added] = inverts.emplace(target, false);
            if (added) {
                std::string why;
                Fail quiet(why);
                PipelineSteps probe{{img, an, quiet}};
                std::uint32_t transform = 0;
                it->second = an.IsFunctionStart(target) && probe.TransformInversion(target, transform);
            }
            return it->second;
        };
        for (std::uint32_t hit : img.Find(img.Text(), &rc, 4)) {
            const std::uint32_t fn = an.PrimaryOf(hit);
            if (fn == 0) continue;
            const Insns& body = an.Function(fn);
            const auto Hands = [&](const cameraunlock::memory::Insn& in) {
                if (an.PrimaryOf(in.target) == fn || !Inverts(in.target) || !seen.insert(in.rva).second) return;
                handoffs.push_back({in.rva, in.target});
            };
            for (std::size_t i = 0; i < body.size(); ++i) {
                const cameraunlock::memory::Insn& lea = body[i];
                if (lea.opcode != 0x8D || !lea.rex_w || !IsField(lea) || lea.disp != static_cast<std::int64_t>(rc)) continue;
                if (lea.rva > hit || hit >= lea.rva + lea.len) continue;
                if (lea.reg == kRcx) {
                    const std::vector<bool> held = Held(fn, kRcx, {lea.rva});
                    for (std::size_t j = i + 1; j < body.size() && j <= i + 12; ++j) {
                        const cameraunlock::memory::Insn& in = body[j];
                        if (in.opcode == 0xE9 && in.relative && in.len == 5) {
                            if (held[j]) Hands(in);
                            break;
                        }
                        if (!IsEpilogue(in)) break;
                    }
                    std::size_t c = i + 1;
                    if (c < body.size()) {
                        const int copy = RegRegDst(body[c]);
                        if (copy != cameraunlock::memory::Insn::kNone && copy != kRcx && IsMovRegReg(body[c], copy, kRcx)) ++c;
                    }
                    if (c < body.size() && IsCall(body[c]) && held[c]) Hands(body[c]);
                } else if (lea.reg != kRsp && i + 2 < body.size()) {
                    const cameraunlock::memory::Insn& mov = body[i + 1];
                    const cameraunlock::memory::Insn& call = body[i + 2];
                    if (IsMovRegReg(mov, kRcx, lea.reg) && IsCall(call) && Held(fn, lea.reg, {lea.rva})[i + 1] &&
                        Held(fn, kRcx, {mov.rva})[i + 2])
                        Hands(call);
                }
            }
        }
        if (handoffs.size() != 1)
            return fail("view matrix: expected one tail jump or call into a transform-to-view inversion with rcx at the render camera "
                        "(+0x%X), found %zu",
                        rc, handoffs.size());

        const std::uint32_t vmx = handoffs[0].target;
        if (!TransformInversion(vmx, p.transform)) return false;
        const std::uint32_t update = an.PrimaryOf(handoffs[0].site);
        if (update == 0 || !an.IsFunctionStart(update)) return fail("view manager update: the hand-off is not inside a function");
        if (!UpdateCallerStatic(update, p.viewManager)) return false;
        p.updateViewMatrix = vmx;
        p.viewManagerUpdate = update;
        return true;
    }

    // With the cameras held by pointer, the view manager lives in the static
    // its constructor's callers store it into. Of the functions called on it
    // straight from that static, the update is the one that hands a held
    // camera to the view matrix derivation:
    //   mov rcx, [vm+camera] ; call UpdateViewMatrix
    // and that camera is the one it renders through.
    bool HeldHookTargets(const ViewManager& vm, profile::Pipeline& p, std::uint32_t& vmSize) {
        std::uint32_t vmStatic = 0;
        if (!CtorStatic("view manager", {vm.ctor}, vmStatic, vmSize)) return false;
        if (vm.cameras.back() + 8 > vmSize)
            return fail("view manager: the camera at +0x%X does not fit a view manager of 0x%X bytes", vm.cameras.back(), vmSize);
        const std::set<std::uint32_t> cameras(vm.cameras.begin(), vm.cameras.end());

        std::set<std::uint32_t> calledOnIt;
        for (const Ref& r : an.RipTo(vmStatic)) {
            const std::uint32_t fn = an.PrimaryOf(r.site);
            if (fn == 0) continue;
            const Insns& body = an.Function(fn);
            const std::size_t i = Analysis::IndexOf(body, r.site);
            if (i == SIZE_MAX || !IsMovRegFromMem(body[i], kRcx)) continue;
            for (std::size_t k = i + 1; k < body.size() && k <= i + 3; ++k) {
                if (IsCall(body[k])) {
                    if (Held(fn, kRcx, {body[i].rva})[k]) calledOnIt.insert(body[k].target);
                    break;
                }
                const int dst = RegRegDst(body[k]);
                if (dst == cameraunlock::memory::Insn::kNone || dst == kRcx) break;
            }
        }
        struct Handoff {
            std::uint32_t update, camera, vmx, transform;
            bool operator<(const Handoff& o) const {
                return std::tie(update, camera, vmx, transform) < std::tie(o.update, o.camera, o.vmx, o.transform);
            }
        };
        std::set<Handoff> handoffs;
        for (std::uint32_t update : calledOnIt) {
            if (!an.IsFunctionStart(update)) continue;
            const std::map<int, std::uint32_t> selves = RcxCopies(update);
            if (selves.size() != 1) continue;
            const auto [self, copy] = *selves.begin();
            const Insns& body = an.Function(update);
            const std::vector<bool> selfHeld = Held(update, self, {copy});
            for (std::size_t k = 0; k + 1 < body.size(); ++k) {
                const cameraunlock::memory::Insn& load = body[k];
                const cameraunlock::memory::Insn& call = body[k + 1];
                if (selfHeld[k] && IsCall(call) && IsMovRegFromMem(load, kRcx) && load.IsMem(self) && load.disp > 0 &&
                    cameras.count(static_cast<std::uint32_t>(load.disp)) && Held(update, kRcx, {load.rva})[k + 1]) {
                    std::string why;
                    Fail quiet(why);
                    PipelineSteps probe{{img, an, quiet}};
                    std::uint32_t transform = 0;
                    if (probe.TransformInversion(call.target, transform))
                        handoffs.insert({update, static_cast<std::uint32_t>(load.disp), call.target, transform});
                }
            }
        }
        if (handoffs.size() != 1)
            return fail("view matrix: expected one call handing a held camera to the view matrix derivation, found %zu", handoffs.size());
        const Handoff& h = *handoffs.begin();
        std::vector<Ref> vmxRefs;
        if (!CallsTo(h.vmx, "view matrix", vmxRefs)) return false;
        if (vmxRefs.size() != 1) return fail("view matrix: expected the update to be its only caller, found %zu", vmxRefs.size());
        std::vector<Ref> callers;
        if (!CallsTo(h.update, "view manager update", callers)) return false;
        if (callers.size() != 1) return fail("view manager update: expected one caller, found %zu", callers.size());
        p = {h.update, h.vmx, vmStatic, h.camera, true, h.transform, 0};
        return true;
    }

    // Where in the view manager its constructor makes the controllers, each
    // known by the controller vtable its constructor stores.
    bool ControllerOffsets(const ViewManager& vm, const std::vector<std::uint32_t>& controllers, std::set<std::uint32_t>& offsets) {
        const std::set<std::uint32_t> vtables(controllers.begin(), controllers.end());
        std::map<std::uint32_t, std::uint32_t> offsetOf;  // vtable -> offset
        const Insns& ctor = an.Function(vm.ctor);
        const std::vector<bool> self = ThisIn(vm.ctor, vm.base);
        for (std::size_t i = 1; i < ctor.size(); ++i) {
            if (!IsCall(ctor[i])) continue;
            std::uint32_t at = 0;
            if (!vm.held) {
                const cameraunlock::memory::Insn& lea = ctor[i - 1];
                if (!IsLea(lea, kRcx) || !lea.IsMem(vm.base) || lea.disp <= 0 || !self[i - 1] || !Held(vm.ctor, kRcx, {lea.rva})[i]) continue;
                at = static_cast<std::uint32_t>(lea.disp);
            } else {
                const cameraunlock::memory::Insn* store = ResultStore(ctor, i, &IsField);
                if (store == nullptr || store->base != vm.base || !self[static_cast<std::size_t>(store - ctor.data())]) continue;
                at = static_cast<std::uint32_t>(store->disp);
            }
            for (const cameraunlock::memory::Insn& in : an.Body(ctor[i].target)) {
                if (in.opcode == 0x8D && in.IsRipRelative() && vtables.count(in.RipTarget())) {
                    const auto [it, added] = offsetOf.emplace(in.RipTarget(), at);
                    if (!added && it->second != at)
                        return fail("view manager: controller vtable 0x%X constructed at both +0x%X and +0x%X", in.RipTarget(),
                                    it->second, at);
                    break;
                }
            }
        }
        if (offsetOf.size() < 3) return fail("view manager: only %zu controller sub-objects identified in its constructor", offsetOf.size());
        for (const auto& kv : offsetOf) offsets.insert(kv.second);
        return true;
    }

    // The view manager constructor runs each controller's constructor on an
    // inline sub-object, recognised by the controller vtable it stores; the
    // camera type setter then points one field at whichever drives the camera.
    bool ActiveController(const ViewManager& vm, const std::vector<std::uint32_t>& controllers, std::uint32_t& out) {
        std::set<std::uint32_t> offsets;
        if (!ControllerOffsets(vm, controllers, offsets)) return false;
        std::map<std::uint32_t, std::set<std::uint32_t>> fieldToOffsets;
        for (std::uint32_t off : offsets) {
            if (off < 0x80) continue;  // disp8 encodings carry no 4-byte anchor
            for (std::uint32_t hit : img.Find(img.Text(), &off, 4)) {
                const std::uint32_t fn = an.PrimaryOf(hit);
                if (fn == 0) continue;
                const Insns& body = an.Function(fn);
                for (std::size_t i = 0; i + 1 < body.size(); ++i) {
                    const cameraunlock::memory::Insn& lea = body[i];
                    const cameraunlock::memory::Insn& mov = body[i + 1];
                    if (lea.opcode != 0x8D || !lea.rex_w || lea.disp != static_cast<std::int64_t>(off)) continue;
                    if (lea.base == cameraunlock::memory::Insn::kNone || lea.base == cameraunlock::memory::Insn::kRip || lea.index != cameraunlock::memory::Insn::kNone || lea.reg == lea.base) continue;
                    if (mov.opcode != 0x89 || !mov.rex_w || mov.reg != lea.reg || !mov.IsMem(lea.base) || mov.disp < 0) continue;
                    fieldToOffsets[static_cast<std::uint32_t>(mov.disp)].insert(off);
                }
            }
        }
        std::vector<std::uint32_t> fields;
        for (const auto& [field, offs] : fieldToOffsets)
            if (offs.size() >= 3) fields.push_back(field);
        if (fields.size() != 1) return fail("view manager: expected one field pointed at three or more controllers, found %zu", fields.size());
        if (fields[0] >= *offsets.begin()) return fail("view manager: the active controller field +0x%X is inside a controller", fields[0]);
        out = fields[0];
        return true;
    }

    // With the controllers held by pointer, the camera type setter copies one
    // of them into the active controller field, in one function:
    //   mov reg, [vm+controller] ; [jmp to the store] ; mov [vm+field], reg
    // The loads are found by their bytes, REX.W 8B with a displacement that
    // is a controller's offset, as the offsets are too short to search for.
    // Code with no unwind data is not searched. A match inside another of a
    // function's instructions is a coincidence of the bytes, and one past
    // where its decode stopped is refused.
    bool HeldActiveController(const ViewManager& vm, const std::vector<std::uint32_t>& controllers, std::uint32_t vmSize,
                              std::uint32_t& out) {
        std::set<std::uint32_t> offsets;
        if (!ControllerOffsets(vm, controllers, offsets)) return false;
        const Section& text = img.Text();
        // (function, field) -> the controller offsets copied into it.
        std::map<std::pair<std::uint32_t, std::uint32_t>, std::set<std::uint32_t>> copied;
        for (std::uint32_t at = text.rva; at + 4 <= text.rva + text.size; ++at) {
            if ((img.U8(at) & 0xF8) != 0x48 || img.U8(at + 1) != 0x8B) continue;
            cameraunlock::memory::Insn load;
            if (!DecodeText(at, load) || !IsMovRegFromMem(load, load.reg) || !IsField(load) || load.reg == load.base ||
                !offsets.count(static_cast<std::uint32_t>(load.disp)))
                continue;
            const std::uint32_t fn = an.PrimaryOf(at);
            if (fn == 0) continue;
            cameraunlock::memory::Insn store;
            if (!DecodeText(load.rva + load.len, store)) continue;
            if ((store.opcode == 0xEB || store.opcode == 0xE9) && store.relative) {
                if (an.PrimaryOf(store.target) != fn || !DecodeText(store.target, store)) continue;
            }
            if (store.opcode != 0x89 || !store.rex_w || store.reg != load.reg || !store.IsMem(load.base) || store.disp < 0) continue;
            const cameraunlock::memory::Insn* decoded = Covering(fn, at);
            if (decoded == nullptr) return fail("view manager: a controller load at 0x%X lies past where 0x%X decodes", at, fn);
            if (decoded->rva != at) continue;
            copied[{fn, static_cast<std::uint32_t>(store.disp)}].insert(static_cast<std::uint32_t>(load.disp));
        }
        std::set<std::uint32_t> fields;
        for (const auto& [key, offs] : copied)
            if (offs.size() >= 3) fields.insert(key.second);
        if (fields.size() != 1)
            return fail("view manager: expected one field set from three or more held controllers, found %zu", fields.size());
        const std::uint32_t field = *fields.begin();
        const std::set<std::uint32_t> cameras(vm.cameras.begin(), vm.cameras.end());
        if (offsets.count(field) || cameras.count(field) || field + 8 > vmSize)
            return fail("view manager: the active controller field +0x%X is a controller or camera, or past the view manager's 0x%X bytes",
                        field, vmSize);
        out = field;
        return true;
    }
};

}  // namespace

bool DiscoverPipeline(const Image& img, const Analysis& an, const std::vector<std::uint32_t>& controllers, bool heldCameras,
                      profile::Pipeline& out, Fail& fail) {
    PipelineSteps s{{img, an, fail}};
    profile::Pipeline p;
    std::uint32_t cameraCtor = 0;
    PipelineSteps::ViewManager vm;
    if (!s.CameraCtor(cameraCtor) || !s.FindViewManager(cameraCtor, heldCameras, vm)) return false;
    if (heldCameras) {
        std::uint32_t vmSize = 0;
        if (!s.HeldHookTargets(vm, p, vmSize) || !s.HeldActiveController(vm, controllers, vmSize, p.activeController)) return false;
    } else {
        p.renderCamera = vm.cameras[0];
        if (!s.HookTargets(p) || !s.ActiveController(vm, controllers, p.activeController)) return false;
    }
    out = p;
    return true;
}

}  // namespace uht::bugbear
