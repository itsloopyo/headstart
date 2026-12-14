// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "ascent_radar.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <intrin.h>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/unreal/ue_call.h>
#include <cameraunlock/unreal/ue_object_sweep.h>
#include <cameraunlock/unreal/ue_objects.h>

#include "ascent_scan.h"

namespace uht::ascent::radar {
namespace {

namespace log = ::cameraunlock::logging;

constexpr std::size_t kPlayers = 4;

struct Radar {
    std::uintptr_t widget = 0;
    std::int32_t index = -1;
    std::int32_t controllerIndex = -1;
    // What a radar made here was last told of its player.
    std::uintptr_t pawn = 0;
    std::int32_t pawnIndex = -1;
    std::optional<std::uint8_t> zone;
    std::optional<View> view;
    split_hud::MovedWidget moved;
};

const ue::Discovery* g_d = nullptr;  // null where Install found something missing
const cu::Reflection* g_refl = nullptr;
RadarCalls g_calls;
std::uintptr_t g_widgetLibrary = 0;  // WidgetBlueprintLibrary's default object
std::int32_t g_visibility = 0, g_opacity = 0, g_slots = 0, g_content = 0, g_owningPlayer = 0, g_currentZone = 0, g_text = 0;
std::size_t g_textSize = 0;
std::uintptr_t g_damageIndicator = 0, g_panelWidget = 0, g_textBlock = 0;
// From g_calls: what takes a marker's icon again, and its component's out of range byte.
std::uintptr_t g_takeIcon = 0;
std::uint32_t g_outOfRange = 0;

// Other players' damage indicators on a radar, hidden here, and the opacity each had.
struct Hidden {
    std::uintptr_t indicator = 0;
    std::int32_t index = -1;
    float opacity = 1;
};
std::vector<Hidden> g_hidden;
cu::ScriptFunction g_create, g_addToViewport, g_setVisibility, g_setOpacity, g_setText;
std::uintptr_t g_removeFromParent = 0;

// Player one's is the game's own radar; the others' are made here.
std::array<Radar, kPlayers> g_radars;

std::uintptr_t g_controllerClass = 0;
std::optional<std::int32_t> g_radarField;

// What the radar's class has.
struct RadarClass {
    std::uintptr_t cls = 0;
    std::int32_t index = -1;
    std::int32_t indicator = 0, areaName = 0;
    cu::ScriptFunction setCharacter, setZone, addLocalPlayer;
};
std::optional<RadarClass> g_class;
// The radar whose class could not be followed, said once.
std::uintptr_t g_refused = 0;

// The radar whose widgets the engine is ticking and painting: the last one
// whose Tick event ran. Slate paints each radar whole before the next.
std::uintptr_t g_drawing = 0;

using ScriptFn = void(__fastcall*)(void* context, void* stack, void* result);
ScriptFn g_tick = nullptr;
using CameraPointFn = steering::Vec3f*(__fastcall*)(void* camera, steering::Vec3f* out);
CameraPointFn g_averagePoint = nullptr;
using PlaceMarkerFn = void(__fastcall*)(void* marker, void* component, const steering::Vec3f* fromThePoint);
PlaceMarkerFn g_placeMarker = nullptr;
using TakeIconFn = void(__fastcall*)(void* marker);

// What each marker's icon was last taken for: its component, and whether that
// was out of the radar's range.
std::map<void*, std::pair<void*, bool>> g_icons;
// How long after the split the game's own radar is checked for icons left wrong.
constexpr ULONGLONG kSettleMs = 1000;
ULONGLONG g_iconsUntil = 0;
// Markers come and go for as long as the screen is split; past this many the
// list starts again, which has each icon taken once more.
constexpr std::size_t kMostIcons = 4096;

template <class T>
T Read(std::uintptr_t at) {
    return *reinterpret_cast<const T*>(at);
}

template <class T>
T Field(std::uintptr_t object, std::int32_t offset) {
    return Read<T>(object + static_cast<std::uintptr_t>(offset));
}

std::int32_t IndexOf(std::uintptr_t object) { return Read<std::int32_t>(object + cu::kUObjectIndex); }

std::int32_t Offset(std::uintptr_t cls, const char* path, const char* name, const char* type) {
    const auto f = g_refl->Find(cls, name);
    if (!f || f->type != type) throw std::runtime_error(std::string(path) + "." + name + " is not a reflected " + type);
    return f->offset;
}

// The radar being drawn, while its player's part of the screen is split off.
const Radar* Drawing() {
    for (const Radar& r : g_radars)
        if (r.widget && r.widget == g_drawing) return &r;
    return nullptr;
}

void __fastcall TickDetour(void* context, void* stack, void* result) {
    g_drawing = reinterpret_cast<std::uintptr_t>(context);
    g_tick(context, stack, result);
}

steering::Vec3f* __fastcall AveragePointDetour(void* camera, steering::Vec3f* out) {
    steering::Vec3f* const result = g_averagePoint(camera, out);
    if (g_calls.point.count(reinterpret_cast<std::uintptr_t>(_ReturnAddress())))
        if (const Radar* r = Drawing(); r && r->view) *result = r->view->centre;
    return result;
}

// A marker's icon differs in and out of range, and the game has it taken again
// when its component goes from one to the other. The component keeps only one
// answer for every radar, so a radar whose marker was not the one that changed
// it would go on with the icon for the other.
void __fastcall PlaceMarkerDetour(void* marker, void* component, const steering::Vec3f* fromThePoint) {
    const bool split = Drawing() != nullptr;
    if (split || !g_icons.empty()) {
        const bool out = Read<std::uint8_t>(reinterpret_cast<std::uintptr_t>(component) + g_outOfRange) != 0;
        const std::pair<void*, bool> now{component, out};
        if (g_icons.size() >= kMostIcons) g_icons.clear();
        auto& last = g_icons[marker];
        if (last != now) {
            last = now;
            reinterpret_cast<TakeIconFn>(g_takeIcon)(marker);
        }
        if (!split && GetTickCount64() > g_iconsUntil) g_icons.clear();
    }
    g_placeMarker(marker, component, fromThePoint);
}

// Which radar is drawn is told by its Tick event, a script function of the
// radar's class, which the engine calls through the function's own pointer.
void WatchTicks(const std::string& path) {
    const std::uintptr_t tick = g_d->objects.FindPath(path);
    if (!tick) throw std::runtime_error(path + " is not loaded");
    auto* const func = reinterpret_cast<ScriptFn*>(tick + g_d->layout.functionFunc);
    if (*func == &TickDetour) return;
    g_tick = *func;
    *func = &TickDetour;
}

RadarClass ReadClass(std::uintptr_t cls) {
    RadarClass c;
    c.cls = cls;
    c.index = IndexOf(cls);
    const std::string path = g_d->objects.PathName(cls);
    c.indicator = Offset(cls, path.c_str(), "Indicator", "ObjectProperty");
    c.areaName = Offset(cls, path.c_str(), "AreaName", "ObjectProperty");
    const auto function = [&](const char* name) { return cu::ScriptFunction(*g_refl, g_d->processEvent, path + ":" + name); };
    c.setCharacter = function("SetCharacter");
    c.setCharacter.Param("OwningPlayerCharacter", sizeof(std::uintptr_t));
    c.setZone = function("SetZone");
    c.setZone.Param("Zone", 1);
    c.addLocalPlayer = function("AddLocalPlayer");
    c.addLocalPlayer.Param("Controller", sizeof(std::uintptr_t));
    WatchTicks(path + ":Tick");
    return c;
}

// The radar the game made for player one, or 0.
std::uintptr_t GameRadar(std::uintptr_t controller) {
    const std::uintptr_t cls = g_d->objects.Class(controller);
    if (cls != g_controllerClass) {
        g_controllerClass = cls;
        const auto f = g_refl->Find(cls, "Minimap");
        g_radarField = f && f->type == "ObjectProperty" ? std::optional<std::int32_t>(f->offset) : std::nullopt;
        if (!g_radarField) log::Line("radar: %s keeps no Minimap, so the game's radar stays as it is", g_d->objects.Name(cls).c_str());
    }
    return g_radarField ? Field<std::uintptr_t>(controller, *g_radarField) : 0;
}

// Whether the game's radar has what this needs. Every radar made here is of its class.
bool Follows(std::uintptr_t radar) {
    if (radar == g_refused) return false;
    const std::uintptr_t cls = g_d->objects.Class(radar);
    try {
        if (!g_class || g_class->cls != cls || g_class->index != IndexOf(cls)) {
            g_class = std::nullopt;
            g_class = ReadClass(cls);
        }
        const std::uintptr_t indicator = Field<std::uintptr_t>(radar, g_class->indicator), name = Field<std::uintptr_t>(radar, g_class->areaName);
        if ((indicator && !g_refl->IsA(g_d->objects.Class(indicator), g_panelWidget)) || (name && !g_refl->IsA(g_d->objects.Class(name), g_textBlock)))
            throw std::runtime_error("its Indicator is not a panel or its AreaName is not a text");
    } catch (const std::exception& e) {
        g_refused = radar;
        log::Line("radar: the game's one radar stays as it is in split screen: %s", e.what());
        return false;
    }
    g_refused = 0;
    return true;
}

void SetOpacity(std::uintptr_t widget, float opacity) {
    cu::ScriptFunction::Frame f(g_setOpacity);
    f.Set("InOpacity", opacity);
    f.Call(widget);
}

// The game's radar carries a damage indicator for every player; here each
// radar shows only its own player's, told by the index of their controller.
void HideOthersDamage(std::uintptr_t radar, std::int32_t own) {
    const std::uintptr_t overlay = Field<std::uintptr_t>(radar, g_class->indicator);
    if (!overlay) return;
    const auto slots = Field<std::uintptr_t>(overlay, g_slots);
    const auto count = Field<std::int32_t>(overlay, g_slots + 8);
    for (std::int32_t i = 0; i < count; ++i) {
        const auto slot = Read<std::uintptr_t>(slots + static_cast<std::uintptr_t>(i) * sizeof(std::uintptr_t));
        const std::uintptr_t indicator = slot ? Field<std::uintptr_t>(slot, g_content) : 0;
        if (!indicator || !g_refl->IsA(g_d->objects.Class(indicator), g_damageIndicator)) continue;
        const float opacity = Field<float>(indicator, g_opacity);
        if (Field<std::int32_t>(indicator, g_owningPlayer) == own || opacity == 0.0f) continue;
        const std::int32_t index = IndexOf(indicator);
        const auto known = std::find_if(g_hidden.begin(), g_hidden.end(),
                                        [&](const Hidden& h) { return h.indicator == indicator && h.index == index; });
        if (known == g_hidden.end())
            g_hidden.push_back({indicator, index, opacity});
        else
            known->opacity = opacity;
        SetOpacity(indicator, 0.0f);
    }
}

void ShowOthersDamage() {
    for (const Hidden& h : g_hidden)
        if (cu::Live(g_d->objects, h.indicator, h.index)) SetOpacity(h.indicator, h.opacity);
    g_hidden.clear();
}

std::uintptr_t MakeRadar(std::uintptr_t controller) {
    cu::ScriptFunction::Frame create(g_create);
    create.Set("WorldContextObject", controller);
    create.Set("WidgetType", g_class->cls);
    create.Set("OwningPlayer", controller);
    create.Call(g_widgetLibrary);
    const auto radar = create.Get<std::uintptr_t>("ReturnValue");
    if (!radar) return 0;
    // On the screen at once: until then nothing keeps the engine from collecting it.
    cu::ScriptFunction::Frame add(g_addToViewport);
    add.Call(radar);
    cu::ScriptFunction::Frame own(g_class->addLocalPlayer);
    own.Set("Controller", controller);
    own.Call(radar);
    return radar;
}

// The game tells its own radar whose it is, the zone they are in and the name
// of the area by events it sends to no other, so the rest are told here.
void Follow(Radar& r, std::uintptr_t first, std::uintptr_t pawn) {
    if (pawn) {
        if (const std::int32_t index = IndexOf(pawn); index != r.pawnIndex || pawn != r.pawn) {
            cu::ScriptFunction::Frame f(g_class->setCharacter);
            f.Set("OwningPlayerCharacter", pawn);
            f.Call(r.widget);
            r.pawn = pawn;
            r.pawnIndex = index;
            r.zone = std::nullopt;
        }
        if (const auto zone = Field<std::uint8_t>(pawn, g_currentZone); zone != r.zone) {
            cu::ScriptFunction::Frame f(g_class->setZone);
            f.Set("Zone", zone);
            f.Call(r.widget);
            r.zone = zone;
        }
    }
    const std::uintptr_t from = Field<std::uintptr_t>(first, g_class->areaName), to = Field<std::uintptr_t>(r.widget, g_class->areaName);
    // FText opens with the pointer to its text, which a copy shares.
    if (from && to && Field<std::uintptr_t>(from, g_text) != Field<std::uintptr_t>(to, g_text)) {
        cu::ScriptFunction::Frame f(g_setText);
        f.SetBytes("InText", reinterpret_cast<const void*>(from + static_cast<std::uintptr_t>(g_text)), g_textSize);
        f.Call(to);
    }
    const auto visibility = Field<std::uint8_t>(first, g_visibility);
    if (Field<std::uint8_t>(r.widget, g_visibility) != visibility) {
        cu::ScriptFunction::Frame f(g_setVisibility);
        f.Set("InVisibility", visibility);
        f.Call(r.widget);
    }
}

}  // namespace

void Install(const ue::Discovery& discovery, const cu::Reflection& refl, const cameraunlock::memory::LoadedModule& code,
             std::uintptr_t cameraRotation) {
    g_refl = &refl;
    const char* paths[] = {
        "/Script/TheAscent.TheAscentCoopCamera",                        // 0
        "/Script/TheAscent.TheAscentCoopCamera:GetAveragePlayerPoint",  // 1
        "/Script/TheAscent.TAMinimapDamageIndicator",                   // 2
        "/Script/UMG.Widget",                                           // 3
        "/Script/UMG.PanelWidget",                                      // 4
        "/Script/UMG.PanelSlot",                                        // 5
        "/Script/UMG.Default__WidgetBlueprintLibrary",                  // 6
        "/Script/UMG.Widget:RemoveFromParent",                          // 7
        "/Script/TheAscent.TheAscentPlayerCharacter",                   // 8
        "/Script/UMG.TextBlock",                                        // 9
    };
    const auto t = discovery.objects.FindPaths(std::vector<std::string>(std::begin(paths), std::end(paths)));
    for (std::size_t i = 0; i < t.size(); ++i)
        if (!t[i]) throw std::runtime_error(std::string(paths[i]) + " is not loaded");
    g_damageIndicator = t[2];
    g_panelWidget = t[4];
    g_textBlock = t[9];
    g_owningPlayer = Offset(t[2], paths[2], "OwningPlayer", "WeakObjectProperty");
    const std::int32_t coopCamera = Offset(t[2], paths[2], "CoopCamera", "WeakObjectProperty");
    const auto visibility = refl.Find(t[3], "Visibility");
    if (!visibility || visibility->size != 1) throw std::runtime_error("Widget.Visibility is not a one-byte property");
    g_visibility = visibility->offset;
    g_opacity = Offset(t[3], paths[3], "RenderOpacity", "FloatProperty");
    g_slots = Offset(t[4], paths[4], "Slots", "ArrayProperty");
    g_content = Offset(t[5], paths[5], "Content", "ObjectProperty");
    g_widgetLibrary = t[6];
    g_removeFromParent = t[7];
    const auto zone = refl.Find(t[8], "CurrentZone");
    if (!zone || zone->size != 1) throw std::runtime_error("TheAscentPlayerCharacter.CurrentZone is not a one-byte property");
    g_currentZone = zone->offset;
    g_text = Offset(t[9], paths[9], "Text", "TextProperty");

    const auto function = [&](const char* path) { return cu::ScriptFunction(refl, discovery.processEvent, path); };
    g_create = function("/Script/UMG.WidgetBlueprintLibrary:Create");
    for (const char* param : {"WorldContextObject", "WidgetType", "OwningPlayer", "ReturnValue"}) g_create.Param(param, sizeof(std::uintptr_t));
    g_addToViewport = function("/Script/UMG.UserWidget:AddToViewport");
    g_setVisibility = function("/Script/UMG.Widget:SetVisibility");
    g_setVisibility.Param("InVisibility", 1);
    g_setOpacity = function("/Script/UMG.Widget:SetRenderOpacity");
    g_setOpacity.Param("InOpacity", sizeof(float));
    g_setText = function("/Script/UMG.TextBlock:SetText");
    g_textSize = static_cast<std::size_t>(refl.Find(t[9], "Text")->size);
    g_setText.Param("InText", g_textSize);

    const cameraunlock::memory::Memory& mem = *discovery.objects.mem;
    const auto ret = refl.Find(t[1], "ReturnValue");
    if (!ret || ret->size != static_cast<std::int32_t>(sizeof(steering::Vec3f)))
        throw std::runtime_error(std::string(paths[1]) + " does not return one vector");
    const auto points = FindCameraQuery(mem, code, code.Map(), refl.NativeFunc(t[1]),
                                        static_cast<std::uint32_t>(Offset(t[0], paths[0], "AveragePlayerPoint", "ObjectProperty")));
    if (points.size() != 1)
        throw std::runtime_error(std::to_string(points.size()) + " functions have the shape of the players' average point, not one");
    g_calls = FindRadarCalls(mem, code, code.Map(), cameraRotation, *points.begin(), static_cast<std::uint32_t>(coopCamera));
    if (g_calls.point.empty()) throw std::runtime_error("nothing places a marker on the radar by the camera's two queries");
    if (g_calls.place.size() != 1 || g_calls.takeIcon.size() != 1 || g_calls.outOfRange.size() != 1)
        throw std::runtime_error("the game does not place a radar's marker and take its icon again in one way");
    g_takeIcon = *g_calls.takeIcon.begin();
    g_outOfRange = *g_calls.outOfRange.begin();
    cameraunlock::hooks::InstallHookOrThrow(*g_calls.place.begin(), &PlaceMarkerDetour, &g_placeMarker, "the placing of a radar's marker");
    cameraunlock::hooks::InstallHookOrThrow(*points.begin(), &AveragePointDetour, &g_averagePoint, "the players' average point");
    log::Line("radar: detoured the players' average point at RVA 0x%llx; the radar asks for it in %zu places and for the rotation in %zu",
              static_cast<unsigned long long>(*points.begin() - code.Map().base), g_calls.point.size(), g_calls.rotation.size());
    g_d = &discovery;
}

void Update(int player, std::uintptr_t controller, std::uintptr_t pawn, const std::optional<cu::split::Part>& part, const std::optional<View>& view) {
    if (!g_d) return;
    if (!part || split_hud::Whole(*part)) return Release(player);
    Radar& r = g_radars[static_cast<std::size_t>(player)];
    const Radar& first = g_radars[0];
    if (r.widget && (!cu::Live(g_d->objects, r.widget, r.index) || IndexOf(controller) != r.controllerIndex)) Release(player);
    if (player == 0) {
        const std::uintptr_t radar = GameRadar(controller);
        if (radar != r.widget) Release(player);
        if (!radar || (!r.widget && !Follows(radar))) return;
        r.widget = radar;
    } else {
        if (!first.widget) return;
        if (!r.widget) {
            r.widget = MakeRadar(controller);
            if (!r.widget) return;
            log::Line("radar: player %d has a radar of their own", player + 1);
        }
        Follow(r, first.widget, pawn);
    }
    r.index = IndexOf(r.widget);
    r.controllerIndex = IndexOf(controller);
    r.view = view;
    HideOthersDamage(r.widget, r.controllerIndex);
    // It covers the window, so its own size is the window's.
    const split_hud::Point size = split_hud::PlacesOf(first.widget, first.widget).size;
    const split_hud::Rect window{{0, 0}, size};
    if (const auto change = split_hud::PlaceIn(window, window, *part, split_hud::Across::Right, split_hud::Down::Top, {0, 0}, ScaleFor(*part)))
        r.moved.Move(r.widget, *change);
}

void Release(int player) {
    // The others' follow player one's, so they go with it.
    if (player == 0)
        for (int p = 1; p < static_cast<int>(kPlayers); ++p) Release(p);
    Radar& r = g_radars[static_cast<std::size_t>(player)];
    if (!r.widget) return;
    if (player == 0) ShowOthersDamage();
    if (cu::Live(g_d->objects, r.widget, r.index)) {
        if (player == 0) {
            r.moved.PutBack();
            g_iconsUntil = GetTickCount64() + kSettleMs;
            log::Line("radar: the game's radar is where the game has it again");
        } else {
            // It takes no parameters, which a ScriptFunction has to have.
            using ProcessEventFn = void(__fastcall*)(std::uintptr_t object, std::uintptr_t function, void* params);
            reinterpret_cast<ProcessEventFn>(g_d->processEvent)(r.widget, g_removeFromParent, nullptr);
            log::Line("radar: player %d's own radar is taken down", player + 1);
        }
    }
    r = {};
}

Asked Rotation(std::uintptr_t caller) {
    if (!g_calls.rotation.count(caller)) return {};
    const Radar* const r = Drawing();
    if (!r) return {};
    return {true, r->view ? std::optional<steering::Rot3f>(r->view->facing) : std::nullopt};
}

}  // namespace uht::ascent::radar
