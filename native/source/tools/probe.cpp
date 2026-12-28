// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// Runs discovery against a game's DLLs on disk, mapped as image resources so
// none of their code runs: `uht_source_probe <client.dll> [engine.dll]`.

#include <Windows.h>

#include <cstdio>
#include <cstring>
#include <exception>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "connection.h"
#include "discovery.h"
#include "eyes_discovery.h"
#include "image.h"
#include "missing_texture.h"

namespace {

// An image resource handle carries flags in its low bits.
std::uintptr_t Map(const wchar_t* path) {
    const HMODULE mapped = LoadLibraryExW(path, nullptr, LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    if (!mapped) {
        std::fprintf(stderr, "cannot map %ls: error %lu\n", path, GetLastError());
        std::exit(2);
    }
    return reinterpret_cast<std::uintptr_t>(mapped) & ~static_cast<std::uintptr_t>(3);
}

std::string Hex(std::uint32_t v) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%x", v);
    return buf;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc < 2 || argc > 5) {
        std::fprintf(stderr, "usage: uht_source_probe <client.dll> [engine.dll [vguimatsurface.dll [materialsystem.dll]]]\n");
        return 2;
    }
    try {
        const uht::source::Image client(Map(argv[1]), false);
        const uht::source::RenderBoundary b = uht::source::FindRenderBoundary(client);
        for (const std::string& line : uht::source::Describe(b, client)) std::printf("%s\n", line.c_str());
        std::string why;
        const auto painted = [&](const uht::source::PaintedCrosshair& p) {
            std::printf("GetScreenSize at RVA 0x%x, armed in", static_cast<unsigned>(p.getScreenSize - client.Base()));
            for (const auto& paint : p.paints) std::printf(" %s 0x%x", paint.what.c_str(), static_cast<unsigned>(paint.method - client.Base()));
            std::printf("\n");
            if (!p.missed.empty()) std::printf("%s\n", p.missed.c_str());
        };
        if (const uht::source::Va c = uht::source::FindCrosshair(client, why)) {
            std::printf("CHudCrosshair::GetDrawPosition at RVA 0x%x\n", static_cast<unsigned>(c - client.Base()));
            if (const auto q = uht::source::FindQuickInfo(client, c, why); !q.paints.empty())
                painted(q);
            else
                std::printf("quick info stays centred: %s\n", why.c_str());
        } else if (const auto p = uht::source::FindPaintedCrosshair(client, why); !p.paints.empty()) {
            painted(p);
        } else {
            std::string noWeapon, noTargeted;
#ifndef _WIN64
            const uht::source::TargetedCrosshair t = uht::source::FindTargetedCrosshair(client, noTargeted);
#else
            const uht::source::TargetedCrosshair t;
            noTargeted = "CTargeted's crosshair is looked for in the x86 build alone";
#endif
            if (const uht::source::Va w = uht::source::FindWeaponCrosshairPaint(client, noWeapon))
                std::printf("CHudCrosshair::Paint at RVA 0x%x has the weapon draw the crosshair on the surface\n", static_cast<unsigned>(w - client.Base()));
            else if (t.paint)
                std::printf("CTargeted::Paint at RVA 0x%x centres the crosshair on the getters at RVA 0x%x and 0x%x\n",
                            static_cast<unsigned>(t.paint - client.Base()), static_cast<unsigned>(t.sizeGetters[0] - client.Base()),
                            static_cast<unsigned>(t.sizeGetters[1] - client.Base()));
            else
                std::printf("no crosshair to move: %s; %s; %s\n", why.c_str(), noWeapon.c_str(), noTargeted.c_str());
        }
        if (const auto l = uht::source::FindFlashlight(client, why); !l.updateLights.empty()) {
            for (uht::source::Va at : l.updateLights)
                std::printf("CFlashlightEffect::UpdateLight%s at RVA 0x%x%s\n", l.byEntity ? "(entIndex, ...)" : "", static_cast<unsigned>(at - client.Base()),
                            l.ownerField ? (", six arguments, the owner's entity index at +0x" + Hex(l.ownerField)).c_str() : "");
            std::string noShadow;
            const uht::source::FlashlightShadow s = uht::source::FindFlashlightShadow(client, l.updateLights, noShadow);
            if (s.holder)
                std::printf("shadow manager through the global at RVA 0x%x: CreateFlashlight vtable +0x%x, UpdateFlashlightState +0x%x\n",
                            static_cast<unsigned>(s.holder - client.Base()), s.create, s.update);
            else
                std::printf("no shadow manager calls: %s\n", noShadow.c_str());
        } else {
            std::string noDeferred;
            if (const uht::source::Va d = uht::source::FindDeferredFlashlight(client, noDeferred))
                std::printf("deferred flashlight UpdateFlashlight at RVA 0x%x\n", static_cast<unsigned>(d - client.Base()));
            else
                std::printf("no flashlight to follow: %s; %s\n", why.c_str(), noDeferred.c_str());
        }
        {
            std::string noHeld;
            if (const uht::source::Va h = uht::source::FindHeldFlashlight(client, noHeld))
                std::printf("held flashlight update (position, orientation) at RVA 0x%x\n", static_cast<unsigned>(h - client.Base()));
            else
                std::printf("no held flashlight: %s\n", noHeld.c_str());
        }
        if (const uht::source::Va z = uht::source::FindPlayerControlledZombies(client, why))
            std::printf("CTerrorGameRules::HasPlayerControlledZombies at RVA 0x%x\n", static_cast<unsigned>(z - client.Base()));
        else
            std::printf("no player-controlled zombies rule: %s\n", why.c_str());
        if (const uht::source::ViewModelCarry c = uht::source::FindViewModelCarry(client, why); c.calcViewModelView) {
            const auto rva = [&client](uht::source::Va va) { return static_cast<unsigned>(va - client.Base()); };
            std::printf("C_BaseViewModel::CalcViewModelView at RVA 0x%x (slot %d): SetLocalOrigin 0x%x (+0x%x), SetLocalAngles 0x%x (+0x%x)\n",
                        rva(c.calcViewModelView), c.calcSlot, rva(c.setLocalOrigin), c.originField, rva(c.setLocalAngles), c.anglesField);
        } else {
            std::printf("view model not carried: %s\n", why.c_str());
        }
        // The interfaces the backend takes from CreateInterface, found on disk by their classes' RTTI.
        const auto onlyVtable = [](const uht::source::Image& image, const char* type) {
            const std::vector<uht::source::Va> tables = image.Vtables(type);
            if (tables.size() != 1) throw std::runtime_error(std::string("no single ") + type + " vtable");
            return tables[0];
        };
        const std::vector<uht::source::Va> clientMethods = client.Methods(onlyVtable(client, ".?AVCHLClient@@"), 16);
        const int allClasses = uht::source::FindGetAllClasses(client, clientMethods);
        if (allClasses < 0) throw std::runtime_error("CHLClient has no single method shaped like GetAllClasses()");
        std::printf("IBaseClientDLL::GetAllClasses at slot %d (RVA 0x%x)\n", allClasses,
                    static_cast<unsigned>(clientMethods[static_cast<std::size_t>(allClasses)] - client.Base()));
        const uht::source::GetClientClassMethod getClientClass = uht::source::FindGetClientClass(client);
        if (getClientClass.slot < 0) throw std::runtime_error("C_BaseEntity has no single vtable slot shaped like GetClientClass()");
        std::printf("IClientNetworkable::GetClientClass at slot %d (C_BaseEntity's returns RVA 0x%x)\n", getClientClass.slot,
                    static_cast<unsigned>(getClientClass.clientClass - client.Base()));
        // CreateInterface hands out the IClientEntityList subobject, which is
        // not at offset 0 where CBaseEntityList comes first (Garry's Mod).
        std::vector<std::pair<uht::source::Image::Vtable, uht::source::EntityListMethods>> lists;
        std::string whyNot;
        for (const uht::source::Image::Vtable& v : client.AllVtables(".?AVCClientEntityList@@")) {
            std::string whyThis;
            const uht::source::EntityListMethods l = uht::source::FindEntityListMethods(client, client.Methods(v.table, 9), whyThis);
            if (l.entity >= 0) lists.push_back({v, l});
            else whyNot += " [+" + uht::source::Hex(v.offset) + ": " + whyThis + "]";
        }
        if (lists.size() != 1)
            throw std::runtime_error(std::to_string(lists.size()) + " CClientEntityList vtables have the entity list lookups, not one" + whyNot);
        const uht::source::EntityListMethods& l = lists[0].second;
        std::printf("IClientEntityList (the subobject at +0x%x): GetClientNetworkable slot %d, NetworkableFromHandle %d, "
                    "UnknownFromHandle %d, GetClientEntity %d, EntityFromHandle %d (pinned before: 0, 1, 2, 3, 4)\n",
                    lists[0].first.offset, l.networkable, l.networkableFromHandle, l.unknownFromHandle, l.entity, l.entityFromHandle);
        if (argc >= 3) {
            // The game hands out its CEngineClient through CreateInterface; on
            // disk its RTTI finds the same vtable.
            const uht::source::Image engine(Map(argv[2]), false);
            const std::vector<uht::source::Va> tables = engine.Vtables(".?AVCEngineClient@@");
            if (tables.size() != 1) throw std::runtime_error("engine.dll has no single CEngineClient vtable");
            // Named as the backend names it: by the newest version the engine hands out.
            const auto has = [&](const char* name) { return !engine.FindAll(name, std::strlen(name) + 1).empty(); };
            const bool only2004 =
                has(uht::source::kEngineClient2004) && !has("VEngineClient013") && !has("VEngineClient014") && !has("VEngineClient015");
            const std::vector<uht::source::Va> engineMethods = engine.Methods(tables[0], uht::source::kEngineClientSlots);
            const uht::source::EngineClientMethods m =
                uht::source::FindEngineClientMethods(engine, engineMethods, only2004 ? uht::source::kEngineClient2004 : "CEngineClient");
            const auto rva = [&](uht::source::Va va) { return static_cast<unsigned>(va - engine.Base()); };
            std::printf("IVEngineClient::IsInGame at slot %d (RVA 0x%x), GetMaxClients RVA 0x%x, GetLocalPlayer RVA 0x%x\n", m.inGameSlot,
                        rva(m.isInGame), rva(m.getMaxClients), rva(m.getLocalPlayer));
            if (!only2004 && m.inGameSlot >= 5 && engineMethods.size() > 12)
                std::printf("  pinned before: GetMaxClients slot %d RVA 0x%x, GetLocalPlayer slot 12 RVA 0x%x\n", m.inGameSlot - 5,
                            rva(engineMethods[static_cast<std::size_t>(m.inGameSlot - 5)]), rva(engineMethods[12]));
            const std::vector<uht::source::Va> traceMethods =
                engine.Methods(onlyVtable(engine, ".?AVCEngineTraceClient@@"), uht::source::kEngineTraceSlots);
            const uht::source::TraceRayMethod t = uht::source::FindTraceRay(engine, traceMethods, "CEngineTraceClient");
            const std::optional<uht::source::TraceLayout> layout = uht::source::FindTraceLayout(engine, t.traceRay, traceMethods, why);
            if (!layout) throw std::runtime_error("no trace_t layout: " + why);
            std::printf("IEngineTrace::TraceRay at RVA 0x%x, Ray_t flags at +0x%x, trace_t fraction at +0x%x and startsolid at +0x%x "
                        "(pinned before: +0x2c and +0x37)\n",
                        rva(t.traceRay), t.rayFlags, layout->fraction, layout->startSolid);
            const uht::source::StaticPropTest sp = uht::source::FindStaticPropTest(engine, why);
            if (sp.refHandleSlot < 0) throw std::runtime_error("no static prop test: " + why);
            std::printf("CStaticPropMgr::IsStaticProp: GetRefEHandle slot %d, (handle & 0x%x) == 0x%x "
                        "(pinned before: slot 2, handle & 0x40000000 nonzero)\n",
                        sp.refHandleSlot, sp.mask, sp.value);
            const uht::source::SplitScreenMethods ss = uht::source::FindSplitScreen(engine, engine.Methods(tables[0]), why);
            if (ss.vtable)
                std::printf("CSplitScreen vtable RVA 0x%x through the global at RVA 0x%x: GetActiveSplitScreenPlayerSlot RVA 0x%x, "
                            "IsValidSplitScreenSlot RVA 0x%x, GetSplitScreenPlayerEntity RVA 0x%x\n",
                            static_cast<unsigned>(ss.vtable - engine.Base()), static_cast<unsigned>(ss.holder - engine.Base()), static_cast<unsigned>(ss.getActive - engine.Base()), static_cast<unsigned>(ss.isValid - engine.Base()),
                            static_cast<unsigned>(ss.playerEntity - engine.Base()));
            else
                std::printf("no split screen: %s\n", why.c_str());
            const uht::source::RendererPush push =
                uht::source::FindPush3DView(engine, engine.Methods(onlyVtable(engine, ".?AVCVRenderView@@"), 80), why);
            if (push.holder) {
                std::printf("IVRenderView::Push3DView (%d arguments) calls the renderer at RVA 0x%x through vtable +0x%x\n", push.arguments,
                            static_cast<unsigned>(push.holder - engine.Base()), push.offset);
                // The renderer the global holds once the engine runs is a CRender.
                const std::vector<uht::source::Va> renderer = engine.Methods(onlyVtable(engine, ".?AVCRender@@"), 256);
                if (push.offset / sizeof(uht::source::Va) >= renderer.size()) throw std::runtime_error("CRender has no such slot");
                const uht::source::Va target = renderer[push.offset / sizeof(uht::source::Va)];
                std::printf("CRender::Push3DView at RVA 0x%x takes %d arguments, the view argument %d\n",
                            static_cast<unsigned>(target - engine.Base()), uht::source::MethodArguments(engine, target, 0x4000),
                            uht::source::FindPushedView(engine, target) + 1);
                const uht::source::WorldLists w = uht::source::FindWorldLists(engine, renderer, push.offset / sizeof(uht::source::Va), uht::source::MethodArguments(engine, target, 0x4000), why);
                if (w.build)
                    std::printf("world lists: built at RVA 0x%x, the view on top answered at 0x%x (0x%x bytes each), PopView at 0x%x (%d arguments)\n", rva(w.build),
                                rva(w.current), w.viewSize, rva(w.pop), w.popArguments);
                else
                    std::printf("no world lists: %s\n", why.c_str());
            }
            else
                std::printf("no Push3DView: %s\n", why.c_str());
            if (const uht::source::Va blur = uht::source::FindMotionBlur(client, why))
                std::printf("motion blur at client RVA 0x%x\n", static_cast<unsigned>(blur - client.Base()));
            else
                std::printf("no motion blur: %s\n", why.c_str());
            std::string noEdges;
            if (const uht::source::EdgeBlur edges = uht::source::FindEdgeBlur(client, noEdges); edges.bind)
                std::printf("blurred edges set at client RVA 0x%x, the switch at +0x%x in slot %d, the strength at +0x%x in slot %d, the middle's at RVA 0x%x\n", static_cast<unsigned>(edges.bind - client.Base()), edges.enable,
                            edges.set, edges.edge, edges.setFloat, static_cast<unsigned>(edges.middle - client.Base()));
            else
                std::printf("no blurred edges%s%s\n", noEdges.empty() ? "" : ": ", noEdges.c_str());
            if (const uht::source::ConnectionFields c = uht::source::FindConnection(engine, engineMethods, m.isInGame, why); c.channelVtable)
                std::printf("connection: signed on at 0x%x, the channel at 0x%x%s, its address at +0x%x\n",
                            c.holder ? static_cast<unsigned>(c.signon) : rva(c.signon), c.holder ? static_cast<unsigned>(c.channel) : rva(c.channel),
                            c.holder ? " of the client's state" : "", c.address);
            else
                std::printf("no connection: %s\n", why.c_str());
            if (const auto f = uht::source::FindEyeFields(engine, why))
                std::printf("CViewSetup off-centre edges: top +0x%x, bottom +0x%x, left +0x%x, right +0x%x, the flag 0x%x of the byte at +0x%x; "
                            "aspect +0x%x, fov +0x%x, zNear +0x%x\n",
                            f->top, f->bottom, f->left, f->right, f->flagMask, f->flag, f->aspect, f->fov, f->zNear);
            else
                std::printf("no off-centre view: %s\n", why.c_str());
            if (const int paint = uht::source::FindVguiPaint(engine, engine.Methods(onlyVtable(engine, ".?AVCVRenderView@@"), 80), 0, why); paint >= 0)
                std::printf("the engine's vgui paints in slot %d\n", paint);
            else
                std::printf("no vgui paint: %s\n", why.c_str());
        }
        if (argc == 5) {
            const uht::source::Image materials(Map(argv[4]), false);
            const uht::source::ContextGetter getter =
                uht::source::FindGetRenderContext(materials, materials.Methods(onlyVtable(materials, ".?AVCMaterialSystem@@"), 256), why);
            if (getter.slot >= 0) std::printf("IMaterialSystem::GetRenderContext at slot %d%s\n", getter.slot, getter.counted ? ", counted" : "");
            else std::printf("no render context: %s\n", why.c_str());
            const uht::source::Image engine(Map(argv[2]), false);
            const auto parts = uht::source::FindModelMaterials(engine, materials, why);
            if (parts) std::printf("a weapon's materials: handed out with the vtable at 0x%x, a value's kind at +0x%x\n", static_cast<unsigned>(parts->material - materials.Base()), parts->typeAt);
            else std::printf("a weapon's materials are not asked: %s\n", why.c_str());
            const uht::source::CallQueue q = uht::source::FindCallQueue(materials, why);
            if (q.slot >= 0)
                std::printf("IMatRenderContext::GetCallQueue at slot %d, a functor goes in through %s 0x%x\n", q.slot, q.queueVtable ? "the vtable at" : "the function at",
                            static_cast<unsigned>((q.queueVtable ? q.queueVtable : q.enqueue) - materials.Base()));
            else
                std::printf("no call queue: %s\n", why.c_str());
        }
        if (argc >= 4) {
            const uht::source::Image surface(Map(argv[3]), false);
            const std::vector<uht::source::Va> methods = surface.Methods(onlyVtable(surface, ".?AVCMatSystemSurface@@"), 256);
            const uht::source::SurfaceDraws d = uht::source::FindSurfaceDraws(surface, methods, why);
            if (d.filledRect < 0)
                std::printf("no surface draws to move: %s\n", why.c_str());
            else
                std::printf("ISurface DrawFilledRect %d, DrawOutlinedRect %d, DrawLine %d, DrawPolyLine %d, DrawOutlinedCircle %d\n",
                            d.filledRect, d.outlinedRect, d.line, d.polyLine, d.outlinedCircle);
            const int flush = uht::source::FindTextFlush(surface, methods, why);
            if (flush < 0) std::printf("no ISurface::DrawFlushText: %s\n", why.c_str());
            else std::printf("ISurface::DrawFlushText at slot %d\n", flush);
            const int slot = uht::source::FindCursorVisible(surface, methods);
            if (slot < 0) throw std::runtime_error("CMatSystemSurface has no single method shaped like IsCursorVisible()");
            std::printf("ISurface::IsCursorVisible at slot %d (RVA 0x%x)\n", slot, static_cast<unsigned>(methods[static_cast<std::size_t>(slot)] - surface.Base()));
        }
    } catch (const std::exception& e) {
        std::printf("discovery failed: %s\n", e.what());
        return 1;
    }
    return 0;
}
