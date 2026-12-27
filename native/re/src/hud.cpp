// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "hud.h"

#include <Windows.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>
#include <cameraunlock/unreal/ue_math.h>

#include "aim_marker.h"
#include "re_frame.h"

namespace uht::re {
#ifdef UHT_DEV_INPUT
namespace {
bool lensMapOff = false;
bool lensProbe = false;
bool reticleProbe = false;
}
namespace dev {
bool LensMapOff() { return lensMapOff; }
void SetLensMapOff(bool off) { lensMapOff = off; }
void ProbeLens() { lensProbe = true; }
}  // namespace dev
#endif

namespace {

namespace log = cameraunlock::logging;
namespace cu = ::cameraunlock::unreal;

using rt::Wide;

// A panel found further than this from where it was last put was put there by the game.
constexpr float kPanelMovedPixels = 0.5f;
// How far up a GUI node's parents are followed.
constexpr int kMostNodeParents = 64;

// Where a direction the clean view sees at `slope` (x right, y up, over the
// depth) lands in the view drawn along `drawn`.
std::optional<view::marker::Slope> CleanInDrawn(const Rot& clean, const Rot& drawn, double x, double y) {
    const cu::FVector world = cu::QuatRotateVec(cu::QuatFromEulerDeg(clean.pitch, clean.yaw, clean.roll), {1, x, y});
    const cu::FVector local = cu::QuatRotateVec(cu::QuatInv(cu::QuatFromEulerDeg(drawn.pitch, drawn.yaw, drawn.roll)), world);
    if (!(local.X > 0.1)) return std::nullopt;
    return view::marker::Slope{local.Y / local.X, local.Z / local.X};
}

}  // namespace

Hud::Hud(const std::optional<profile::Reticle>& reticle, const std::optional<profile::Markers>& markers, rt::Scene& scene)
    : scene_(&scene) {
    const rt::Tdb& tdb = rt::Tdb::Get();
    guiType_ = tdb.FindType("via.gui.GUI");
    playObjectType_ = tdb.FindType("via.gui.PlayObject");
    viewType_ = tdb.FindType("via.gui.View");
    if (!guiType_ || !playObjectType_ || !viewType_)
        throw std::runtime_error("hud: the type database has no via.gui.GUI, via.gui.PlayObject or via.gui.View");
    findObjects_ = reinterpret_cast<Find1>(rt::MethodCodeTaking("hud", "via.gui.GUI", "findObjects", "System.Type"));
    getView_ = reinterpret_cast<Getter>(rt::MethodCode("via.gui.GUI", "get_View", 0));
    objectName_ = reinterpret_cast<Getter>(rt::MethodCode("via.GameObject", "get_Name", 0, "System.String"));
    screenSize_ = reinterpret_cast<SizeGetter>(rt::MethodCode("via.gui.View", "get_ScreenSize", 0, "via.Size"));
    setPosition_ = reinterpret_cast<Vec3Setter>(rt::MethodCode("via.gui.TransformObject", "set_Position", 1));
    setRotation_ = reinterpret_cast<Vec3Setter>(rt::MethodCode("via.gui.TransformObject", "set_Rotation", 1));
    getPosition_ = reinterpret_cast<SizeGetter>(rt::MethodCode("via.gui.TransformObject", "get_Position", 0, "via.vec3"));
    const rt::Type* transformObject = tdb.FindType("via.gui.TransformObject");
    if (!transformObject) throw std::runtime_error("hud: the type database has no via.gui.TransformObject");
    transformObjectType_ = transformObject;
    for (const char* setter : {"set_Position", "set_Rotation"}) {
        const rt::Type* value = tdb.FindMethod(*transformObject, setter, 1).firstParam;
        if (!value) throw std::runtime_error(std::string("hud: via.gui.TransformObject.") + setter + "'s parameter has no type");
        tdb.RequireFloats(*value, {"x", "y", "z"}, sizeof(float) * 4);
    }
    visible_ = reinterpret_cast<BoolGetter>(rt::MethodCode("via.gui.PlayObject", "get_Visible", 0, "System.Boolean"));
    parent_ = reinterpret_cast<Getter>(rt::MethodCode("via.gui.PlayObject", "get_Parent", 0));
    draws_ = reinterpret_cast<BoolGetter>(rt::MethodCode("via.GameObject", "get_Draw", 0, "System.Boolean"));
    nodeName_ = reinterpret_cast<Getter>(rt::MethodCode("via.gui.PlayObject", "get_Name", 0, "System.String"));
    const rt::Type* size = tdb.FindType("via.Size");
    if (!size) throw std::runtime_error("hud: the type database has no via.Size");
    const rt::Field w = tdb.FindField(*size, "w"), h = tdb.FindField(*size, "h");
    if (w.offset < 0 || h.offset < 0 || w.typeName != "System.Single" || h.typeName != "System.Single")
        throw std::runtime_error("hud: via.Size has no System.Single w and h");
    sizeW_ = w.offset, sizeH_ = h.offset;
    if (reticle && reticle->lensDistortion) {
        // Each part is looked for inside the try: a game whose engine lacks
        // one, or holds it in a shape the lookups refuse (an overload they
        // cannot tell apart), keeps its reticle on the projection, and its
        // head pose is not held for want of a crosshair.
        std::string fault;
        try {
            const auto method = [&tdb](const rt::Type* type, const char* name, int params, const char* returns, bool isStatic = false) -> void* {
                if (!type) return nullptr;
                const rt::Method m = tdb.FindMethod(*type, name, params);
                if (!m.fn || m.isStatic != isStatic || !m.returnType || tdb.FullName(*m.returnType) != returns) return nullptr;
                return m.fn;
            };
            postType_ = tdb.FindType("via.render.LDRPostProcess");
            lensType_ = tdb.FindType("via.render.LDRLensDistortion");
            configType_ = tdb.FindType("via.render.RenderConfig");
            const rt::Type* gameObject = tdb.FindType("via.GameObject");
            getLens_ = reinterpret_cast<Getter>(method(postType_, "get_LensDistortion", 0, "via.render.LDRLensDistortion"));
            lensEffective_ = reinterpret_cast<BoolGetter>(method(lensType_, "get_Effective", 0, "System.Boolean"));
            lensProjected_ = reinterpret_cast<LensMap>(method(lensType_, "calcProjectedCoord", 1, "via.vec2"));
            cameraAspect_ = reinterpret_cast<FloatGetter>(method(tdb.FindType("via.Camera"), "get_AspectRatio", 0, "System.Single"));
            renderConfig_ = reinterpret_cast<StaticGetter>(method(tdb.FindType("via.render.Renderer"), "get_RenderConfig", 0, "via.render.RenderConfig", true));
            lensSetting_ = reinterpret_cast<IntGetter>(method(configType_, "getLensDistortionSetting", 0, "via.render.RenderConfig.LensDistortionSetting"));
            const rt::Method find = gameObject ? tdb.FindMethodTaking(*gameObject, "getComponent", "System.Type") : rt::Method{};
            getComponent_ = reinterpret_cast<Find1>(find.isStatic ? nullptr : find.fn);
            // The engine's own layouts are the boundary here too.
            const rt::Type* vec2 = tdb.FindType("via.vec2");
            if (!vec2) throw std::runtime_error("the type database has no via.vec2");
            tdb.RequireFloats(*vec2, {"x", "y"}, sizeof(float) * 4);
            const rt::Type* setting = tdb.FindType("via.render.RenderConfig.LensDistortionSetting");
            if (!setting) throw std::runtime_error("the type database has no via.render.RenderConfig.LensDistortionSetting");
            if (tdb.ValueSize(*setting) != sizeof(int)) throw std::runtime_error("via.render.RenderConfig.LensDistortionSetting is not 4 bytes");
            lensOff_ = static_cast<int>(tdb.EnumConstant(*setting, "OFF"));
        } catch (const std::exception& e) {
            fault = e.what();
        }
        const std::pair<bool, const char*> parts[] = {
            {fault.empty(), fault.c_str()},
            {getLens_, "via.render.LDRPostProcess.get_LensDistortion"},
            {lensEffective_, "via.render.LDRLensDistortion.get_Effective"},
            {lensProjected_, "via.render.LDRLensDistortion.calcProjectedCoord answering a via.vec2"},
            {cameraAspect_, "via.Camera.get_AspectRatio"},
            {renderConfig_, "the static via.render.Renderer.get_RenderConfig"},
            {lensSetting_, "via.render.RenderConfig.getLensDistortionSetting"},
            {getComponent_, "via.GameObject.getComponent(System.Type)"},
        };
        for (const auto& [found, name] : parts) {
            if (found) continue;
            log::Line("hud: [reticle] lens_distortion, but %s%s, so the reticle is placed by the projection alone", fault.empty() ? "the engine has no " : "", name);
            lensProjected_ = nullptr;
            break;
        }
    }
    if (tdb.ValueSize(*size) > sizeof(float) * 4)
        throw std::runtime_error("hud: via.Size takes " + std::to_string(tdb.ValueSize(*size)) + " bytes, more than the 16 read back");
    if (reticle && !reticle->panels.empty()) {
        for (const std::string& panel : reticle->panels) {
            const std::size_t dot = panel.rfind('.');
            const std::string typeName = panel.substr(0, dot), fieldName = panel.substr(dot + 1);
            const rt::Type* owner = &rt::TypeNamed("hud", typeName);
            const rt::Field field = tdb.FindField(*owner, fieldName);
            const rt::Type* held = field.offset < 0 ? nullptr : tdb.FindType(field.typeName);
            if (!tdb.Derives(held, *transformObject)) throw std::runtime_error("hud: " + tdb.FullName(*owner) + " has no via.gui panel field " + fieldName);
            Group g{tdb.FullName(*owner) + "." + fieldName, "", false, owner, field.offset, held, true};
            log::Line("hud: %s, a reticle panel, moves by how far the clean aim lands from the centre", g.gui.c_str());
            reticles_.push_back(std::move(g));
        }
    } else if (reticle) {
        Group g{reticle->gui, reticle->node, false};
        g.held = guiType_;
        if (!reticle->component.empty()) {
            const rt::Type* owner = tdb.FindTypeByShortName(reticle->component);
            if (!owner) throw std::runtime_error("hud: the type database has no type named " + reticle->component);
            const rt::Field field = tdb.FindField(*owner, reticle->guiField);
            if (field.offset < 0 || field.typeName != "via.gui.GUI")
                throw std::runtime_error("hud: " + tdb.FullName(*owner) + " has no via.gui.GUI field " + reticle->guiField);
            g.owner = owner;
            g.guiField = field.offset;
            g.gui = "the GUI in " + tdb.FullName(*owner) + "." + reticle->guiField;
        }
        reticles_.push_back(std::move(g));
    }
    if (reticle)
        for (const std::string& gui : reticle->beside) {
            Group g{gui, "", false};
            g.held = guiType_;
            g.beside = true;
            reticles_.push_back(std::move(g));
        }
    if (markers && !markers->gui.empty()) markers_ = Group{markers->gui, markers->node, true};
    const auto node = [](const Group& g) { return g.nodeName.empty() ? std::string("view") : "node " + g.nodeName; };
    for (const Group& g : reticles_)
        if (g.beside) log::Line("hud: %s's view, beside the reticle, moves by how far the clean aim lands from the centre", g.gui.c_str());
        else if (!g.panel) log::Line("hud: %s's %s, the reticle, goes where the clean aim lands", g.gui.c_str(), node(g).c_str());
    if (markers_)
        log::Line("hud: %s's %s, which parents the markers, turns and moves with the picture", markers_->gui.c_str(), node(*markers_).c_str());
}

void* Hud::HeldBy(const Group& g, void* owner) const {
    const rt::Tdb& tdb = rt::Tdb::Get();
    __try {
        void* held = CU_SEH_LOAD(static_cast<void**>(RT_SEH_FIELD(owner, g.guiField)));
        return held && tdb.Derives(RT_SEH_TYPE(held), *g.held) ? held : nullptr;
    } __except (cameraunlock::memory::MemoryFaultFilter(GetExceptionInformation())) {
        return nullptr;
    }
}

bool Hud::Position(void* ctx, void* node, float& x, float& y) const {
    if (!rt::Scene::IsA(node, transformObjectType_)) return false;
    alignas(16) float at[4] = {};
    getPosition_(at, ctx, node);
    x = at[0], y = at[1];
    return std::isfinite(x) && std::isfinite(y);
}

void* Hud::View(void* ctx, void* component) const {
    return rt::Scene::IsA(component, guiType_) ? getView_(ctx, component) : nullptr;
}

std::optional<Hud::Element> Hud::NodeIn(void* ctx, Group& g, void* component) {
    if (g.panel) {
        Element e{component, rt::TypeOf(component), component, rt::TypeOf(component)};
        if (!Position(ctx, component, e.restX, e.restY)) {
            if (!g.saidNodes) log::Line("hud: %s's position does not read, so it is left where the game draws it", g.gui.c_str());
            g.saidNodes = true;
            return std::nullopt;
        }
        if (g.found.empty()) log::Line("hud: found %s at %.1f %.1f", g.gui.c_str(), e.restX, e.restY);
        return e;
    }
    if (g.nodeName.empty()) {
        void* const view = View(ctx, component);
        Element e{component, rt::TypeOf(component), view, view ? rt::TypeOf(view) : nullptr};
        if (!view || !Position(ctx, view, e.restX, e.restY)) {
            if (!g.saidNodes) log::Line("hud: %s gives no view whose position reads, so it is left where the game draws it", g.gui.c_str());
            g.saidNodes = true;
            return std::nullopt;
        }
        if (g.found.empty()) log::Line("hud: found %s, its view at %.1f %.1f", g.gui.c_str(), e.restX, e.restY);
        return e;
    }
    const std::wstring nodeName = Wide(g.nodeName);
    const std::vector<void*> nodes = scene_->Elements(ctx, FindObjects(ctx, component));
    std::vector<std::size_t> matching;
    for (std::size_t i = 0; i < nodes.size(); ++i)
        if (nodes[i] && scene_->Text(NodeName(ctx, nodes[i])) == nodeName) matching.push_back(i);
    if (matching.size() != 1) {
        if (!g.saidNodes)
            log::Line("hud: a GUI named %s has %zu nodes, %zu of them named %s, so it is left where the game draws it", g.gui.c_str(),
                      nodes.size(), matching.size(), g.nodeName.c_str());
        g.saidNodes = true;
        return std::nullopt;
    }
    void* const node = nodes[matching[0]];
    if (g.found.empty())
        log::Line("hud: found %s, %zu nodes, %s at %zu a %s", g.gui.c_str(), nodes.size(), g.nodeName.c_str(), matching[0],
                  rt::Tdb::Get().FullName(*rt::TypeOf(node)).c_str());
    return Element{component, rt::TypeOf(component), node, rt::TypeOf(node)};
}

void* Hud::Name(void* ctx, void* component) const {
    void* object = scene_->GameObjectOf(ctx, component);
    return object ? objectName_(ctx, object) : nullptr;
}

void Hud::Find(void* ctx) {
    bool lost = false;
    EachGroup([&](Group& g) {
        lost = std::erase_if(g.found, [&](Element& e) {
                   const bool gone = !rt::Scene::Is(e.component, e.componentType) || !rt::Scene::Is(e.node, e.nodeType) ||
                                     (e.owner && (!rt::Scene::Is(e.owner, e.ownerType) || HeldBy(g, e.owner) != e.component));
                   if (gone) PutBack(ctx, g, e);
                   return gone;
               }) > 0 || lost;
    });
    if (lost) Nest(ctx);
    // New copies of a GUI are looked for on this cadence, not every frame.
    if (--framesToSearch_ > 0) return;
    framesToSearch_ = rt::kSearchEveryFrames;
    const auto started = std::chrono::steady_clock::now();
    std::size_t searched = 0, added = 0;
    std::vector<std::pair<std::wstring, void*>> named;
    if (markers_ || std::any_of(reticles_.begin(), reticles_.end(), [](const Group& g) { return !g.owner; }))
        for (void* gui : scene_->Components(ctx, *guiType_))
            if (void* name = Name(ctx, gui)) named.emplace_back(scene_->Text(name), gui);
    EachGroup([&](Group& g) {
        const std::wstring guiName = Wide(g.gui), nodeName = Wide(g.nodeName);
        // A dead object's memory can hold another of the same type, so the
        // names are read again before a pointer is trusted for 120 more frames.
        if (!g.owner)
            std::erase_if(g.found, [&](Element& e) {
                const bool gone = scene_->Text(Name(ctx, e.component)) != guiName ||
                                  (!nodeName.empty() && scene_->Text(NodeName(ctx, e.node)) != nodeName);
                if (gone) PutBack(ctx, g, e);
                return gone;
            });
        const std::size_t had = g.found.size();
        std::vector<std::pair<void*, void*>> guis;
        if (g.owner) {
            for (void* owner : scene_->Components(ctx, *g.owner))
                if (void* gui = HeldBy(g, owner)) guis.emplace_back(gui, owner);
        } else {
            for (const auto& [text, gui] : named)
                if (text == guiName) guis.emplace_back(gui, nullptr);
        }
        for (const auto& [component, owner] : guis) {
            if (std::any_of(g.found.begin(), g.found.end(), [component](const Element& e) { return e.component == component; }))
                continue;
            ++searched;
            std::optional<Element> e = NodeIn(ctx, g, component);
            if (!e) continue;
            e->owner = owner;
            e->ownerType = owner ? rt::TypeOf(owner) : nullptr;
            g.found.push_back(*e);
            ++added;
        }
        // A beside GUI is named only by the profile, so a name the game does not
        // use is said once rather than left to look like a GUI not yet drawn.
        constexpr int kSearchesBeforeSayingUnfound = 10;
        if (g.beside && g.unfound >= 0) {
            g.unfound = g.found.empty() ? g.unfound + 1 : 0;
            if (g.unfound == kSearchesBeforeSayingUnfound) {
                log::Line("hud: no GUI named %s was found in %d searches in a row, so it is not moved", g.gui.c_str(), g.unfound);
                g.unfound = -1;
            }
        }
        if (g.found.size() > 1 && g.found.size() != had)
            log::Line("hud: %zu copies of %s are moved", g.found.size(), g.gui.c_str());
    });
    Nest(ctx);
    if (searched && (added || !saidFruitlessSearch_)) {
        saidFruitlessSearch_ = saidFruitlessSearch_ || !added;
        log::Line("hud: looked through the nodes of %zu GUIs in %.1f ms", searched,
                  std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count());
    }
}

void* Hud::NodeName(void* ctx, void* node) const {
    return rt::Scene::IsA(node, playObjectType_) ? nodeName_(ctx, node) : nullptr;
}

void* Hud::FindObjects(void* ctx, void* component) {
    void* type = scene_->RuntimeType(ctx, *playObjectType_);
    return rt::Scene::IsA(component, guiType_) ? findObjects_(ctx, component, type) : nullptr;
}

// via.gui.View.get_ScreenSize, a via.Size handed back through the out pointer
// as every value type that is not a primitive is.
bool Hud::Canvas(void* ctx, const Group& g, const Element& e, float& w, float& h) const {
    alignas(16) float size[4] = {};
    void* const root = g.panel ? RootView(ctx, e.node) : nullptr;
    void* view = g.panel ? root : View(ctx, e.component);
    if (!rt::Scene::IsA(view, viewType_)) return false;
    screenSize_(size, ctx, view);
    w = *reinterpret_cast<const float*>(reinterpret_cast<const std::uint8_t*>(size) + sizeW_);
    h = *reinterpret_cast<const float*>(reinterpret_cast<const std::uint8_t*>(size) + sizeH_);
    return w >= 100 && w <= 16384 && h >= 100 && h <= 16384;
}

bool Hud::Place(void* ctx, const Group& g, const Element& e, float x, float y, float rollDeg) const {
    alignas(16) const float at[4] = {x, y, 0.f, 0.f};
    alignas(16) const float turn[4] = {0.f, 0.f, rollDeg, 0.f};
    if (!rt::Scene::IsA(e.node, transformObjectType_)) return false;
    setPosition_(ctx, e.node, at);
    if (g.markers) setRotation_(ctx, e.node, turn);
    return true;
}

void* Hud::RootView(void* ctx, void* node) const {
    void* top = nullptr;
    for (int depth = 0; node && depth < kMostNodeParents; ++depth) {
        if (!rt::Scene::IsA(node, playObjectType_)) return nullptr;
        top = node, node = parent_(ctx, node);
    }
    if (node || !top) return nullptr;
    return rt::Scene::IsA(top, viewType_) ? top : nullptr;
}

bool Hud::Under(void* ctx, void* node, void* ancestor) const {
    if (!rt::Scene::IsA(node, playObjectType_)) return false;
    void* at = parent_(ctx, node);
    for (int depth = 0; at && depth < kMostNodeParents; ++depth) {
        if (at == ancestor) return true;
        if (!rt::Scene::IsA(at, playObjectType_)) return false;
        at = parent_(ctx, at);
    }
    return false;
}

// Moving a panel and one under it would move the lower one twice.
void Hud::Nest(void* ctx) {
    for (Group& g : reticles_) {
        if (!g.panel) continue;
        for (Element& e : g.found) {
            const Group* over = nullptr;
            for (const Group& other : reticles_)
                for (const Element& o : other.found)
                    if (other.panel && o.node != e.node && Under(ctx, e.node, o.node)) over = &other;
            if (over && !e.nested) {
                log::Line("hud: %s sits under %s, so it moves with that one", g.gui.c_str(), over->gui.c_str());
                PutBack(ctx, g, e);
            }
            e.nested = over != nullptr;
        }
    }
}

Hud::Showing Hud::Shows(void* ctx, const Group& g, const Element& e) const {
    void* object = scene_->GameObjectOf(ctx, g.panel ? e.owner : e.component);
    if (!object) return Showing::No;
    if (!draws_(ctx, object)) return Showing::No;
    void* at = e.node;
    for (int depth = 0; at && depth < kMostNodeParents; ++depth, at = parent_(ctx, at)) {
        if (!rt::Scene::IsA(at, playObjectType_)) return Showing::Unread;
        if (!visible_(ctx, at)) return Showing::No;
    }
    return Showing::Yes;
}

bool Hud::PlaceReticle(void* ctx, Group& g, Element& e, const HudFrame& f, float w, float h, bool& shows) const {
    const view::marker::Lens lens{f.tanHalfVertical, true};
    const double cx = w / 2.0, cy = h / 2.0;
    // A hit at the eye or beside it, as a cast that meets the
    // player's own arm reports, says nothing about where the shot goes.
    std::optional<view::marker::Slope> aim = f.aimPoint ? view::marker::PointInView(f.drawnEye, f.drawn, *f.aimPoint) : std::nullopt;
    if (!aim) aim = view::marker::AimInView(f.aim, f.drawn);
    const view::marker::Pixel p = f.away ? view::marker::Pixel{w * 10.0, h * 10.0}
                                  : aim ? Lensed(ctx, view::marker::OnScreen(*aim, lens, w, h), w, h) : view::marker::Pixel{cx, cy};
#ifdef UHT_DEV_INPUT
    if (reticleProbe && aim) {
        reticleProbe = false;
        const view::marker::Pixel plain = view::marker::OnScreen(*aim, lens, w, h);
        log::Line("hud(dev): the reticle's canvas is %.0f x %.0f on a picture %.4f wide to 1 high; the projection puts the aim at %.1f %.1f and the lens at %.1f %.1f", w, h, lensAspect_, plain.x, plain.y, p.x, p.y);
    }
#endif
    // A view or a panel rests where it rests and moves by the aim's
    // distance from the centre; a named node rests at the centre and
    // goes to the aim. A panel rests wherever the game last put it: where
    // it is when not moved by us, or anywhere but where we put it.
    const bool rests = g.nodeName.empty();
    if (g.panel) {
        float atX = 0, atY = 0;
        if (!Position(ctx, e.node, atX, atY)) return false;
        if (!e.moved || std::abs(atX - e.placedX) > kPanelMovedPixels || std::abs(atY - e.placedY) > kPanelMovedPixels) {
            if (e.moved && !g.saidRest)
                log::Line("hud: the game put %s at %.1f %.1f itself, so it is moved from there", g.gui.c_str(), atX, atY);
            g.saidRest = g.saidRest || e.moved;
            e.restX = atX, e.restY = atY;
        }
    }
    const float x = static_cast<float>(rests ? e.restX + p.x - cx : p.x);
    const float y = static_cast<float>(rests ? e.restY + p.y - cy : p.y);
    if (!Place(ctx, g, e, x, y, 0.f)) return false;
    e.placedX = x, e.placedY = y;
    // What shows beside the reticle is not the reticle.
    if (g.beside) return true;
    const Showing showing = Shows(ctx, g, e);
    if (showing == Showing::Unread && !g.saidShows)
        log::Line("hud: a node of %s's reticle does not read as a via.gui.PlayObject, so whether it shows is not known and the overlay marker is drawn", g.gui.c_str());
    g.saidShows = g.saidShows || showing == Showing::Unread;
    shows = shows || showing == Showing::Yes;
    return true;
}

bool Hud::PlaceMarkers(void* ctx, const Group& g, const Element& e, const HudFrame& f, float w, float h) const {
    // A marker the clean view draws at canvas point m is drawn at
    // R(m - C) + p0: the clean middle moves to p0, and the canvas turns
    // by the angle the clean horizontal comes out at. As one transform on
    // the parent, rotation R and position p0 - R C, plus R times
    // where the parent rested.
    constexpr double kStep = 0.1;
    const view::marker::Lens lens{f.tanHalfVertical, true};
    const double cx = w / 2.0, cy = h / 2.0;
    const auto a = CleanInDrawn(f.clean, f.drawn, 0, 0);
    const auto b = CleanInDrawn(f.clean, f.drawn, kStep, 0);
    if (!a || !b) return false;
    const view::marker::Pixel p0 = view::marker::OnScreen(*a, lens, w, h);
    const view::marker::Pixel p1 = view::marker::OnScreen(*b, lens, w, h);
    const double angle = std::atan2(p1.y - p0.y, p1.x - p0.x);
    const double c = std::cos(angle), s = std::sin(angle);
    return Place(ctx, g, e, static_cast<float>(p0.x - (c * cx - s * cy) + (c * e.restX - s * e.restY)),
                 static_cast<float>(p0.y - (s * cx + c * cy) + (s * e.restX + c * e.restY)), static_cast<float>(angle * kRadToDeg));
}

void Hud::SayLens(LensState state, const char* why) {
    if (state == lensState_) return;
    lensState_ = state;
    if (lensLogsLeft_ <= 0) return;
    --lensLogsLeft_;
    log::Line("hud: the lens distortion %s, so the reticle goes where %s%s", why,
              state == LensState::On ? "the lens shows the aim" : "the projection puts the aim",
              lensLogsLeft_ ? "" : " (said for the last time)");
}

void Hud::ReadLens(void* ctx, void* camera) {
    lens_ = nullptr;
    if (!lensProjected_) return;
    void* object = camera ? scene_->GameObjectOf(ctx, camera) : nullptr;
    void* post = object ? getComponent_(ctx, object, scene_->RuntimeType(ctx, *postType_)) : nullptr;
    if (!rt::Scene::IsA(post, postType_)) return SayLens(LensState::Missing, "is not found: the drawn camera's GameObject has no via.render.LDRPostProcess");
    void* lens = getLens_(ctx, post);
    if (!rt::Scene::IsA(lens, lensType_)) return SayLens(LensState::Missing, "is not found: the drawn camera's via.render.LDRPostProcess holds no via.render.LDRLensDistortion");
    // The game's Lens Distortion option leaves the lens Effective at its
    // strength and turns it off in the renderer's config (option OFF, read
    // with the lens still Effective at 0.08, 2026-12-09).
    void* config = renderConfig_(ctx);
    if (!rt::Scene::IsA(config, configType_)) return SayLens(LensState::Missing, "is not known: via.render.Renderer.get_RenderConfig reads no via.render.RenderConfig");
    if (lensSetting_(ctx, config) == lensOff_) return SayLens(LensState::Off, "is set OFF in the game's options (via.render.RenderConfig.getLensDistortionSetting)");
    if (!lensEffective_(ctx, lens)) return SayLens(LensState::Off, "on the drawn camera's via.render.LDRPostProcess is off");
    lensAspect_ = cameraAspect_(ctx, camera);
    if (!(lensAspect_ > 0.25 && lensAspect_ < 8.0)) return SayLens(LensState::Missing, "is not placed: the drawn camera's via.Camera.get_AspectRatio reads no picture shape");
    lens_ = lens;
#ifdef UHT_DEV_INPUT
    if (lensProbe) {
        lensProbe = false;
        const auto read = [&](const char* name) {
            const rt::Method m = rt::Tdb::Get().FindMethod(*lensType_, name, 0);
            return m.fn ? reinterpret_cast<FloatGetter>(m.fn)(ctx, lens) : -1.f;
        };
        log::Line("hud(dev): at BeginRendering the lens's DistortionCoef is %.4f, ProjectionCoef %.4f, Refraction %.4f, VerticalExpantion %.4f",
                  read("get_DistortionCoef"), read("get_ProjectionCoef"), read("get_Refraction"), read("get_VerticalExpantion"));
        for (const float u : {0.05f, 0.1f, 0.2f, 0.25f, 0.3f, 0.4f}) {
            alignas(16) const float in[4] = {u, 0.5f, 0.f, 0.f};
            alignas(16) float out[4] = {};
            lensProjected_(out, ctx, lens, in);
            alignas(16) const float in2[4] = {u, 0.1f, 0.f, 0.f};
            alignas(16) float out2[4] = {};
            lensProjected_(out2, ctx, lens, in2);
            log::Line("hud(dev): calcProjectedCoord (%.2f, 0.5) -> (%.5f, %.5f); (%.2f, 0.1) -> (%.5f, %.5f)", u, out[0], out[1], u, out2[0], out2[1]);
        }
        reticleProbe = true;
    }
    if (dev::LensMapOff()) {
        lens_ = nullptr;
        return SayLens(LensState::Off, "is on, but the dev console turned the mapping off");
    }
#endif
    SayLens(LensState::On, "on the drawn camera's via.render.LDRPostProcess is on and set on in the game's options");
}

view::marker::Pixel Hud::Lensed(void* ctx, view::marker::Pixel p, double w, double h) const {
    if (!lens_) return p;
    // The lens works on the picture from 0 to 1 across and down, its centre
    // and corners staying put, and the GUI canvas is not the picture's shape
    // at 32:9 (1920 x 1080 there, read in the game, 2026-12-09).
    return view::marker::ThroughPicture(p, w, h, lensAspect_, [&](view::marker::Pixel uv) {
        alignas(16) const float in[4] = {static_cast<float>(uv.x), static_cast<float>(uv.y), 0.f, 0.f};
        alignas(16) float out[4] = {};
        lensProjected_(out, ctx, lens_, in);
        return view::marker::Pixel{out[0], out[1]};
    });
}

bool Hud::Apply(void* ctx, const HudFrame& f) {
    Find(ctx);
    ReadLens(ctx, f.camera);
    bool reticleShows = false;
    EachGroup([&](Group& g) {
        for (Element& e : g.found) {
            if (e.nested) continue;
            float w = 0, h = 0;
            if (!Canvas(ctx, g, e, w, h)) {
                if (!g.saidCanvas) log::Line("hud: %s's view gives no canvas size (%.0f x %.0f), so it is left alone", g.gui.c_str(), w, h);
                g.saidCanvas = true;
                continue;
            }
            if (g.markers ? PlaceMarkers(ctx, g, e, f, w, h) : PlaceReticle(ctx, g, e, f, w, h, reticleShows)) e.moved = true;
        }
    });
    return reticleShows;
}

void Hud::PutBack(void* ctx, const Group& g, Element& e) const {
    if (!e.moved) return;
    e.moved = false;
    if (!rt::Scene::Is(e.node, e.nodeType)) return;
    // A panel the game has put somewhere since we did is where the game wants it.
    float atX = 0, atY = 0;
    if (g.panel && (!Position(ctx, e.node, atX, atY) || std::abs(atX - e.placedX) > kPanelMovedPixels || std::abs(atY - e.placedY) > kPanelMovedPixels))
        return;
    if (g.nodeName.empty()) {
        Place(ctx, g, e, e.restX, e.restY, 0.f);
    } else if (!g.markers) {
        float w = 0, h = 0;
        if (!rt::Scene::Is(e.component, e.componentType) || !Canvas(ctx, g, e, w, h)) return;
        Place(ctx, g, e, w / 2, h / 2, 0.f);
    } else {
        Place(ctx, g, e, 0.f, 0.f, 0.f);
    }
}

void Hud::Clear(void* ctx) {
    EachGroup([&](Group& g) {
        for (Element& e : g.found) PutBack(ctx, g, e);
    });
}

}  // namespace uht::re
