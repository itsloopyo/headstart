// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discovery_steps.h"

#include <optional>

namespace uht::gamebryo::discovery {

int32_t FrustumOrtho(Image& image) {
    // NiFrustum's viewer string prints its fields as near, far, left, right,
    // top, bottom and the orthographic byte: each float is loaded (fld or
    // movss) and stored as a double to the format's stack arguments, near
    // lowest. Fallout 3 0xC92DE0, New Vegas Steam 0xA71BC0. The view code
    // reads the frustum as left, right, top, bottom, near and far floats from
    // its start, so any other order refuses; what is found is its extent.
    struct FrustumRead {
        std::vector<int32_t> fields;
        int32_t ortho;
    };
    std::vector<FrustumRead> frustumReads;
    for (uint32_t text : image.Strings("%s = (N=%g,F=%g,L=%g,R=%g,T=%g,B=%g,O=%u)"))
        for (uint32_t reference : image.CodeReferences(text)) {
            if (reference < 1 || image.Read<uint8_t>(reference - 1) != 0x68) continue;
            for (uint32_t entry : image.Enclosing(reference - 1)) {
                const auto& code = image.Function(entry);
                const size_t push = IndexOf(code, reference - 1);
                std::map<int32_t, int32_t> stored;  // stack slot -> frustum field
                std::set<int> bases;
                std::vector<int32_t> orthos;
                std::optional<int32_t> loaded;
                for (size_t n = 0; n < push; ++n) {
                    const auto& i = code[n];
                    const bool member = i.decoded.modrm_mod != 3 && i.Base() >= 0 && i.Base() != 4 && i.Base() != 5 && i.Index() == -1;
                    if (FloatLoad(i) && member) {
                        loaded = i.Disp();
                        bases.insert(i.Base());
                    } else if (i.Op() == 0x0F && i.decoded.opcode2 == 0xB6 && member) {
                        orthos.push_back(i.Disp());
                        bases.insert(i.Base());
                    } else if (loaded && i.Base() == 4 && i.Index() == -1 &&
                               ((i.Op() == 0xDD && i.decoded.modrm_reg == 3) ||
                                (i.Op() == 0x0F && i.decoded.opcode2 == 0x11 && i.decoded.p_rep == 0xF2))) {
                        stored[i.Disp()] = *loaded;
                        loaded.reset();
                    }
                }
                if (stored.size() != 6 || orthos.size() != 1 || bases.size() != 1) continue;
                FrustumRead read{{}, orthos.front()};
                for (const auto& [slot, field] : stored) read.fields.push_back(field);
                frustumReads.push_back(read);
            }
        }
    Require(frustumReads.size() == 1, "NiFrustum viewer string's reads of the frustum: expected one candidate, found " +
                                          std::to_string(frustumReads.size()));
    const FrustumRead& frustum = frustumReads.front();
    Require(frustum.fields == std::vector<int32_t>{0x10, 0x14, 0, 4, 8, 0xC} && frustum.ortho == 0x18,
            "NiFrustum's fields are not left, right, top, bottom, near and far with the orthographic byte at +0x18");
    return frustum.ortho;
}

uint32_t SidePlanes(Image& image, uint32_t builder, int32_t ortho) {
    // The plane builder tests the orthographic byte (cmp byte [frustum+ortho],
    // 0; jcc) and on either path stores the left plane first, then right, top
    // and bottom: Fallout 3 movups [edi+0x20], New Vegas mov [esi+0x20].
    const auto& planes = image.Function(builder);
    const ThisTrack planesThis = TrackThis(planes);
    const auto firstStore = [&](size_t from) -> std::optional<uint32_t> {
        for (size_t n = from; n < planes.size(); ++n) {
            const auto& i = planes[n];
            const bool store = i.Op() == 0x89 || i.Op() == 0xC7 || SseStore(i) || (i.Op() == 0xD9 && i.decoded.modrm_reg == 3) ||
                (i.Op() == 0x0F && i.decoded.opcode2 == 0x11 && !i.decoded.p_rep && !i.decoded.p_66);
            if (store && i.decoded.modrm_mod != 3 && planesThis.Based(n, i)) return static_cast<uint32_t>(i.Disp());
        }
        return std::nullopt;
    };
    std::vector<uint32_t> sides;
    for (size_t n = 0; n < planes.size(); ++n) {
        const auto& cmp = planes[n];
        if (cmp.Op() != 0x80 || cmp.decoded.modrm_reg != 7 || cmp.decoded.modrm_mod == 3 || cmp.Base() < 0 || cmp.Base() == 4 ||
            cmp.Base() == 5 || cmp.Index() != -1 || cmp.Disp() != ortho || cmp.decoded.imm.imm8 != 0)
            continue;
        for (size_t k = n + 1; k < planes.size() && k <= n + 2; ++k) {
            const auto& branch = planes[k];
            const bool shortJcc = branch.Op() == 0x74 || branch.Op() == 0x75;
            const bool nearJcc = branch.Op() == 0x0F && (branch.decoded.opcode2 == 0x84 || branch.decoded.opcode2 == 0x85);
            if (!shortJcc && !nearJcc) continue;
            if (k + 1 >= planes.size() || Unconditional(planes[k + 1])) break;
            const auto through = firstStore(k + 1), jumped = firstStore(IndexOf(planes, branch.Target()));
            if (through && jumped && *through == *jumped) sides.push_back(*through);
            break;
        }
    }
    return Unique(sides, "plane builder's first side plane on both paths of the orthographic test");
}

uint32_t CameraSize(Image& image, uint32_t cameraVtable) {
    // The bytes an NiCamera takes: callers allocate them (push size; call
    // new) and hand the block to the constructor, a function that stores
    // NiCamera's vtable, in ecx straight from eax or through the frame slot
    // eax was kept in. Fallout 3 0x594094 and New Vegas Steam 0x49FDB6 push 0x114.
    std::set<uint32_t> cameraSizes;
    for (uint32_t operand : image.CodeReferences(cameraVtable)) {
        // mov dword [r], vtable (C7 0r) or mov dword [r+d8], vtable (C7 4r d8).
        const uint32_t store = operand >= 2 && image.Read<uint8_t>(operand - 2) == 0xC7 ? operand - 2
            : operand >= 3 && image.Read<uint8_t>(operand - 3) == 0xC7 ? operand - 3 : 0;
        if (!store) continue;
        for (uint32_t ctor : image.Enclosing(store))
            for (uint32_t site : image.CallSites(ctor))
                for (uint32_t caller : image.Enclosing(site)) {
                    const auto& code = image.Function(caller);
                    const size_t call = IndexOf(code, site);
                    bool inEcx = true, inEax = false;
                    int32_t slot = 0;
                    for (size_t k = call; k-- > 0 && call - k <= 12;) {
                        const auto& i = code[k];
                        if (inEcx) {
                            if (i.MovReg(1, 0)) {
                                inEcx = false;
                                inEax = true;
                            } else if (i.Op() == 0x8B && i.decoded.modrm_reg == 1 && i.Base() == 5 && i.Index() == -1) {
                                inEcx = false;
                                slot = i.Disp();
                            } else if (Writes(i, 1)) {
                                break;
                            }
                            continue;
                        }
                        if (!inEax) {
                            if (i.Op() == 0x89 && i.decoded.modrm_reg == 0 && i.Base() == 5 && i.Index() == -1 && i.Disp() == slot)
                                inEax = true;
                            else if (i.Call() || (i.Op() != 0x83 && i.Base() == 5 && i.Index() == -1 && i.Disp() == slot))
                                break;
                            continue;
                        }
                        if (i.Call()) {
                            if (k > 0 && code[k - 1].Op() == 0x68) cameraSizes.insert(code[k - 1].decoded.imm.imm32);
                            break;
                        }
                        if (Writes(i, 0)) break;
                    }
                }
    }
    return Unique(std::vector<uint32_t>(cameraSizes.begin(), cameraSizes.end()), "bytes allocated for an NiCamera");
}

void DiscoverCamera(Image& image, Bindings& bindings) {
    auto& p = bindings.addr;
    auto& l = bindings.layout;
    bindings.playerVtables = {ClassVtable(image, "PlayerCharacter")};
    bindings.sceneVtable = ClassVtable(image, "SceneGraph");
    bindings.cameraVtable = ClassVtable(image, "NiCamera");

    // SceneGraph::SetCameraFOV reads its camera member early, off the receiver.
    const auto& fov = image.Function(static_cast<uint32_t>(p.setCameraFov));
    const ThisTrack fovThis = TrackThis(fov);
    std::vector<uint32_t> cameraFields;
    for (size_t n = 0; n < std::min<size_t>(fov.size(), 18); ++n)
        if (fov[n].Op() == 0x8B && fov[n].Disp() > 0 && fovThis.Based(n, fov[n]))
            cameraFields.push_back(static_cast<uint32_t>(fov[n].Disp()));
    l.sceneCamera = Unique(cameraFields, "SceneGraph camera field");

    // NiCamera::SetViewFrustum, called by it: copies the argument's floats into
    // the camera's frustum, as fld/fstp (New Vegas) or mov/mov (Fallout 3).
    std::vector<uint32_t> frustums;
    const auto fovCalls = image.Calls(static_cast<uint32_t>(p.setCameraFov));
    for (uint32_t call : std::set<uint32_t>(fovCalls.begin(), fovCalls.end())) {
        const auto& setter = image.Function(call);
        if (setter.size() > 100 || setter.size() < 4) continue;
        int argument = -1;
        if (setter[0].Op() == 0x8B && setter[0].Base() == 4 && setter[0].Index() == -1 && setter[0].Disp() == 4)
            argument = setter[0].decoded.modrm_reg;
        else if (setter[0].Op() == 0x55 && setter[1].MovReg(5, 4) && setter[2].Op() == 0x8B && setter[2].Base() == 5 &&
                 setter[2].Index() == -1 && setter[2].Disp() == 8)
            argument = setter[2].decoded.modrm_reg;
        if (argument < 0) continue;
        for (size_t i = 1; i + 5 < setter.size(); ++i) {
            bool copies = true;
            uint32_t first = 0;
            for (size_t n = 0; n < 3 && copies; ++n) {
                const auto& load = setter[i + 2*n];
                const auto& store = setter[i + 2*n + 1];
                const bool x87 = load.Op() == 0xD9 && load.decoded.modrm_reg == 0 && store.Op() == 0xD9 && store.decoded.modrm_reg == 3;
                const bool moves = load.Op() == 0x8B && store.Op() == 0x89 && load.decoded.modrm_reg == store.decoded.modrm_reg;
                copies = (x87 || moves) && load.Base() == argument && load.Index() == -1 &&
                    load.Disp() == 4 * static_cast<int32_t>(n) && store.Base() == 1 && store.Index() == -1 && store.Disp() > 0;
                if (n == 0) first = static_cast<uint32_t>(store.Disp());
                copies = copies && static_cast<uint32_t>(store.Disp()) == first + 4*n;
            }
            if (copies) frustums.push_back(first);
        }
    }
    l.cameraFrustum = Unique(frustums, "camera float frustum setter");

    // NiCamera's virtual update ends in the projection rebuild, which reads the
    // world rotation and frustum and writes the projection (x87 or SSE).
    std::vector<uint32_t> projections;
    std::vector<uint32_t> worldUpdates;
    for (uint32_t method : Methods(image, bindings.cameraVtable)) {
        const auto calls = image.Calls(method);
        if (calls.size() != 2 || image.Function(method).size() > 20) continue;
        const auto& update = image.Function(calls.back());
        std::set<int32_t> inputs, outputs, positions;
        for (const auto& i : update) {
            if (i.Base() != 1 || i.Index() != -1) continue;
            if (FloatLoad(i)) inputs.insert(i.Disp());
            if ((i.Op() == 0xD9 && i.decoded.modrm_reg == 3) || SseStore(i)) outputs.insert(i.Disp());
            if (i.Op() == 0x8B) positions.insert(i.Disp());
            if (i.Op() == 0x0F && i.decoded.opcode2 == 0x7E && i.decoded.p_rep == 0xF3) {
                positions.insert(i.Disp());
                positions.insert(i.Disp() + 4);
            }
        }
        if (inputs.size() < 12 || outputs.size() < 12 || !inputs.count(static_cast<int32_t>(l.cameraFrustum + 4))) continue;
        const uint32_t transform = static_cast<uint32_t>(*inputs.begin());
        bool matrix = true;
        for (uint32_t n = 0; n < 9; ++n) matrix &= inputs.count(static_cast<int32_t>(transform + 4*n)) != 0;
        if (!matrix || positions.size() != 3) continue;
        const uint32_t position = static_cast<uint32_t>(*positions.begin());
        if (!positions.count(static_cast<int32_t>(position + 4)) || !positions.count(static_cast<int32_t>(position + 8))) continue;
        Require(position == transform + 36 && position + 12 <= l.cameraFrustum, "camera transform overlap or width mismatch");
        projections.push_back(calls.back());
        worldUpdates.push_back(calls.front());
        l.cameraTransform = transform;
        l.cameraPosition = position;
    }
    p.updateCameraProjection = Unique(projections, "NiCamera virtual update to projection rebuild");

    // The world-transform update copies the 52-byte transform into the world
    // one: rep movsd of 13 dwords (New Vegas, behind a thunk) or three movups
    // and a dword (Fallout 3, inlined into the camera's first call).
    const uint32_t first = Unique(worldUpdates, "NiCamera base world update");
    std::set<uint32_t> nearby{first};
    for (uint32_t call : image.Calls(first)) nearby.insert(call);
    std::vector<uint32_t> copiers;
    for (uint32_t candidate : nearby) {
        const auto& code = image.Function(candidate);
        const ThisTrack self = TrackThis(code);
        bool rep = false;
        std::set<int32_t> wide, dword;
        for (size_t n = 0; n < code.size(); ++n) {
            const auto& i = code[n];
            if (i.Op() == 0xB9 && i.decoded.imm.imm32 == 13)
                for (size_t k = n + 1; k < code.size() && k <= n + 6; ++k) {
                    if (code[k].Op() == 0xA5 && code[k].decoded.p_rep == 0xF3) { rep = true; break; }
                    if (Writes(code[k], 1) || Unconditional(code[k])) break;
                }
            if (!self.Based(n, i) || i.decoded.modrm_mod == 3) continue;
            if (i.Op() == 0x0F && i.decoded.opcode2 == 0x11 && !i.decoded.p_rep && !i.decoded.p_66) wide.insert(i.Disp());
            if (i.Op() == 0x89) dword.insert(i.Disp());
        }
        const int32_t t = static_cast<int32_t>(l.cameraTransform);
        const bool sse = wide.count(t) && wide.count(t + 0x10) && wide.count(t + 0x20) && dword.count(t + 0x30);
        if (rep || sse) copiers.push_back(candidate);
    }
    const uint32_t worldUpdate = Unique(copiers, "NiAVObject world-transform update");
    const auto& worldCode = image.Function(worldUpdate);
    const ThisTrack worldThis = TrackThis(worldCode);
    // The parent: mov R,[this+parent], then lea X,[R+transform] or
    // add R,transform before R changes.
    std::vector<uint32_t> parentMembers;
    for (size_t n = 0; n < worldCode.size(); ++n) {
        const auto& load = worldCode[n];
        if (load.Op() != 0x8B || load.Disp() <= 0 || !worldThis.Based(n, load)) continue;
        const int reg = load.decoded.modrm_reg;
        for (size_t k = n + 1; k < worldCode.size() && k <= n + 12; ++k) {
            const auto& i = worldCode[k];
            const bool lea = i.Op() == 0x8D && i.Base() == reg && i.Index() == -1 && i.Disp() == static_cast<int32_t>(l.cameraTransform);
            const bool add = (i.Op() == 0x83 || i.Op() == 0x81) && i.decoded.modrm_mod == 3 && i.decoded.modrm_reg == 0 &&
                i.decoded.modrm_rm == reg &&
                (i.Op() == 0x83 ? static_cast<uint32_t>(i.decoded.imm.imm8) : i.decoded.imm.imm32) == l.cameraTransform;
            if (lea || add) {
                parentMembers.push_back(static_cast<uint32_t>(load.Disp()));
                break;
            }
            if (Writes(i, reg) || i.Call()) break;
        }
    }
    l.nodeParent = Unique(parentMembers, "world-transform parent owner");

    // Composition multiplies the parent's scale by the local one:
    // fld [a+s]; mov ecx,[ebp+12]; fmul [ecx+s] (New Vegas) or
    // movss xmmN,[a+s]; ... mulss xmmN,[b+s] (Fallout 3).
    const auto compose = Unique(image.Calls(worldUpdate), "parent/local transform composition");
    std::vector<uint32_t> scales;
    const auto& composeCode = image.Function(compose);
    for (size_t n = 0; n + 2 < composeCode.size(); ++n) {
        const auto& load = composeCode[n];
        if (load.Op() == 0xD9 && load.decoded.modrm_reg == 0 && load.Base() == 0 && composeCode[n+1].Load(1,5,12) &&
            composeCode[n+2].Op() == 0xD8 && composeCode[n+2].decoded.modrm_reg == 1 &&
            composeCode[n+2].Base() == 1 && composeCode[n+2].Disp() == load.Disp())
            scales.push_back(static_cast<uint32_t>(load.Disp()));
        if (load.Op() == 0x0F && load.decoded.opcode2 == 0x10 && load.decoded.p_rep == 0xF3 && load.decoded.modrm_mod != 3 &&
            load.Base() >= 0 && load.Index() == -1)
            for (size_t k = n + 1; k < composeCode.size() && k <= n + 3; ++k) {
                const auto& mul = composeCode[k];
                if (mul.Op() == 0x0F && mul.decoded.opcode2 == 0x59 && mul.decoded.p_rep == 0xF3 && mul.decoded.modrm_mod != 3 &&
                    mul.decoded.modrm_reg == load.decoded.modrm_reg && mul.Base() >= 0 && mul.Base() != 1 && mul.Base() != 4 &&
                    mul.Base() != 5 && mul.Index() == -1 && mul.Disp() == load.Disp()) {
                    scales.push_back(static_cast<uint32_t>(load.Disp()));
                    break;
                }
                if (mul.Op() == 0x0F && (mul.decoded.flags & F_MODRM) && mul.decoded.modrm_reg == load.decoded.modrm_reg && !SseStore(mul)) break;
            }
    }
    const uint32_t scale = Unique(scales,"float transform scale composition");
    Require(scale == 48,"NiTransform float rotation/translation/scale widths");
    l.nodeWorldScale = l.cameraTransform + scale;

    // NiCullingProcess builds its planes from the camera's frustum and world
    // transform: New Vegas through a helper that copies the 7-dword frustum
    // and makes one call, Fallout 3 with that helper inlined (movups, movq and
    // a dword from the frustum, lea of the transform, lea ecx; call).
    std::vector<uint32_t> planeFunctions;
    const auto cullingMethods = Methods(image, ClassVtable(image, "NiCullingProcess"));
    for (uint32_t method : std::set<uint32_t>(cullingMethods.begin(), cullingMethods.end())) {
        const auto& body = image.Function(method);
        for (size_t i = 1; i < body.size(); ++i) {
            if (!body[i].Call()) continue;
            if (i >= 3 && body[i-3].Op() == 0x8D && body[i-3].Disp() == static_cast<int32_t>(l.cameraFrustum)) {
                const auto& copy = image.Function(body[i].Target());
                bool sevenWords = false, transform = false;
                std::vector<uint32_t> targets;
                for (const auto& op : copy) {
                    sevenWords |= op.Op() == 0xB9 && op.decoded.imm.imm32 == 7;
                    transform |= op.Op() == 0x83 && op.decoded.modrm_mod == 3 && op.decoded.modrm_reg == 0 &&
                        op.decoded.imm.imm8 == l.cameraTransform;
                    if (op.Call()) targets.push_back(op.Target());
                }
                if (sevenWords && transform && targets.size() == 1) planeFunctions.push_back(targets.front());
            }
            if (body[i-1].Op() != 0x8D || body[i-1].decoded.modrm_reg != 1) continue;
            std::set<int> transformBases;
            std::map<int, int> frustumParts;  // base -> bits: movups F, movq F+16, mov F+24
            const int32_t f = static_cast<int32_t>(l.cameraFrustum);
            for (size_t k = i >= 13 ? i - 13 : 0; k + 1 < i; ++k) {
                const auto& op = body[k];
                if (op.Base() < 0 || op.Index() != -1 || op.decoded.modrm_mod == 3) continue;
                if (op.Op() == 0x8D && op.Disp() == static_cast<int32_t>(l.cameraTransform)) transformBases.insert(op.Base());
                if (op.Op() == 0x0F && op.decoded.opcode2 == 0x10 && !op.decoded.p_rep && !op.decoded.p_66 && op.Disp() == f)
                    frustumParts[op.Base()] |= 1;
                if (op.Op() == 0x0F && op.decoded.opcode2 == 0x7E && op.decoded.p_rep == 0xF3 && op.Disp() == f + 16)
                    frustumParts[op.Base()] |= 2;
                if (op.Op() == 0x8B && op.Disp() == f + 24) frustumParts[op.Base()] |= 4;
            }
            for (const auto& [base, bits] : frustumParts)
                if (bits == 7 && transformBases.count(base)) planeFunctions.push_back(body[i].Target());
        }
    }
    p.calcCullingPlanes = Unique(planeFunctions, "NiCullingProcess camera/frustum plane builder");

    const int32_t ortho = FrustumOrtho(image);
    l.frustumBytes = (static_cast<uint32_t>(ortho) + 1 + 3) & ~3u;
    l.sidePlanes = SidePlanes(image, static_cast<uint32_t>(p.calcCullingPlanes), ortho);
    l.cameraSize = CameraSize(image, bindings.cameraVtable);
    Require(l.cameraSize >= l.cameraFrustum + l.frustumBytes, "NiCamera allocation ends inside its frustum");
}

void DiscoverRenderPasses(Image& image, Bindings& bindings) {
    auto& p = bindings.addr;
    auto& l = bindings.layout;
    std::vector<std::pair<uint32_t, uint32_t>> sky;  // method, render pass global
    bindings.skyVtable = NetVtable(image, "SkyShader");
    bindings.geometryVtables = DerivedVtables(image, "NiGeometry");
    // SkyShader's geometry upload: mov R,[pass global]; ...; mov R2,[R];
    // lea X,[R2+transform], all early in the method.
    const auto skyMethods = Methods(image, bindings.skyVtable);
    for (uint32_t method : std::set<uint32_t>(skyMethods.begin(), skyMethods.end())) {
        const auto& code = image.Function(method);
        const size_t end = std::min<size_t>(code.size(), 30);
        for (size_t n = 0; n < end; ++n) {
            const auto& load = code[n];
            if (!((load.Op() == 0x8B || load.Op() == 0xA1) && !load.decoded.p_66 && image.Data(load.Absolute()))) continue;
            const int reg = load.Op() == 0xA1 ? 0 : load.decoded.modrm_reg;
            size_t k = n + 1;
            for (; k < end; ++k) {
                const auto& i = code[k];
                if (i.Base() == reg || Writes(i, reg) || i.Call()) break;
            }
            if (k >= end || code[k].Op() != 0x8B || code[k].Base() != reg || code[k].Index() != -1 || code[k].Disp() != 0) continue;
            const int pass = code[k].decoded.modrm_reg;
            for (size_t m = k + 1; m < end; ++m) {
                const auto& i = code[m];
                if (i.Op() == 0x8D && i.Base() == pass && i.Index() == -1 && i.Disp() == static_cast<int32_t>(l.cameraTransform)) {
                    sky.emplace_back(method, load.Absolute());
                    break;
                }
                if (Writes(i, pass) || i.Call()) break;
            }
        }
    }
    const auto skyPass = Unique(sky, "SkyShader geometry transform upload");
    p.setupSkyGeometry = skyPass.first;
    p.currentRenderPass = skyPass.second;
    // The accumulator's camera: call (mov eax,[G]; ret); then, past at most
    // four SSE instructions that leave eax alone, mov eax,[eax+camera].
    const auto& skyCode = image.Function(static_cast<uint32_t>(p.setupSkyGeometry));
    std::vector<std::pair<uint32_t, uint32_t>> accumulators;
    for (size_t i = 0; i + 1 < skyCode.size(); ++i) if (skyCode[i].Call()) {
        const auto& getter = image.Function(skyCode[i].Target());
        if (getter.size() != 2 || getter[0].Op() != 0xA1 || getter[1].Op() != 0xC3 || !image.Data(getter[0].Absolute())) continue;
        size_t k = i + 1;
        while (k < skyCode.size() && k <= i + 4 && skyCode[k].Op() == 0x0F && skyCode[k].Base() != 0 &&
               !Writes(skyCode[k], 0))
            ++k;
        if (k >= skyCode.size()) continue;
        const auto& next = skyCode[k];
        if (next.Op() == 0x8B && next.decoded.modrm_reg == 0 && next.Base() == 0 && next.Index() == -1 && next.Disp() > 0)
            accumulators.emplace_back(getter[0].Absolute(), static_cast<uint32_t>(next.Disp()));
    }
    const auto accumulator = Unique(accumulators, "sky accumulator camera getter");
    p.currentAccumulator = accumulator.first;
    l.accumulatorCamera = accumulator.second;

    const uint32_t accumulatorTable = NetVtable(image, "BSShaderAccumulator");
    bindings.accumulatorVtable = accumulatorTable;
    const auto accumulatorMethods = Methods(image, accumulatorTable);
    // The current accumulator's setter: the one short function storing it.
    std::vector<uint32_t> setters;
    const uint32_t current = static_cast<uint32_t>(p.currentAccumulator);
    for (uint32_t reference : image.CodeReferences(current)) {
        uint32_t start = 0;
        if (reference >= 1 && image.Exec(reference - 1, 5) && image.Read<uint8_t>(reference - 1) == 0xA3) start = reference - 1;
        else if (reference >= 2 && image.Exec(reference - 2, 6) && image.Read<uint8_t>(reference - 2) == 0x89 &&
                 (image.Read<uint8_t>(reference - 1) & 0xC7) == 0x05) start = reference - 2;
        if (!start) continue;
        for (uint32_t entry : image.Enclosing(start, 0x100))
            if (image.Function(entry).size() <= 30) setters.push_back(entry);
    }
    const uint32_t setAccumulator = Unique(setters, "current accumulator setter");
    // The renderer's accumulator dispatch, a cdecl (camera, accumulator,
    // flags): sets the accumulator (the register pushed for the setter), then
    // makes three virtual calls on it, the last a tail jump, the first the
    // one that stores the camera.
    std::vector<uint32_t> renderers;
    for (uint32_t site : image.CallSites(setAccumulator)) for (uint32_t entry : image.Enclosing(site, 0x100)) {
        const auto& code = image.Function(entry);
        if (code.size() > 80) continue;
        const size_t at = IndexOf(code, site);
        int accumulatorReg = -1;
        for (size_t k = at; k-- > 0 && at - k <= 6;) {
            if (code[k].Op() >= 0x50 && code[k].Op() <= 0x57) { accumulatorReg = code[k].Op() - 0x50; break; }
            if (code[k].Op() == 0x6A || code[k].Op() == 0x68 || (code[k].Op() == 0xFF && code[k].decoded.modrm_reg == 6) ||
                code[k].Call()) break;
        }
        if (accumulatorReg < 0) continue;
        std::vector<uint32_t> slots;
        bool tail = false;
        for (size_t n = 0; n + 1 < code.size(); ++n) {
            const auto& load = code[n];
            if (load.Op() != 0x8B || load.Base() != accumulatorReg || load.Index() != -1 || load.Disp() != 0) continue;
            const int table = load.decoded.modrm_reg;
            for (size_t k = n + 1; k < code.size() && k <= n + 6; ++k) {
                const auto& i = code[k];
                if (i.Op() == 0xFF && (i.decoded.modrm_reg == 2 || i.decoded.modrm_reg == 4) && i.decoded.modrm_mod != 3 &&
                    i.Base() == table && i.Index() == -1 && i.Disp() > 0 && i.Disp() % 4 == 0) {
                    slots.push_back(static_cast<uint32_t>(i.Disp()) / 4);
                    tail |= i.decoded.modrm_reg == 4;
                    break;
                }
                if (i.Op() == 0x8B && i.Base() == table && i.Index() == -1 && i.Disp() > 0 && i.Disp() % 4 == 0) {
                    const int target = i.decoded.modrm_reg;
                    for (size_t m = k + 1; m < code.size() && m <= k + 6; ++m) {
                        const auto& j = code[m];
                        if (j.Op() == 0xFF && j.decoded.modrm_mod == 3 && j.decoded.modrm_rm == target &&
                            (j.decoded.modrm_reg == 2 || j.decoded.modrm_reg == 4)) {
                            slots.push_back(static_cast<uint32_t>(i.Disp()) / 4);
                            tail |= j.decoded.modrm_reg == 4;
                            break;
                        }
                    }
                    break;
                }
                if (Writes(i, table)) break;
            }
        }
        std::vector<uint32_t> distinct;
        for (uint32_t s : slots) if (std::find(distinct.begin(), distinct.end(), s) == distinct.end()) distinct.push_back(s);
        if (distinct.size() != 3 || !tail || *std::max_element(distinct.begin(), distinct.end()) >= accumulatorMethods.size())
            continue;
        bool cameraStore = false;
        for (const auto& i : image.Function(accumulatorMethods[distinct.front()]))
            cameraStore |= i.Op() == 0x89 && i.Base() == 1 && i.Disp() == static_cast<int32_t>(l.accumulatorCamera);
        if (cameraStore) renderers.push_back(entry);
    }
    p.renderAccumulator = Unique(renderers, "render accumulator camera dispatch");

    // The first-person weapon's camera: the camera the game's main object
    // passes to that dispatch, a member of the object (New Vegas through a
    // smart-pointer getter, Fallout 3 pushed straight from the member).
    std::vector<uint32_t> cameraMembers;
    for (uint32_t site : image.CallSites(static_cast<uint32_t>(p.renderAccumulator))) {
        for (uint32_t entry : image.Enclosing(site, 0x1000)) {
            const auto& code = image.Function(entry);
            const size_t at = IndexOf(code, site);
            const int32_t spill = ReceiverSpill(code);
            if (spill && at >= 4 && code[at-1].Op() == 0x50 && code[at-2].Call() && code[at-3].Op() == 0x81 &&
                code[at-3].decoded.modrm == 0xC1 && code[at-4].Load(1, 5, spill) &&
                FieldGetter(image, code[at-2].Target(), false) == 0 &&
                GlobalReceiver(image, entry, static_cast<uint32_t>(p.gameMain), 4))
                cameraMembers.push_back(code[at-3].decoded.imm.imm32);
            const ThisTrack self = TrackThis(code);
            for (size_t k = at; k-- > 0 && at - k <= 8;) {
                const auto& i = code[k];
                if (i.Call()) break;
                const bool push = (i.Op() >= 0x50 && i.Op() <= 0x57) || i.Op() == 0x6A || i.Op() == 0x68 ||
                    (i.Op() == 0xFF && i.decoded.modrm_reg == 6);
                if (!push) continue;
                if (i.Op() == 0xFF && i.decoded.modrm_mod != 3 && i.Disp() > 0 && self.Based(k, i) &&
                    GlobalReceiver(image, entry, static_cast<uint32_t>(p.gameMain), 4))
                    cameraMembers.push_back(static_cast<uint32_t>(i.Disp()));
                break;
            }
        }
    }
    l.mainWeaponCamera = Unique(cameraMembers, "main first-person render camera argument");
}

}  // namespace uht::gamebryo::discovery
