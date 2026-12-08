// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo
#include "discovery.h"

#include <algorithm>
#include <array>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <tuple>

#include "x64/rtti.h"

namespace uht::saber::combine {
namespace {

using namespace x64;
using Code = std::map<unsigned, Instruction>;

// rbx, rsi, rdi and r12-r15: where a function keeps a heap pointer across a call.
bool CalleeSaved(unsigned reg) { return reg == 3 || reg == 6 || reg == 7 || reg >= 12; }

// mov dword ptr [base + disp], -1
bool StoresDirty(const Instruction& i, unsigned base, int disp) {
    return i.h.opcode == 0xc7 && i.h.modrm_mod != 3 && i.Width() == 4 && i.Base() == static_cast<int>(base) &&
           i.Disp() == disp && i.Immediate() == -1;
}

// A load of another register from the frame, as an epilogue restores the
// callee-saved ones: mov r64, [rsp + disp] or movaps xmm, [rsp + disp].
bool RestoresOther(const Instruction& i, unsigned reg) {
    const bool gpr = i.h.opcode == 0x8b && i.h.rex_w && i.Reg() != reg;
    const bool xmm = i.h.opcode == 0x0f && i.h.opcode2 == 0x28;
    return (gpr || xmm) && i.Base() == 4;
}

// The register `call` takes its first argument from: mov rcx, reg right before
// it, a register that keeps a heap pointer across the call. 16 when it is not.
unsigned OutputRegister(const Function& f, Code::const_iterator call) {
    if (call == f.code.begin()) return 16;
    const Instruction& move = std::prev(call)->second;
    unsigned reg = 16;
    if (move.h.rex_w && move.h.modrm_mod == 3 && move.h.opcode == 0x8b && move.Reg() == 1) reg = move.Rm();
    if (move.h.rex_w && move.h.modrm_mod == 3 && move.h.opcode == 0x89 && move.Rm() == 1) reg = move.Reg();
    return reg <= 15 && CalleeSaved(reg) ? reg : 16;
}

// What follows a look-at call that wrote a kept camera: the epilogue's
// restores of other registers, then `mov dword [reg + d], -1` and the same at
// d + 0x40. The inverse view's offset `d`, or nothing.
std::optional<int> MarksCachesStale(const Function& f, Code::const_iterator call, unsigned reg) {
    // MudRunner's CAMERA look-at helper restores rbp, rsi and xmm7, and
    // SnowRunner's look-at setter rbx, rbp and rsi, between the call and its stores.
    auto a = std::next(call);
    for (int skipped = 0; a != f.code.end() && skipped < 4 && RestoresOther(a->second, reg); ++skipped) ++a;
    if (a == f.code.end() || std::next(a) == f.code.end()) return std::nullopt;
    const Instruction& first = a->second;
    const Instruction& second = std::next(a)->second;
    if (first.h.opcode != 0xc7 || first.Disp() < 0x80) return std::nullopt;
    if (!StoresDirty(first, reg, first.Disp()) || !StoresDirty(second, reg, first.Disp() + 0x40)) return std::nullopt;
    return first.Disp();
}

// call qword ptr [rip + slot]
bool CallsThrough(const Instruction& i, unsigned slot) {
    return i.h.opcode == 0xff && i.h.modrm_reg == 2 && i.Rip() && i.RipTarget() == slot;
}

bool AnyCall(const Instruction& i) { return i.Call() || (i.h.opcode == 0xff && (i.h.modrm_reg == 2 || i.h.modrm_reg == 3)); }

// movss [mem], xmm
bool StoresFloat(const Instruction& i) {
    return i.h.opcode == 0x0f && i.h.opcode2 == 0x11 && i.h.p_rep == 0xf3 && i.h.modrm_mod != 3;
}

// Where in its `this` the first argument of the function's first call points,
// or -1 when that argument is not the function's own object plus a constant.
int FirstCallObjectArgument(const Image& image, unsigned root) {
    const auto flow = ObjectFlow(image, root);
    for (const auto& [pos, i] : image.Code(root).code) {
        if (!AnyCall(i)) continue;
        const Provenance rcx = flow.at(pos)[1];
        return rcx.kind == Origin::Object ? static_cast<int>(rcx.value) : -1;
    }
    return -1;
}

// A call through D3DXMatrixPerspectiveFovLH that builds a kept camera's
// projection: where in the camera rcx points, the movss stores into the camera
// before the call (xmm register, field), and whether the view-projection is
// marked stale after it.
struct PerspectiveSite {
    unsigned projection = 0;
    std::vector<std::pair<unsigned, unsigned>> stores;
};

std::vector<PerspectiveSite> PerspectiveSites(const Image& image, unsigned perspective, int viewProjection) {
    std::vector<PerspectiveSite> sites;
    for (unsigned root : image.Referencing(perspective)) {
        const Function& f = image.Code(root);
        if (!f.complete) continue;
        std::map<unsigned, Registers> flow;
        try {
            flow = ObjectFlow(image, root);
        } catch (const Rejected&) {
            continue;  // a caller whose object flow does not settle is not a camera setter
        }
        PerspectiveSite site;
        int projection = -1;
        bool marks = false;
        for (const auto& [pos, i] : f.code) {
            const Provenance target = OperandAddress(i, flow.at(pos));
            const bool camera = target.kind == Origin::Object && target.value > 0;
            if (projection < 0) {
                if (CallsThrough(i, perspective)) {
                    const Provenance rcx = flow.at(pos)[1];
                    if (rcx.kind != Origin::Object || rcx.value < 0) break;
                    projection = static_cast<int>(rcx.value);
                } else if (AnyCall(i)) {
                    break;
                } else if (camera && StoresFloat(i)) {
                    site.stores.emplace_back(i.Reg(), static_cast<unsigned>(target.value));
                }
            } else if (camera && target.value == viewProjection && StoresDirty(i, static_cast<unsigned>(i.Base()), i.Disp())) {
                marks = true;
            }
        }
        if (projection < 0 || !marks) continue;
        site.projection = static_cast<unsigned>(projection);
        sites.push_back(std::move(site));
    }
    return sites;
}

// The view is at the camera's +0, so the projection is past it and before the
// cached inverse view.
void CheckProjection(const Discovery& out) {
    Require(out.projection >= 0x40 && out.projection % 16 == 0 && out.projection + 0x40 <= out.inverseView,
            "the projection is not a matrix between the camera's view and its cached inverse view");
}

void D3dxProjection(const Image& image, unsigned perspective, Discovery& out) {
    std::set<unsigned> projections;
    for (const PerspectiveSite& site : PerspectiveSites(image, perspective, static_cast<int>(out.inverseView) + 0x40))
        projections.insert(site.projection);
    Require(projections.size() == 1, "no single D3DXMatrixPerspectiveFovLH call builds a kept camera's projection");
    out.projection = *projections.begin();
    CheckProjection(out);
}

// MudRunner's mirrors: the FOV, aspect and clips the projection's setter
// stores from its arguments (xmm1, xmm2, xmm3, then the far clip) before it
// builds the projection.
void D3dxFrustum(const Image& image, Discovery& out) {
    const unsigned perspective = image.Import("d3dx9_43.dll", "D3DXMatrixPerspectiveFovLH");
    Require(perspective != 0, "the game does not import D3DXMatrixPerspectiveFovLH");
    const int viewProjection = static_cast<int>(out.inverseView) + 0x40;
    std::set<std::array<unsigned, 4>> layouts;  // FOV, aspect, near, far
    for (const PerspectiveSite& site : PerspectiveSites(image, perspective, viewProjection)) {
        const auto& st = site.stores;
        if (site.projection != out.projection || st.size() != 4) continue;
        if (st[0].first != 1 || st[1].first != 2 || st[2].first != 3) continue;
        if (std::set<unsigned>{st[0].second, st[1].second, st[2].second, st[3].second}.size() != 4) continue;
        layouts.insert({st[0].second, st[1].second, st[2].second, st[3].second});
    }
    Require(layouts.size() == 1, "no single projection setter stores the FOV, aspect and clips it builds the projection from");
    const auto& l = *layouts.begin();
    out.verticalFov = l[0];
    out.aspect = l[1];
    out.nearClip = l[2];
    out.farClip = l[3];
    Require(std::min({out.verticalFov, out.aspect, out.nearClip, out.farClip}) >= static_cast<unsigned>(viewProjection) + 0x40,
            "a frustum field overlaps the camera's matrices");
}

// The parts of a [base + index * scale + disp] operand. -1 for a part it lacks.
struct MemoryOperand {
    int base = -1, index = -1;
    unsigned scale = 0;
};
MemoryOperand Operand(const Instruction& i) {
    MemoryOperand m;
    if (!(i.h.flags & F_MODRM) || i.h.modrm_mod == 3) return m;
    if (!(i.h.flags & F_SIB)) {
        m.base = i.Base();
        return m;
    }
    if (!(i.h.modrm_mod == 0 && i.h.sib_base == 5)) m.base = i.h.sib_base + 8 * i.h.rex_b;
    if (!(i.h.sib_index == 4 && !i.h.rex_x)) m.index = i.h.sib_index + 8 * i.h.rex_x;
    m.scale = 1u << i.h.sib_scale;
    return m;
}

// `add reg, qword [base + disp]`: the base, or -1.
int AddsMember(const Instruction& i, unsigned reg) {
    return i.h.opcode == 0x03 && i.h.rex_w && i.h.modrm_mod != 3 && i.Reg() == reg ? i.Base() : -1;
}

void SkinLayout(const Image& image, unsigned multiply, TruckLayout& out) {
    std::set<std::array<unsigned, 6>> layouts;  // bones, stride, world, palette size, inverse binds, palette
    for (unsigned root : image.Referencing(multiply)) {
        const Function& f = image.Code(root);
        if (!f.complete) continue;
        for (auto call = f.code.begin(); call != f.code.end(); ++call) {
            if (!CallsThrough(call->second, multiply)) continue;
            // Back from the call over the slot's own instructions, nearest first.
            std::vector<const Instruction*> back;
            for (auto it = call; it != f.code.begin() && back.size() < 24;) back.push_back(&(--it)->second);
            // Each operand is looked for before the instruction that uses it.
            const auto find = [&](std::size_t from, auto&& match) -> std::size_t {
                for (std::size_t k = from; k < back.size(); ++k)
                    if (match(*back[k])) return k;
                return back.size();
            };
            const auto found = [&](std::size_t k) { return k < back.size(); };
            const std::size_t world = find(0, [](const Instruction& i) {
                return i.h.opcode == 0x8d && i.h.rex_w && i.Reg() == 8 && i.Base() >= 0 && i.Disp() >= 0;
            });
            if (!found(world)) continue;
            const unsigned bone = static_cast<unsigned>(back[world]->Base());
            const std::size_t bones = find(world + 1, [&](const Instruction& i) { return AddsMember(i, bone) >= 0 && i.Disp() >= 0; });
            if (!found(bones)) continue;
            const std::size_t stride = find(bones + 1, [&](const Instruction& i) {
                return i.h.opcode == 0x69 && i.h.modrm_mod == 3 && i.Reg() == bone && i.Rm() == bone && i.Immediate() > 0;
            });
            if (!found(stride)) continue;
            const std::size_t index = find(stride + 1, [&](const Instruction& i) {
                const MemoryOperand m = Operand(i);
                return i.h.opcode == 0x0f && i.h.opcode2 == 0xb7 && i.Reg() == bone && m.base >= 0 && m.index >= 0 && m.scale == 2;
            });
            if (!found(index)) continue;
            const MemoryOperand slot = Operand(*back[index]);
            const std::size_t palette = find(index + 1, [&](const Instruction& i) {
                return i.h.opcode == 0x8b && i.h.rex_w && i.Reg() == static_cast<unsigned>(slot.base) && i.Base() >= 0 && i.Disp() >= 0;
            });
            const std::size_t rdx = find(0, [](const Instruction& i) {
                return i.h.opcode == 0x8b && i.h.rex_w && i.h.modrm_mod == 3 && i.Reg() == 2;
            });
            if (!found(palette) || !found(rdx) || back[rdx]->Rm() != static_cast<unsigned>(slot.index)) continue;
            const int mesh = back[palette]->Base();
            const std::size_t inverse = find(rdx + 1, [&](const Instruction& i) { return AddsMember(i, back[rdx]->Rm()) == mesh && i.Disp() >= 0; });
            if (!found(inverse)) continue;
            const std::size_t matrices = find(inverse + 1, [&](const Instruction& i) {
                return i.h.opcode == 0xc1 && i.h.modrm_reg == 4 && i.h.modrm_mod == 3 && i.h.rex_w && i.Rm() == back[rdx]->Rm() &&
                       i.Immediate() == 6;
            });
            if (!found(matrices)) continue;
            // The palette size: the dwords of the mesh compared between where the
            // mesh was last loaded and the call.
            auto loaded = call;
            while (loaded != f.code.begin()) {
                const Instruction& i = (--loaded)->second;
                if ((i.h.opcode == 0x8b || i.h.opcode == 0x8d) && i.h.rex_w && i.Reg() == static_cast<unsigned>(mesh)) break;
            }
            std::set<unsigned> sizes;
            for (auto it = loaded; it != call; ++it) {
                const Instruction& i = it->second;
                const bool compares = i.h.opcode == 0x39 || ((i.h.opcode == 0x83 || i.h.opcode == 0x81) && i.h.modrm_reg == 7);
                if (compares && i.h.modrm_mod != 3 && i.Width() == 4 && i.Base() == mesh && i.Disp() >= 0) sizes.insert(static_cast<unsigned>(i.Disp()));
            }
            if (sizes.size() != 1) continue;
            layouts.insert({static_cast<unsigned>(back[bones]->Disp()), static_cast<unsigned>(back[stride]->Immediate()),
                            static_cast<unsigned>(back[world]->Disp()), *sizes.begin(), static_cast<unsigned>(back[inverse]->Disp()),
                            static_cast<unsigned>(back[palette]->Disp())});
        }
    }
    Require(layouts.size() == 1, "no single bone palette build multiplies a palette slot's inverse bind by its bone's world matrix");
    const auto& l = *layouts.begin();
    out.modelBones = l[0];
    out.boneStride = l[1];
    out.boneWorld = l[2];
    out.meshPaletteSize = l[3];
    out.meshInverseBinds = l[4];
    out.meshPalette = l[5];
    Require(out.boneStride >= out.boneWorld + 0x40 && out.boneStride <= 0x1000, "the bone record does not hold its world matrix");
    Require(std::set<unsigned>{out.meshPaletteSize, out.meshInverseBinds, out.meshPalette}.size() == 3,
            "the mesh's palette fields overlap");
}

void D3dxLookAt(const Image& image, unsigned lookAt, Discovery& out) {
    std::set<unsigned> inverse;
    for (unsigned root : image.Referencing(lookAt)) {
        const Function& f = image.Code(root);
        if (!f.complete) continue;
        for (auto it = f.code.begin(); it != f.code.end(); ++it) {
            const Instruction& call = it->second;
            // call qword ptr [rip + __imp_D3DXMatrixLookAtLH]
            if (call.h.opcode != 0xff || call.h.modrm_reg != 2 || !call.Rip() || call.RipTarget() != lookAt) continue;
            const unsigned reg = OutputRegister(f, it);
            if (reg > 15) continue;
            const std::optional<int> d = MarksCachesStale(f, it, reg);
            if (!d) continue;
            out.lookAtReturns.push_back(call.next);
            inverse.insert(static_cast<unsigned>(*d));
        }
    }
    Require(!out.lookAtReturns.empty(), "no D3DXMatrixLookAtLH call writes a kept camera and marks both its caches stale");
    Require(inverse.size() == 1, "the camera-writing D3DXMatrixLookAtLH calls disagree on the camera's layout");
    out.inverseView = *inverse.begin();
}

// Every `mov dword [reg + disp32], -1` in the executable section with a
// displacement of at least 0x80 (exactly `disp` when given), as a cache is marked
// stale. A byte that reads as a REX prefix before the opcode may instead end the
// instruction before it, so both starts are given; the callers keep the one that
// is an instruction of a function.
std::vector<unsigned> StaleMarks(const Image& image, std::optional<int> disp) {
    std::vector<unsigned> out;
    const std::uint8_t* bytes = image.Bytes();
    for (unsigned at = image.text.begin; at + 10 <= image.text.end; ++at) {
        if (bytes[at] != 0xc7 || (bytes[at + 1] & 0xf8) != 0x80) continue;
        for (const unsigned start : {at - 1, at}) {
            if (start < image.text.begin || (start != at && (bytes[start] & 0xf0) != 0x40)) continue;
            Instruction i;
            try {
                i = image.Decode(start);
            } catch (const Rejected&) {
                continue;
            }
            if (i.h.opcode != 0xc7 || i.h.modrm_mod != 2 || i.h.modrm_reg != 0 || i.Width() != 4 || i.Immediate() != -1 ||
                i.Base() < 0 || i.Disp() < 0x80 || (disp && i.Disp() != *disp))
                continue;
            out.push_back(start);
        }
    }
    return out;
}

// SnowRunner: the look-at setter is the one function that calls a builder with
// the camera as its output and marks both caches stale straight after.
void EngineLookAt(const Image& image, Discovery& out) {
    std::set<std::tuple<unsigned, unsigned, int>> sites;  // setter, builder, inverse view
    for (unsigned at : StaleMarks(image, std::nullopt)) {
        const unsigned root = image.Root(at);
        if (!root) continue;
        const Function& f = image.Code(root);
        if (!f.complete) continue;
        const auto mark = f.code.find(at);
        if (mark == f.code.end()) continue;
        // Back over the epilogue's restores to the call.
        auto call = mark;
        for (int skipped = 0; call != f.code.begin() && skipped <= 4; ++skipped) {
            --call;
            if (call->second.Call()) break;
        }
        if (!call->second.Call() || !image.text.Contains(call->second.Target())) continue;
        const unsigned reg = OutputRegister(f, call);
        if (reg > 15 || mark->second.Base() != static_cast<int>(reg)) continue;
        const std::optional<int> d = MarksCachesStale(f, call, reg);
        if (!d) continue;
        sites.emplace(root, static_cast<unsigned>(call->second.Target()), *d);
    }
    Require(sites.size() == 1, "no single look-at setter writes a kept camera and marks both its caches stale");
    const auto [setter, builder, inverse] = *sites.begin();
    Require(image.Root(builder) == builder, "the look-at builder is not a function entry");
    out.setLookAt = setter;
    out.inverseView = static_cast<unsigned>(inverse);
}

// SnowRunner: the perspective setter stores its FOV and aspect arguments (xmm1,
// xmm2) side by side in the camera before it calls anything, and marks the
// view-projection stale. The orthographic setter stores its width and height
// the same way; what sets the FOV apart is that the camera's FOV setter writes
// that field alone, from xmm1, and marks the view-projection stale too.
void EnginePerspective(const Image& image, Discovery& out) {
    const int viewProjection = static_cast<int>(out.inverseView) + 0x40;
    std::set<std::pair<unsigned, unsigned>> pairs;  // function, first of the two fields
    std::set<unsigned> alone;                       // fields a setter writes alone from xmm1
    std::set<unsigned> seen;
    for (unsigned at : StaleMarks(image, viewProjection)) {
        const unsigned root = image.Root(at);
        if (!root || !seen.insert(root).second) continue;
        const Function& f = image.Code(root);
        if (!f.complete) continue;
        const auto flow = ObjectFlow(image, root);
        std::map<unsigned, unsigned> stored;  // xmm register -> camera field, before the first call
        bool marks = false;
        bool called = false;
        for (const auto& [pos, i] : f.code) {
            const Provenance target = OperandAddress(i, flow.at(pos));
            const bool camera = target.kind == Origin::Object && target.value > 0;
            if (i.Call()) called = true;
            if (!called && camera && i.h.opcode == 0x0f && i.h.opcode2 == 0x11 && i.h.p_rep == 0xf3 && i.h.modrm_mod != 3)
                stored.emplace(i.Reg(), static_cast<unsigned>(target.value));
            if (camera && StoresDirty(i, static_cast<unsigned>(i.Base()), i.Disp()) && target.value == viewProjection) marks = true;
        }
        if (!marks) continue;
        const auto fov = stored.find(1), aspect = stored.find(2);
        if (fov != stored.end() && stored.size() == 1) alone.insert(fov->second);
        if (fov != stored.end() && aspect != stored.end() && aspect->second == fov->second + 4 && fov->second % 4 == 0)
            pairs.emplace(root, fov->second);
    }
    std::set<std::pair<unsigned, unsigned>> setters;
    for (const auto& pair : pairs)
        if (alone.count(pair.second)) setters.insert(pair);
    Require(setters.size() == 1, "no single perspective setter stores the FOV and aspect it is given");
    out.setPerspective = setters.begin()->first;
    out.verticalFov = setters.begin()->second;
    Require(out.verticalFov >= static_cast<unsigned>(viewProjection) + 0x40, "the FOV field overlaps the camera's matrices");
}

void CameraViews(const Image& image, Discovery& out) {
    if (const unsigned lookAt = image.Import("d3dx9_43.dll", "D3DXMatrixLookAtLH")) {
        D3dxLookAt(image, lookAt, out);
        const unsigned perspective = image.Import("d3dx9_43.dll", "D3DXMatrixPerspectiveFovLH");
        Require(perspective != 0, "the game builds its views with d3dx9 but not its projections");
        D3dxProjection(image, perspective, out);
        return;
    }
    EngineLookAt(image, out);
    EnginePerspective(image, out);
    const int projection = FirstCallObjectArgument(image, out.setPerspective);
    Require(projection >= 0, "the perspective setter's first call is not given a place in the camera");
    out.projection = static_cast<unsigned>(projection);
    CheckProjection(out);
}

// MudRunner's mirrors: the skinned truck's layout and the types the walk to it checks.
void Truck(const Image& image, Discovery& out) {
    const unsigned multiply = image.Import("d3dx9_43.dll", "D3DXMatrixMultiply");
    Require(multiply != 0, "the game does not import D3DXMatrixMultiply");
    D3dxFrustum(image, out);
    SkinLayout(image, multiply, out.truck);
    out.truck.truckType = TypeDescriptor(image, ".?AVTRUCK@combine@@");
    out.truck.modelType = TypeDescriptor(image, ".?AVMODEL@combine@@");
    Require(out.truck.truckType && out.truck.modelType, "combine::TRUCK or combine::MODEL has no RTTI");
}

void Gui(const Image& image, Discovery& out) {
    out.guiSystemSlot = SingletonSlot(image, ".?AV?$SINGLETON_OBJECT@VGUI_SYSTEM@combine@@@combine@@",
                                     ".?AVGUI_SYSTEM@combine@@");
    out.driveLogicSlot = SingletonSlot(image, ".?AV?$SINGLETON_OBJECT@VDRIVE_LOGIC@combine@@@combine@@",
                                     ".?AVDRIVE_LOGIC@combine@@");
    out.spinTiresSlot = SingletonSlot(image, ".?AV?$SINGLETON_OBJECT@VSPIN_TIRES@combine@@@combine@@",
                                     ".?AVSPIN_TIRES@combine@@");
    const unsigned gui = TypeDescriptor(image, ".?AVGUI_SYSTEM@combine@@");
    const unsigned singleton = TypeDescriptor(image, ".?AV?$SINGLETON_OBJECT@VGUI_SYSTEM@combine@@@combine@@");
    Require(gui && singleton, "GUI_SYSTEM or its SINGLETON_OBJECT base has no RTTI");
    std::set<int> offsets;
    for (const Locator& l : Locators(image, gui))
        if (l.offset == 0)
            for (const auto& [td, offset] : Bases(image, l))
                if (td == singleton) offsets.insert(offset);
    Require(offsets.size() == 1, "GUI_SYSTEM's SINGLETON_OBJECT base is not at one offset");
    out.guiSystemBase = *offsets.begin();
    out.guiDialog = TypeDescriptor(image, ".?AVGUI_DIALOG@combine@@");
    Require(out.guiDialog != 0, "combine::GUI_DIALOG has no RTTI");
}

bool Run(ImageView view, Discovery& result, bool gui, bool truck) {
    result = {};
    try {
        Image image(view);
        Discovery found;
        CameraViews(image, found);
        if (gui) Gui(image, found);
        if (truck && !found.lookAtReturns.empty()) {
            try {
                Truck(image, found);
            } catch (const Rejected& error) {
                found.verticalFov = found.aspect = found.nearClip = found.farClip = 0;
                found.truck = {};
                found.truckError = error.what();
            }
        }
        result = std::move(found);
        return true;
    } catch (const Rejected& error) {
        result.error = error.what();
        return false;
    }
}

}  // namespace

bool IsCombineImage(ImageView view) {
    static constexpr char kNamespace[] = "@combine@@";
    const std::uint8_t* end = view.data + view.size;
    return std::search(view.data, end, kNamespace, kNamespace + sizeof kNamespace - 1) != end;
}

bool Discover(ImageView view, Discovery& result) { return Run(view, result, true, true); }

bool DiscoverCamera(ImageView view, Discovery& result) { return Run(view, result, false, false); }

bool DiscoverTruck(ImageView view, Discovery& result) {
    return Run(view, result, false, true) && !result.lookAtReturns.empty() && result.truckError.empty();
}

}  // namespace uht::saber::combine
