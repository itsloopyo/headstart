// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "game.h"

#include <Windows.h>

#include <cmath>
#include <cstring>
#include <limits>
#include <utility>
#include <stdexcept>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

namespace uht::hpl::game {
namespace {

namespace log = ::cameraunlock::logging;

// The global object's members searched for the input handler: Amnesia keeps it
// at +0x8C (amnesia-the-dark-descent-headtracking src/game_offsets.h:53,
// kBaseInputHandler), well inside this. Penumbra's button handler is searched
// for in the same span.
constexpr std::int32_t kBaseSearchBytes = 0x400;
// HPL1: the player's members searched for the scene's camera, the scene's
// current world's for the physics world, and how far into a member's vtable
// the function that marks it (the button handler's Update, the physics
// world's CastRay) is looked for.
constexpr std::int32_t kPlayerSearchBytes = 0x800;
constexpr std::int32_t kWorldSearchBytes = 0x400;
constexpr std::int32_t kVtableSearchEntries = 64;

const found::Found& F() { return found::Get(); }

template <class T>
bool ReadAs(std::uintptr_t at, T& out) {
    return cameraunlock::memory::SafeRead(at, out);
}

std::uintptr_t Base() {
    std::uint32_t base = 0;
    return ReadAs(F().core.base, base) ? base : 0;
}

std::uintptr_t Follow(std::uintptr_t from, std::int32_t offset) {
    std::uint32_t v = 0;
    return from && ReadAs(from + offset, v) ? v : 0;
}

float* Float(std::uintptr_t camera, std::int32_t offset) { return reinterpret_cast<float*>(camera + offset); }

std::uintptr_t g_scene = 0;

// The first member in `span` bytes of `object` whose own vtable holds
// `function` among its first entries, as (member offset, entry offset).
std::optional<std::pair<std::int32_t, std::int32_t>> MemberWhoseVtableHolds(std::uintptr_t object, std::int32_t span, std::uintptr_t function) {
    for (std::int32_t o = 0; o < span; o += 4) {
        const std::uintptr_t p = Follow(object, o);
        std::uint32_t vtable = 0;
        if (!p || !ReadAs(p, vtable) || !vtable) continue;
        for (std::int32_t e = 0; e < kVtableSearchEntries * 4; e += 4) {
            std::uint32_t entry = 0;
            if (!ReadAs(vtable + e, entry)) break;
            if (entry == function) return std::make_pair(o, e);
        }
    }
    return std::nullopt;
}

// A member found by a search the first time it succeeds, and logged then;
// the miss is logged once.
struct Search {
    std::optional<std::pair<std::int32_t, std::int32_t>> at;
    bool missLogged = false;
};
// The input handler (HPL2) is searched for until found: it is made after the
// global object, and an empty search costs a few hundred reads.
Search g_handler, g_input, g_playerCamera, g_physicsWorld;

// HPL1's button handler: the global object's member whose vtable holds its Update.
std::uintptr_t ButtonHandler(std::uintptr_t base) {
    const std::uintptr_t update = F().core.buttons.update;
    if (!g_handler.at) {
        g_handler.at = MemberWhoseVtableHolds(base, kBaseSearchBytes, update);
        if (!g_handler.at) {
            if (!g_handler.missLogged)
                log::Line("game: no member of the global object's first 0x%X bytes is the button handler yet", static_cast<unsigned>(kBaseSearchBytes));
            g_handler.missLogged = true;
            return 0;
        }
        log::Line("game: the button handler is the global object's member +0x%X", static_cast<unsigned>(g_handler.at->first));
    }
    const std::uintptr_t handler = Follow(base, g_handler.at->first);
    std::uint32_t vtable = 0, entry = 0;
    if (!handler || !ReadAs(handler, vtable) || !ReadAs(vtable + g_handler.at->second, entry) || entry != update) return 0;
    return handler;
}

using GetterFn = bool(__thiscall*)(std::uintptr_t self);

// Whether a panel of the button handler's has the input: its byte or getter
// on the object at the end of its path; nothing when the path does not lead
// to one or the read faults. The getter is called only on an object that reads.
std::optional<bool> PanelUp(std::uintptr_t handler, const found::Panel& panel) {
    std::uintptr_t object = handler;
    for (const std::int32_t step : panel.path) object = Follow(object, step);
    if (!object) return std::nullopt;
    if (panel.getter) {
        std::uint32_t first = 0;
        if (!ReadAs(object, first)) return std::nullopt;
        return reinterpret_cast<GetterFn>(panel.getter)(object);
    }
    std::uint8_t byte = 0;
    if (!ReadAs(object + panel.byte, byte)) return std::nullopt;
    return byte != 0;
}

// HPL1's physics world: the member of the scene's current world whose vtable holds CastRay.
std::uintptr_t PhysicsWorld1(std::string& why) {
    const std::uintptr_t world3d = Follow(g_scene, F().core.sceneWorld);
    if (!world3d) {
        why = "no map's world is loaded";
        return 0;
    }
    const std::uintptr_t castRay = F().physics.value->castRay;
    if (!g_physicsWorld.at) {
        g_physicsWorld.at = MemberWhoseVtableHolds(world3d, kWorldSearchBytes, castRay);
        if (!g_physicsWorld.at) {
            why = "no member of the map's world is its physics world yet";
            return 0;
        }
        log::Line("game: the physics world is the map's world's member +0x%X (CastRay at vtable +0x%X)", static_cast<unsigned>(g_physicsWorld.at->first),
                  static_cast<unsigned>(g_physicsWorld.at->second));
    }
    const std::uintptr_t world = Follow(world3d, g_physicsWorld.at->first);
    std::uint32_t vtable = 0, entry = 0;
    if (!world || !ReadAs(world, vtable) || !ReadAs(vtable + g_physicsWorld.at->second, entry) || entry != castRay) {
        why = "the map's world holds no physics world where it did";
        return 0;
    }
    return world;
}

// HPL2's input handler: the global object's member whose object has
// cLuxInputHandler's vtable.
std::uintptr_t InputHandler(std::uintptr_t base) {
    if (!g_input.at) {
        for (std::int32_t o = 0; o < kBaseSearchBytes; o += 4) {
            const std::uintptr_t p = Follow(base, o);
            std::uint32_t vtable = 0;
            if (p && ReadAs(p, vtable) && vtable == F().core.input.vtable) {
                g_input.at = std::make_pair(o, 0);
                log::Line("game: the input handler is the global object's member +0x%X", static_cast<unsigned>(o));
                break;
            }
        }
        if (!g_input.at) {
            if (!g_input.missLogged)
                log::Line("game: no member of the global object's first 0x%X bytes is the input handler yet", static_cast<unsigned>(kBaseSearchBytes));
            g_input.missLogged = true;
            return 0;
        }
    }
    return Follow(base, g_input.at->first);
}

// HPL2's physics world, at the end of the chain off the global object, and
// its CastRay through the slot of its vtable.
std::uintptr_t PhysicsWorld2(const found::Physics& p, std::uint32_t& castRay, std::string& why) {
    std::uintptr_t world = Base();
    for (const std::int32_t step : p.chain) world = Follow(world, step);
    if (!world) {
        why = "no map's physics world is loaded";
        return 0;
    }
    std::uint32_t vtable = 0;
    if (!ReadAs(world, vtable)) {
        why = "the physics world cannot be read";
        return 0;
    }
    if (vtable != p.worldVtable) {
        why = "the object the physics world's pointers lead to is not a cPhysicsWorldNewton";
        return 0;
    }
    if (!ReadAs(vtable + p.castRaySlot, castRay) || !castRay) {
        why = "the physics world's CastRay cannot be read";
        return 0;
    }
    return world;
}

struct RayParams {
    float t;
    float distance;
    float normal[3];
    float point[3];
};

// iPhysicsRayCallback, laid out as the engine calls it: BeforeIntersect(body)
// then OnIntersect(body, params), both virtual, returning whether to go on.
class RayCallback {
public:
    explicit RayCallback(const found::Physics& p) : physics_(p) {}

    virtual bool BeforeIntersect(std::uintptr_t body) {
        std::uint8_t character = 0, collides = 0;
        if (!ReadAs(body + physics_.bodyIsCharacter, character) || !ReadAs(body + physics_.bodyCollides, collides)) return false;
        return !character && collides;
    }
    virtual bool OnIntersect(std::uintptr_t, RayParams* params) {
        if (params->distance < best_) {
            best_ = params->distance;
            for (int i = 0; i < 3; ++i) normal_[i] = params->normal[i];
        }
        return true;
    }

    float best_ = std::numeric_limits<float>::infinity();
    float normal_[3] = {0, 0, 0};

private:
    const found::Physics& physics_;
};

using CastRayFn = void(__thiscall*)(std::uintptr_t world, RayCallback* callback, const float* origin, const float* end, bool calcDistance,
                                    bool calcNormal, bool calcPoint, bool usePrefilter);

template <class R>
R CallAs(std::uintptr_t fn) {
    return reinterpret_cast<R(__stdcall*)()>(fn)();
}

void RaiseDirty(std::uintptr_t camera) {
    for (const std::int32_t d : F().core.camera.dirty) *reinterpret_cast<std::uint8_t*>(camera + d) = 1;
}

// The angles' members, in the order CameraPose's pitch, yaw and roll are read here.
float* Angle(std::uintptr_t camera, int i) {
    const found::CameraLayout& k = F().core.camera;
    return Float(camera, i == 0 ? k.pitch : i == 1 ? k.yaw : k.roll);
}

void Floats(const CameraPose& p, float out[6]) {
    out[0] = static_cast<float>(p.pos[0]);
    out[1] = static_cast<float>(p.pos[1]);
    out[2] = static_cast<float>(p.pos[2]);
    out[3] = static_cast<float>(p.pitch);
    out[4] = static_cast<float>(p.yaw);
    out[5] = static_cast<float>(p.roll);
}

float* Member(std::uintptr_t camera, int i) { return i < 3 ? Float(camera, F().core.camera.position) + i : Angle(camera, i - 3); }

}  // namespace

void SetScene(std::uintptr_t scene) { g_scene = scene; }

std::uintptr_t PlayerCamera() {
    const found::Core& core = F().core;
    const std::uintptr_t player = Follow(Base(), core.player);
    if (core.generation == found::Generation::Hpl2) return Follow(player, core.playerCamera);
    const std::uintptr_t camera = Follow(g_scene, core.sceneCamera);
    if (!player || !camera) return 0;
    if (!g_playerCamera.at) {
        for (std::int32_t o = 0; o < kPlayerSearchBytes && !g_playerCamera.at; o += 4)
            if (Follow(player, o) == camera) g_playerCamera.at = std::make_pair(o, 0);
        if (!g_playerCamera.at) {
            if (!g_playerCamera.missLogged)
                log::Line("game: no member of the player's first 0x%X bytes holds the scene's camera yet", static_cast<unsigned>(kPlayerSearchBytes));
            g_playerCamera.missLogged = true;
            return 0;
        }
        log::Line("game: the player's camera is its member +0x%X", static_cast<unsigned>(g_playerCamera.at->first));
    }
    return Follow(player, g_playerCamera.at->first) == camera ? camera : 0;
}

Camera ReadCamera(std::uintptr_t camera) {
    const found::CameraLayout& k = F().core.camera;
    Camera c;
    const float* p = Float(camera, k.position);
    c.pose.pos[0] = p[0];
    c.pose.pos[1] = p[1];
    c.pose.pos[2] = p[2];
    c.pose.pitch = *Float(camera, k.pitch);
    c.pose.yaw = *Float(camera, k.yaw);
    c.pose.roll = *Float(camera, k.roll);
    c.fov = *Float(camera, k.fov);
    c.aspect = *Float(camera, k.aspect);
    c.nearClip = *Float(camera, k.nearClip);
    c.euler = *reinterpret_cast<const std::int32_t*>(camera + k.rotateMode) == 0;
    return c;
}

void WritePose(std::uintptr_t camera, const CameraPose& pose) {
    float v[6];
    Floats(pose, v);
    for (int i = 0; i < 6; ++i) *Member(camera, i) = v[i];
    RaiseDirty(camera);
}

void Restore(std::uintptr_t camera, const CameraPose& drawn, const CameraPose& clean) {
    float d[6], c[6];
    Floats(drawn, d);
    Floats(clean, c);
    for (int i = 0; i < 6; ++i)
        if (*Member(camera, i) == d[i]) *Member(camera, i) = c[i];
    RaiseDirty(camera);
}

bool SameOnCamera(const CameraPose& a, const CameraPose& b) {
    float x[6], y[6];
    Floats(a, x);
    Floats(b, y);
    for (int i = 0; i < 6; ++i)
        if (x[i] != y[i]) return false;
    return true;
}

namespace {

std::string EngineHolds1(bool cutscenesTracked) {
    const found::Core& core = F().core;
    const std::uintptr_t base = Base();
    if (!base) return "the game has not made its global object yet";
    const std::uintptr_t player = Follow(base, core.player);
    if (!player) return "there is no player";
    if (!PlayerCamera()) return "the scene does not draw through the player's camera";
    const std::uintptr_t handler = ButtonHandler(base);
    if (!handler) return "the button handler is not among the global object's members yet, so a menu cannot be told from play";
    std::uint32_t state = 0;
    if (!ReadAs(handler + core.buttons.state, state)) return "the button handler's state cannot be read";
    if (static_cast<std::int32_t>(state) != core.buttons.game) return "a menu, the intro, the credits or the map loading text is up";
    for (std::size_t i = 0; i < core.buttons.panels.size(); ++i) {
        const std::optional<bool> up = PanelUp(handler, core.buttons.panels[i]);
        if (!up) return "the button handler's panel test " + std::to_string(i + 1) + " cannot be read";
        if (*up)
            return "the death menu, the notebook, the inventory, the numerical panel or the player's death has the input (the button handler's panel test " +
                   std::to_string(i + 1) + ")";
    }
    std::uint8_t active = 0;
    if (!ReadAs(player + core.active.offset, active)) return "the player's active flag cannot be read";
    if (!active && !cutscenesTracked) return "a script holds the player (a cutscene)";
    return {};
}

std::string EngineHolds2(bool cutscenesTracked) {
    const found::Core& core = F().core;
    const std::uintptr_t base = Base();
    if (!base) return "the game has not made its global object yet";
    const std::uintptr_t player = Follow(base, core.player);
    if (!player) return "there is no player";
    if (!Follow(player, core.playerCamera)) return "the player has no camera";
    const std::uintptr_t input = InputHandler(base);
    if (!input) return "the input handler is not among the global object's members yet, so a menu cannot be told from play";
    std::uint32_t state = 0;
    if (!ReadAs(input + core.input.state, state)) return "the input state cannot be read";
    if (static_cast<std::int32_t>(state) != core.input.game) return "a menu, the inventory, the journal or a load screen is up";
    std::uint8_t active = 0;
    if (!ReadAs(player + core.active.offset, active)) return "the player's active flag cannot be read";
    if (!active && !cutscenesTracked) return "a script holds the player (a cutscene)";
    return {};
}

}  // namespace

std::string EngineHolds(bool cutscenesTracked) {
    return F().core.generation == found::Generation::Hpl1 ? EngineHolds1(cutscenesTracked) : EngineHolds2(cutscenesTracked);
}

double Call(const found::ScriptFunction& f) {
    switch (f.returns) {
        case 'b': return CallAs<bool>(f.function) ? 1.0 : 0.0;
        case 'i': return CallAs<std::int32_t>(f.function);
        case 'f': return CallAs<float>(f.function);
        default: throw std::logic_error("script function " + f.declaration + " returns no number");
    }
}

Trace ClosestBody(const double origin[3], const double direction[3], double reach) {
    Trace t;
    const found::Found& f = F();
    if (!f.physics.value) {
        t.why = "the physics world's ray cast was not found";
        return t;
    }
    const found::Physics& p = *f.physics.value;
    std::uintptr_t world = 0;
    std::uint32_t fn = 0;
    if (f.core.generation == found::Generation::Hpl1) {
        world = PhysicsWorld1(t.why);
        if (!world) return t;
        fn = static_cast<std::uint32_t>(p.castRay);
    } else {
        world = PhysicsWorld2(p, fn, t.why);
        if (!world) return t;
    }
    const float o[3] = {static_cast<float>(origin[0]), static_cast<float>(origin[1]), static_cast<float>(origin[2])};
    const float e[3] = {static_cast<float>(origin[0] + direction[0] * reach), static_cast<float>(origin[1] + direction[1] * reach),
                        static_cast<float>(origin[2] + direction[2] * reach)};
    RayCallback cb(p);
    // The world's vtable was checked to hold CastRay where it was found. The prefilter is what calls
    // BeforeIntersect.
    reinterpret_cast<CastRayFn>(fn)(world, &cb, o, e, true, true, false, true);
    if (!std::isfinite(cb.best_)) {
        t.result = Trace::Result::Miss;
        return t;
    }
    t.result = Trace::Result::Hit;
    t.distance = cb.best_;
    for (int i = 0; i < 3; ++i) t.normal[i] = cb.normal_[i];
    return t;
}

bool ReadCursor(float out[2]) {
    const std::uintptr_t player = Follow(Base(), F().core.player);
    const std::int32_t at = F().cursor.value->cursor;
    return player && ReadAs(player + at, out[0]) && ReadAs(player + at + 4, out[1]);
}

namespace {

// A std::string at `at`, laid out as `l` says; nothing when it cannot be read
// or does not look like one.
std::optional<std::string> ReadString(std::uintptr_t at, const found::StringLayout& l) {
    // Short strings are kept inline while the capacity is under this.
    constexpr std::uint32_t kInlineCapacity = 16;
    // Longer than any held model's name.
    constexpr std::uint32_t kMaxName = 256;
    std::uint32_t size = 0, capacity = 0;
    if (!ReadAs(at + l.size, size) || !ReadAs(at + l.capacity, capacity) || size > capacity || size > kMaxName) return std::nullopt;
    std::uintptr_t text = at + l.text;
    if (capacity >= kInlineCapacity) {
        std::uint32_t p = 0;
        if (!ReadAs(text, p) || !p) return std::nullopt;
        text = p;
    }
    char buffer[kMaxName];
    if (!cameraunlock::memory::SafeCopy(buffer, text, size)) return std::nullopt;
    return std::string(buffer, size);
}

}  // namespace

void HeldModels(std::vector<HeldModel>& out) {
    out.clear();
    const found::Hands& h = *F().hands.value;
    std::uintptr_t hands = Base();
    for (const std::int32_t step : h.chain) hands = Follow(hands, step);
    if (!hands) return;
    if (h.vtable) {
        std::uint32_t vtable = 0;
        if (!ReadAs(hands, vtable) || vtable != h.vtable) return;
    }
    for (const std::int32_t member : h.held) {
        const std::uintptr_t object = Follow(hands, member);
        if (!object) continue;
        const std::optional<std::string> name = ReadString(object + h.name, h.text);
        const std::uintptr_t entity = Follow(h.entityOfHands ? hands : object, h.entity);
        if (name && entity) out.push_back({entity, *name});
    }
}

bool ReadMatrix(std::uintptr_t entity, std::int32_t offset, float out[16]) { return cameraunlock::memory::SafeCopy(out, entity + offset, 16 * sizeof(float)); }

bool ReadBaseFloats(std::int32_t offset, float out[2]) {
    const std::uintptr_t base = Base();
    return base && ReadAs(base + offset, out[0]) && ReadAs(base + offset + 4, out[1]);
}

std::uintptr_t ReadBasePointer(std::int32_t offset) { return Follow(Base(), offset); }

}  // namespace uht::hpl::game
