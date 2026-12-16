// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "idtech_crosshair.h"

#include <Windows.h>

#include <algorithm>
#include <array>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include <cameraunlock/logging/file_log.h>

#include "aim_hold.h"
#include "feature_log.h"
#include "idtech_gates.h"
#include "image_scan.h"
#include "idtech_modules.h"
#if defined(_WIN64)
#include "idtech_near_models_x64.h"
#endif
#include "idtech_types.h"
#include "idtech_world.h"
#include "live_objects.h"
#include "profile_shared.h"
#include <cameraunlock/memory/process_memory.h>

namespace uht::idtech::crosshair {
namespace {

namespace log = ::cameraunlock::logging;

const cameraunlock::memory::ProcessMemory g_mem;

void Stays(const std::string& why) { hold::Missing("crosshair", why); }

#if !defined(_WIN64)
// Finds sdUI in the game's modules for the profile's crosshair windows, by
// a thread of its own since the module that holds it (BRINK's gamex86.dll)
// loads after the backend, and hooks its layout there. Each module is read
// as many passes as the cvar search reads one. Once hooked, the module is
// watched: a hook in a module that is unloaded is gone with it.
DWORD WINAPI FindSdUi(LPVOID) {
    std::map<std::pair<HMODULE, std::wstring>, int> scans;
    std::map<std::wstring, std::string> why;
    bool reportedNone = false;
    std::string lastError;
    for (;;) {
        try {
            bool allRead = true;
            for (const auto& [listed, file] : GameModules()) {
                int& n = scans[{listed, file}];
                if (n >= kScansPerModule) continue;
                ++n;
                allRead = false;
                HMODULE module = nullptr;
                if (!GetModuleHandleExW(0, file.c_str(), &module)) continue;
                std::unique_ptr<std::remove_pointer_t<HMODULE>, decltype(&FreeLibrary)> pin(module, &FreeLibrary);
                if (module != listed) {
                    why[file] = "another module of its name is loaded";
                    continue;
                }
                std::optional<cameraunlock::memory::LoadedModule> loaded;
                try {
                    loaded.emplace(reinterpret_cast<std::uintptr_t>(module));
                } catch (const std::runtime_error& e) {
                    why[file] = std::string("it does not read as a module: ") + e.what();
                    continue;
                }
                const SdUiResult r = DiscoverSdUi(g_mem, loaded->Map());
                if (!r.found) {
                    why[file] = r.why;
                    continue;
                }
                const SdUi& ui = *r.found;
                const auto base = reinterpret_cast<std::uintptr_t>(module);
                try {
                    world::hud::InstallWindows(ui);
                } catch (const std::runtime_error& e) {
                    Stays(e.what());
                    return 0;
                }
                hold::Ready("crosshair");
                log::Line("hud: sdUIWindow in %s: ApplyLayout +0x%x, the rect's Set +0x%x; a window's name at +0x%x (its characters +0x%x), parent node +0x%x, a node's window +0x%x, rect +0x%x (value +0x%x), layout flag +0x%x mask 0x%x",
                          uht::profile::Narrow(file).c_str(), static_cast<unsigned>(ui.applyLayout - base), static_cast<unsigned>(ui.setVec4 - base), ui.nameAt,
                          ui.nameChars, ui.parentNode, ui.nodeWindow, ui.rectProperty, ui.rectValue, ui.dirtyAt, ui.dirtyMask);
                // The hook's own bytes, which a module loaded again in its place would not have.
                std::array<std::uint8_t, 5> patched{};
                if (!g_mem.Read(ui.applyLayout, patched.data(), patched.size()))
                    throw std::runtime_error("ApplyLayout's first bytes do not read after it was hooked");
                // Held loaded, the module would outlive the game's own unloading of it; it is only watched.
                pin.reset();
                for (;;) {
                    Sleep(kModuleRetryMs);
                    HMODULE now = nullptr;
                    std::array<std::uint8_t, 5> bytes{};
                    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                           reinterpret_cast<LPCWSTR>(ui.applyLayout), &now) &&
                        now == module && g_mem.Read(ui.applyLayout, bytes.data(), bytes.size()) && bytes == patched)
                        continue;
                    Stays(uht::profile::Narrow(file) + " was unloaded or loaded again, which took the crosshair hook with it, until the game is started again");
                    return 0;
                }
            }
            if (allRead && !reportedNone) {
                reportedNone = true;
                std::string reasons;
                for (const auto& [file, w] : why) reasons += (reasons.empty() ? "" : "; ") + uht::profile::Narrow(file) + ": " + w;
                Stays("no module loaded from the game's folder yet holds sdUI's windows (" + reasons + ")");
            }
            lastError.clear();
        } catch (const std::exception& e) {
            if (lastError != e.what()) log::Line("hud: finding sdUI failed, tried again in %lu ms: %s", kModuleRetryMs, e.what());
            lastError = e.what();
        }
        Sleep(kModuleRetryMs);
    }
}
#else
// The idUi canvas crosshair under the HUD screen widget the profile names
// ([reticle] canvas), found in the type tables and RTTI and set to be moved;
// what stopped it otherwise.
std::string InstallCanvasCrosshair(const Context& c) {
    const cameraunlock::memory::ModuleMap& map = c.map;
    const profile::Profile& p = c.p;
    const idt::TypeInfo* types = Types(map);
    if (!types) return "the game's type tables were not found (" + TypesWhy() + ")";
    const idt::ClassInfo* screen = types->Class(p.reticleCanvas);
    if (!screen || !types->DerivesFrom(p.reticleCanvas, "idUIWidget")) return "the type tables name no idUIWidget class " + p.reticleCanvas;
    // Read on the screen and on each crosshair, all idUIWidgets.
    const idt::Field* views = types->FindField("idUIWidget", "views");
    const idt::Field* shape = types->FindField("idUIWidgetViewShape", "shape");
    const idt::Field* canvasObject = types->FindField("idUIWidgetViewShape", "canvasObject");
    const idt::Field* rootShape = types->FindField("idUICanvasObject", "rootShape");
    if (!views || views->type.rfind("idList < idSharedPtr <", 0) != 0)
        return "the type tables give idUIWidget no idList of shared pointers named views";
    if (!shape || shape->size != 8 || !canvasObject || canvasObject->declarator != "*" || canvasObject->type != "idUICanvasObject" ||
        !rootShape || rootShape->size != 8)
        return "the type tables give no 8-byte idUIWidgetViewShape.shape, idUICanvasObject pointer idUIWidgetViewShape.canvasObject and 8-byte idUICanvasObject.rootShape";
    // The crosshairs are the screen's most numerous kind of weak pointer to a
    // widget: in DOOM: The Dark Ages, 13 idWeakPtr < idUIWidget_HUD_Reticle >
    // (shotgun_reticle, plasma_reticle and on) beside one idWeakPtr < idUIWidget >.
    std::map<std::string, std::vector<std::int32_t>> weak;
    const std::string kWeak = "idWeakPtr < ";
    for (const idt::Field& f : screen->fields) {
        if (f.size != 8 || f.type.rfind(kWeak, 0) != 0 || f.type.back() != '>') continue;
        std::string to = f.type.substr(kWeak.size(), f.type.size() - kWeak.size() - 1);
        while (!to.empty() && to.back() == ' ') to.pop_back();
        if (types->DerivesFrom(to, "idUIWidget")) weak[to].push_back(f.offset);
    }
    const std::vector<std::int32_t>* crosshairs = nullptr;
    bool tied = false;
    for (const auto& [to, at] : weak) {
        if (crosshairs && at.size() == crosshairs->size()) tied = true;
        if (!crosshairs || at.size() > crosshairs->size()) crosshairs = &at, tied = false;
    }
    if (!crosshairs || crosshairs->size() < 2 || tied)
        return "the type tables give " + p.reticleCanvas + " no one kind of weak pointer to a widget held at least twice, which would be its crosshairs";
    // The views' element and the crosshairs are idSharedPtr and idWeakPtr
    // records, each one idSharedPtrData* named data, and the block holds the
    // object in pointer (DOOMTheDarkAges.exe 1.12.62.0: data +0, pointer +8).
    std::string why;
    const std::optional<idt::ListLayout> list = idt::ListLayoutOf(*types, why);
    if (!list) return why;
    std::string element;
    for (std::size_t i = views->type.find('<') + 1, depth = 0; i < views->type.size(); ++i) {
        const char ch = views->type[i];
        if ((ch == ',' || ch == '>') && depth == 0) break;
        depth += ch == '<';
        depth -= ch == '>';
        element += ch;
    }
    while (!element.empty() && element.front() == ' ') element.erase(element.begin());
    while (!element.empty() && element.back() == ' ') element.pop_back();
    std::set<std::int32_t> dataAt;
    std::vector<std::string> pointers{element};
    for (const idt::Field& f : screen->fields)
        if (std::find(crosshairs->begin(), crosshairs->end(), f.offset) != crosshairs->end()) pointers.push_back(f.type);
    for (const std::string& cls : pointers) {
        const idt::ClassInfo* info = types->Class(cls);
        const idt::Field* data = info ? types->FindField(cls, "data") : nullptr;
        if (!data || data->type != "idSharedPtrData" || data->declarator != "*")
            return "the type tables give " + cls + " no idSharedPtrData pointer named data";
        dataAt.insert(data->offset);
    }
    if (dataAt.size() != 1) return "the type tables put the shared and weak pointers' data in " + std::to_string(dataAt.size()) + " places, not one";
    const idt::Field* object = types->FindField("idSharedPtrData", "pointer");
    if (!object || object->size != 8) return "the type tables give idSharedPtrData no 8-byte pointer";
    world::hud::CanvasParts parts;
    parts.listData = list->data;
    parts.listNum = list->num;
    parts.ptrData = *dataAt.begin();
    parts.ptrObject = object->offset;
    parts.viewsAt = views->offset;
    parts.shapeAt = shape->offset;
    parts.canvasObjectAt = canvasObject->offset;
    parts.rootShapeAt = rootShape->offset;
    parts.crosshairsAt = *crosshairs;
    // The pools have RTTI but are not in the type tables; their size is
    // measured from their array once found, and the sweep needs only a floor:
    // the last field their release clears.
    idt::Shape templatePool{"idUiShapePool", idt::VtableOf(g_mem, map, "idUiShapePool"), 0, {}};
    idt::Shape viewPool{"idUiShapePerViewDataPool", idt::VtableOf(g_mem, map, "idUiShapePerViewDataPool"), 0, {}};
    if (!templatePool.vtable || !viewPool.vtable) return "the game has no RTTI for idUiShapePool and idUiShapePerViewDataPool";
    const PoolRelease templateRelease = FindPoolRelease(g_mem, map, templatePool.vtable, templatePool.cls);
    if (!templateRelease.fn) return templateRelease.why;
    const PoolRelease viewRelease = FindPoolRelease(g_mem, map, viewPool.vtable, viewPool.cls);
    if (!viewRelease.fn) return viewRelease.why;
    templatePool.size = static_cast<std::size_t>(*templateRelease.cleared.rbegin()) + 8;
    viewPool.size = static_cast<std::size_t>(*viewRelease.cleared.rbegin()) + 8;
    idt::Shape screenShape = idt::ShapeOf(g_mem, map, *types, p.reticleCanvas);
    log::Line("hud: %s: views +0x%x, idUIWidgetViewShape shape +0x%x canvasObject +0x%x, idUICanvasObject rootShape +0x%x, %zu crosshairs from +0x%x; idList storage +0x%x count +0x%x, pointer data +0x%x, object +0x%x; idUiShapePool vtable +0x%llx release +0x%llx resize +0x%llx canvas id +0x%x, idUiShapePerViewDataPool vtable +0x%llx release +0x%llx resize +0x%llx canvas id +0x%x",
              p.reticleCanvas.c_str(), parts.viewsAt, parts.shapeAt, parts.canvasObjectAt, parts.rootShapeAt, parts.crosshairsAt.size(),
              parts.crosshairsAt.front(), parts.listData, parts.listNum, parts.ptrData, parts.ptrObject,
              static_cast<unsigned long long>(templatePool.vtable - map.base), static_cast<unsigned long long>(templateRelease.fn - map.base),
              static_cast<unsigned long long>(templateRelease.resize - map.base), templateRelease.canvasIdAt,
              static_cast<unsigned long long>(viewPool.vtable - map.base), static_cast<unsigned long long>(viewRelease.fn - map.base),
              static_cast<unsigned long long>(viewRelease.resize - map.base), viewRelease.canvasIdAt);
    world::hud::InstallCanvas(c.d, std::move(screenShape), std::move(templatePool), std::move(viewPool), templateRelease, viewRelease, parts,
                              p.reticle.distanceCm, c.cmPerUnit);
    return {};
}

// The logic UI crosshair the profile names ([reticle] element), found and
// hooked; what stopped it otherwise.
std::string InstallLogicCrosshair(const Context& c) {
    const cameraunlock::memory::ModuleMap& map = c.map;
    const profile::Profile& p = c.p;
    const idt::TypeInfo* types = Types(map);
    if (!types) return "the game's type tables were not found (" + TypesWhy() + ")";
    const idt::Field* element = types->FindField(p.reticleElementClass, p.reticleElementField);
    if (!element || element->declarator != "*")
        return "the type tables name no pointer " + p.reticleElementClass + "." + p.reticleElementField;
    const idt::Field* update = types->FindField(p.reticleElementClass, p.reticleElementUpdate);
    const idt::Field* sprite = types->FindField(element->type, "sprite");
    const idt::Field* visible = types->FindField(element->type, "visible");
    const idt::Field* layout = types->FindField(element->type, "layoutRectangle");
    if (!update) return "the type tables name no " + p.reticleElementClass + "." + p.reticleElementUpdate;
    if (!sprite || sprite->declarator != "*" || !visible || visible->type != "bool" || !layout || layout->type != "idVec4")
        return "the type tables name no " + element->type + " sprite pointer, visible bool and idVec4 layoutRectangle";
    LogicUiShape shape;
    shape.controller = p.reticleElementClass;
    shape.element = element->type;
    shape.elementAt = element->offset;
    shape.updateWrites = update->offset;
    shape.spriteAt = sprite->offset;
    shape.visibleAt = visible->offset;
    const LogicUiCrosshair found = FindLogicUiCrosshair(g_mem, map, shape);
    if (!found.draw) return found.why;
    world::hud::InstallLogicUi(c.d, shape, found, layout->offset, p.reticle.distanceCm, c.cmPerUnit);
    log::Line("hud: %s's update at +0x%llx (it writes %s +0x%x), %s's draw at +0x%llx, the sprite's position setter at +0x%llx; %s +0x%x, sprite +0x%x, visible +0x%x, layoutRectangle +0x%x",
              shape.controller.c_str(), static_cast<unsigned long long>(found.update - map.base), p.reticleElementUpdate.c_str(), shape.updateWrites,
              shape.element.c_str(), static_cast<unsigned long long>(found.draw - map.base),
              static_cast<unsigned long long>(found.setPosition - map.base), p.reticleElementField.c_str(), shape.elementAt, shape.spriteAt,
              shape.visibleAt, layout->offset);
    return {};
}

// The logic UI's world markers the profile names ([markers] element), found
// and hooked; what stopped it otherwise.
std::string InstallLogicMarkers(const cameraunlock::memory::ModuleMap& map, const std::string& markerElement) {
    const idt::TypeInfo* types = Types(map);
    if (!types) return "the game's type tables were not found (" + TypesWhy() + ")";
    // renderView_t has no record of its own in Indiana Jones; idViewComponent
    // holds one whole, which gives its size.
    const idt::Field* view = types->FindField("idViewComponent", "view");
    if (!view || view->type != "renderView_t" || !view->declarator.empty()) return "the type tables give no idViewComponent.view, a renderView_t, to size the copy by";
    const LogicUiMarkers found = FindLogicUiMarkers(g_mem, map, markerElement);
    if (!found.project) return found.why;
    world::hud::InstallLogicUiMarkers(found, view->size);
    log::Line("hud: %s's projection at +0x%llx, its view at +0x%x in the draw's context, renderView_t 0x%x bytes; the markers are carried once the view's layout is fitted",
              markerElement.c_str(), static_cast<unsigned long long>(found.project - map.base), found.viewAt, view->size);
    return {};
}

// The Flash HUD's world markers the profile names ([markers] hud), found and
// hooked; what stopped it otherwise.
std::string InstallHudMarkers(const Context& c) {
    const HudProjection found = FindHudProjection(g_mem, c.map, c.code, c.p.markerHud);
    if (!found.project) return found.why;
    world::hud::InstallHudProjection(found);
    log::Line("hud: %s's markers are projected at +0x%llx through the matrix at +0x%llx, and carried by the head pose", c.p.markerHud.c_str(),
              static_cast<unsigned long long>(found.project - c.map.base), static_cast<unsigned long long>(found.matrix - c.map.base));
    return {};
}

#endif

}  // namespace

bool Install(const Context& c) {
    const Discovery& d = c.d;
    [[maybe_unused]] const cameraunlock::memory::ModuleMap& map = c.map;
    const profile::Profile& p = c.p;
    bool drawsFromView = false;
    if (p.reticleInWorld && !c.poseOnRendererCopy) {
        // Seen on the aim only with the pose confined to the renderer's copy
        // and the models drawn at the world's FOV.
        Stays("the game places its crosshair in the world, and the pose could not be kept to the renderer's copy of the view with the models drawn at the world's FOV");
#if defined(_WIN64)
    } else if (!p.reticleCanvas.empty() && d.generation != Generation::Tech4) {
        if (const std::string why = InstallCanvasCrosshair(c); why.empty()) {
            drawsFromView = true;
            feature::On("crosshair");
        } else {
            Stays(why);
        }
    } else if (!p.reticleElementClass.empty() && d.generation != Generation::Tech4) {
        if (const std::string why = InstallLogicCrosshair(c); why.empty()) {
            drawsFromView = true;
            feature::On("crosshair");
        } else {
            Stays(why);
        }
    } else if (p.reticleInWorld) {
        const std::string why = near_models::Install(map, c.code, c.cmPerUnit, c.viewOrigin, gates::AimText());
        if (why.empty()) {
            log::Line("hud: the game places its crosshair in the world on its own clean eye and aim; only the renderer's copy of the view takes the pose, and under a lean the crosshair is moved onto the line to the aim's end");
            feature::On("crosshair");
        } else {
            Stays("the crosshair, placed in the world from the clean eye, is not moved onto the shot under a lean: " + why);
        }
    } else if (d.generation != Generation::Tech4 && !p.reticleSprites.empty()) {
        std::string why = d.renderSprite ? std::string{} : d.renderSpriteWhy;
        const idt::TypeInfo* types = why.empty() ? Types(map) : nullptr;
        if (why.empty() && !types) why = "the game's type tables were not found (" + TypesWhy() + ")";
        world::hud::SwfLayout layout;
        bool drawContext = false;
        if (why.empty()) layout = world::hud::SwfLayoutOf(*types, drawContext, why);
        if (why.empty() && drawContext) {
            const SwfDrawSize size = FindSwfDrawSize(g_mem, map, c.code, d.renderSprite);
            if (size.at < 0) why = "the type tables give idRenderModelGui no viewport, and " + size.why;
            layout.drawSize = size.at;
        }
        if (why.empty()) {
            world::hud::InstallSwf(d, p.reticleSprites, layout, p.reticle.distanceCm, c.cmPerUnit, gates::AimText());
            log::Line("hud: idSWF::RenderSprite at +0x%llx; a sprite's name at +0x%x, its render state 0x%x bytes with tx +0x%x ty +0x%x",
                      static_cast<unsigned long long>(d.renderSprite - map.base), layout.spriteName, layout.stateSize, layout.stateTx, layout.stateTy);
            if (layout.swfResource >= 0)
                log::Line("hud: the SWF's name through idSWF +0x%x then its resource +0x%x", layout.swfResource, layout.swfName);
            else
                log::Line("hud: the SWF's name at idSWF +0x%x", layout.swfName);
            if (drawContext)
                log::Line("hud: the draw context's width and height at +0x%x", layout.drawSize);
            else
                log::Line("hud: the gui's viewport +0x%x, useVirtualSize +0x%x mask 0x%x, virtual size +0x%x +0x%x, scale +0x%x", layout.guiViewport,
                          layout.guiUseVirtual.byte, layout.guiUseVirtual.mask, layout.guiVirtualWidth, layout.guiVirtualHeight, layout.guiScale);
            if (layout.flat) {
                const swf::FlatLayout& f = layout.flatLayout;
                log::Line("hud: the sprites' shapes are drawn from flat transforms: idSWF +0x%x, tree +0x%x, list +0x%x of 0x%x-byte entries with the global tx +0x%x ty +0x%x; display list +0x%x of 0x%x-byte entries, flatIndex +0x%x, spriteInstance +0x%x",
                          f.mainSprite, f.rootData, f.flatList, f.flatSize, f.flatTx, f.flatTy, f.displayList, f.entrySize, f.entryFlat, f.entrySprite);
            }
            drawsFromView = true;
            feature::On("crosshair");
        } else {
            Stays(why);
        }
#endif
    } else if (!p.reticleElementClass.empty()) {
        throw std::runtime_error("the profile's [reticle] element is a logic UI crosshair, which the id Tech backend moves only in a 64-bit id Tech 7 game");
    } else if (!p.reticleCanvas.empty()) {
        throw std::runtime_error("the profile's [reticle] canvas is an idUi canvas crosshair, which the id Tech backend moves only in a 64-bit game of id Tech 5 or later");
    } else if (d.generation != Generation::Tech4) {
        log::Line("hud: the crosshair stays at the centre in id Tech 5 and later");
        feature::Off("crosshair", "the id Tech backend moves no crosshair in id Tech 5 and later");
    } else if (!p.reticleWindows.empty()) {
#if defined(_WIN64)
        throw std::runtime_error("the profile's [reticle] windows are sdUI windows, which the id Tech backend moves only in a 32-bit game");
#else
        world::hud::AimWindows(d, p.reticleWindows, p.reticle.distanceCm, c.cmPerUnit);
        drawsFromView = true;
        log::Line("hud: the crosshair windows are looked for in sdUI as the game's modules load");
        hold::Require("crosshair");
        if (HANDLE t = CreateThread(nullptr, 0, FindSdUi, nullptr, 0, nullptr)) CloseHandle(t);
        else throw std::runtime_error("could not start the thread that finds sdUI: " + std::to_string(GetLastError()));
#endif
    } else if (p.reticleSprites.empty() && p.reticleGuis.empty()) {
        log::Line("hud: the crosshair stays where the game puts it: the profile names no [reticle] sprites, guis or windows");
        feature::Off("crosshair", "no profile names the crosshair sprites, GUIs or windows");
    } else if (std::any_of(p.reticleSprites.begin(), p.reticleSprites.end(), [](const std::string& s) { return s.find(':') != std::string::npos; })) {
        throw std::runtime_error("the profile's [reticle] sprites name a sprite's SWF file, which the id Tech backend tells apart only in a 64-bit game");
    } else if (!p.reticleSprites.empty() && !d.renderSprite) {
        Stays(d.renderSpriteWhy);
    } else if (!p.reticleGuis.empty() && !d.guiRedraw) {
        Stays(d.guiWhy);
    } else {
        if (!p.reticleSprites.empty()) world::hud::Install(d, p.reticleSprites, p.reticle.distanceCm, c.cmPerUnit);
        if (!p.reticleGuis.empty()) world::hud::InstallGuis(d, p.reticleGuis, p.reticle.distanceCm, c.cmPerUnit);
        drawsFromView = true;
        feature::On("crosshair");
    }
    if (!p.markerElement.empty()) {
#if defined(_WIN64)
        if (d.generation == Generation::Tech4)
            throw std::runtime_error("the profile's [markers] element is a logic UI marker, which only id Tech 7 has");
        if (const std::string why = InstallLogicMarkers(map, p.markerElement); why.empty()) drawsFromView = true;
        else log::Line("hud: the world markers stay where the game draws them: %s", why.c_str());
#else
        throw std::runtime_error("the profile's [markers] element is a logic UI marker, which the id Tech backend moves only in a 64-bit game");
#endif
    }
    if (!p.markerHud.empty()) {
#if defined(_WIN64)
        if (const std::string why = InstallHudMarkers(c); why.empty()) drawsFromView = true;
        else log::Line("hud: the world markers stay where the game draws them: %s", why.c_str());
#else
        throw std::runtime_error("the profile's [markers] hud is a Flash HUD class, whose markers the id Tech backend moves only in a 64-bit game");
#endif
    }
    return drawsFromView;
}

}  // namespace uht::idtech::crosshair
