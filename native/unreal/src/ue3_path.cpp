// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "ue3_path.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace uht::ue3 {

namespace head_bones = ::cameraunlock::camera::head_bones;
namespace {

// A call's parameter block, which lives in this process, read through the
// same Memory interface as the game's objects.
class Block final : public cameraunlock::memory::Memory {
public:
    explicit Block(const std::vector<std::uint8_t>& bytes) : bytes_(bytes) {}
    bool Read(std::uintptr_t addr, void* out, std::size_t size) const override {
        if (addr > bytes_.size() || size > bytes_.size() - addr) return false;
        std::memcpy(out, bytes_.data() + addr, size);
        return true;
    }

private:
    const std::vector<std::uint8_t>& bytes_;
};

bool IsObject(const std::string& type) {
    return type == "ObjectProperty" || type == "ClassProperty" || type == "ComponentProperty" ||
           type == "InterfaceProperty";
}

}  // namespace

void CheckPath(const ue::Path& path) {
    if (path.anyRoot)
        throw std::invalid_argument("path '" + path.text + "': UE3 has no root by class; start from a named root");
    for (const ue::Path::Segment& seg : path.segments)
        if (seg.step == ue::Path::Segment::Step::Holder || seg.step == ue::Path::Segment::Step::Owned)
            throw std::invalid_argument("path '" + path.text + "': UE3 does not search for objects by class");
}

namespace {

void CheckProfilePath(const ue::Path& path, bool canCall, const std::string& source) {
    bool root = false;
    for (const char* r : kRoots) root = root || path.root == r;
    try {
        CheckPath(path);
    } catch (const std::invalid_argument& e) {
        throw std::runtime_error("profile " + source + ": " + e.what());
    }
    if (!root)
        throw std::runtime_error("profile " + source + ": path '" + path.text + "' starts from '" + path.root +
                                 "', which UE3 does not have");
    if (canCall) return;
    for (const ue::Path::Segment& seg : path.segments)
        if (seg.step == ue::Path::Segment::Step::Call)
            throw std::runtime_error("profile " + source + ": path '" + path.text +
                                     "' calls a function, and this build's ProcessEvent was not found");
}

}  // namespace

ue::Path Holder(const ue::Path& path) {
    ue::Path on = path;
    on.segments.pop_back();
    // The last dot outside a call's parentheses or a {a|b} choice.
    int depth = 0;
    std::size_t cut = 0;
    for (std::size_t i = on.text.size(); i-- > 0 && !cut;) {
        const char c = on.text[i];
        if (c == ')' || c == '}') ++depth;
        else if (c == '(' || c == '{') --depth;
        else if (c == '.' && depth == 0) cut = i;
    }
    on.text = on.text.substr(0, cut);
    return on;
}

bool TracesAim(const profile::Reticle& r) { return r.draw || r.eased || r.gfxMovie || !r.invoke.empty() || !r.native.empty(); }

Untraced WithoutLineCheck(const profile::Profile& p, const std::string& why) {
    Untraced out;
    if (p.collision.enabled) out.collision = "the engine's line check was not found, so a lean can go through walls: " + why;
    if (p.reticle && TracesAim(*p.reticle)) out.crosshair = "the engine's line check, which the aim is traced with, was not found: " + why;
    return out;
}

void CheckProfile(const profile::Profile& p, bool canCall) {
    if (p.playerActor)
        throw std::runtime_error("profile " + p.source + ": [player] actor is UE4's and UE5's; a UE3 player is its Pawn");
    if (p.reticle) {
        const profile::Reticle& r = *p.reticle;
        if (r.height)
            throw std::runtime_error("profile " + p.source + ": [reticle] height is UE4's and UE5's");
        if (!r.movies.empty())
            throw std::runtime_error("profile " + p.source +
                                     ": [reticle] movie moves a UE4 ScaleformUI movie's viewport; UE3's Scaleform "
                                     "crosshair is named with widget");
        if (r.draw) {
            if (!canCall)
                throw std::runtime_error("profile " + p.source +
                                         ": [reticle] moves the crosshair for the length of its draw event, and this "
                                         "build's ProcessEvent was not found");
            CheckProfilePath(*r.draw, canCall, p.source);
            for (const ue::Path& path : r.positions) CheckProfilePath(path, canCall, p.source);
            for (const ue::Path& path : r.halves) CheckProfilePath(path, canCall, p.source);
            for (const ue::Path& path : r.screenPaths) CheckProfilePath(path, canCall, p.source);
        } else if (r.eased) {
            CheckProfilePath(*r.eased, canCall, p.source);
            CheckProfilePath(*r.easedToward, canCall, p.source);
            for (const ue::Path& path : r.screenPaths) CheckProfilePath(path, canCall, p.source);
            for (const ue::Path& path : r.screenInset) CheckProfilePath(path, canCall, p.source);
        } else if (r.gfxMovie) {
            if (!canCall)
                throw std::runtime_error("profile " + p.source +
                                         ": [reticle] gfx_movie moves the clip through ProcessEvent, and this build's "
                                         "was not found");
            CheckProfilePath(*r.gfxMovie, canCall, p.source);
            CheckProfilePath(*r.gfxClip, canCall, p.source);
            if (r.gfxClipIndex) CheckProfilePath(*r.gfxClipIndex, canCall, p.source);
            for (const ue::Path& path : r.gfxScale) CheckProfilePath(path, canCall, p.source);
            if (r.markers) CheckProfilePath(*r.markers, canCall, p.source);
        } else if (r.script) {
            // Any build: the crosshair's own script moves it through ProcessEvent.
            if (!canCall)
                throw std::runtime_error("profile " + p.source +
                                         ": [reticle] script moves the crosshair through ProcessEvent, and this "
                                         "build's was not found");
            if (!r.names.empty() || !r.holder.empty() || !r.property.empty() || !r.within.empty())
                throw std::runtime_error("profile " + p.source +
                                         ": UE3's [reticle] script takes widget, the GFxObject classes that wrap the "
                                         "crosshair, or object, the path to the one that is, and nothing else");
            if (r.object) CheckProfilePath(*r.object, canCall, p.source);
        } else if (r.canvas) {
            // Nothing to check: the canvas's DeProject is found in the code.
        } else if (!r.native.empty()) {
#if !defined(_WIN64)
            throw std::runtime_error("profile " + p.source +
                                     ": UE3's [reticle] native, a crosshair placed by a native function found by a "
                                     "string it names, is found in 64-bit UE3 builds only");
#endif
        } else if (!r.invoke.empty()) {
#if defined(_WIN64)
            throw std::runtime_error("profile " + p.source +
                                     ": UE3's [reticle] invoke, a crosshair placed through the game's Flash, is found "
                                     "in 32-bit UE3 builds only");
#endif
        } else {
#if defined(_WIN64)
            throw std::runtime_error("profile " + p.source +
                                     ": UE3's [reticle] takes draw, positions and screen, eased, or gfx_movie, here; widget, a "
                                     "Scaleform crosshair, is found in 32-bit UE3 builds only");
#else
            if (r.widgets.empty() || !r.names.empty() || !r.holder.empty() || !r.property.empty() || !r.within.empty())
                throw std::runtime_error("profile " + p.source +
                                         ": UE3's [reticle] takes widget, the GFxObject classes that wrap the crosshair, "
                                         "or draw, positions and screen, or eased, and nothing else");
#endif
        }
    }
    if (!p.cursorUnless.empty())
        throw std::runtime_error("profile " + p.source + ": UE3 has no cursor gate for cursor_unless to stand aside from");
    if (!p.stereo.flatWhile.empty())
        throw std::runtime_error("profile " + p.source + ": [stereo] flat_while is taken in UE4 and UE5 only");
    if (!p.stereo.flatUntilPlay.empty())
        throw std::runtime_error("profile " + p.source + ": [stereo] flat_until_play is taken in UE4 and UE5 only");
    if (!p.stereo.without.empty())
        throw std::runtime_error("profile " + p.source + ": [stereo] without is taken in UE4 and UE5 only");
    if (p.held) throw std::runtime_error("profile " + p.source + ": [held] is taken in UE4 and UE5 only");
    if (p.aimPoint) throw std::runtime_error("profile " + p.source + ": [aim_point] is taken in UE4 and UE5 only");
    if (p.stereo.engineLens) throw std::runtime_error("profile " + p.source + ": [stereo] engine_lens is taken in UE4 and UE5 only");
    if (p.stereo.clientViewport) throw std::runtime_error("profile " + p.source + ": [stereo] client_viewport is taken in UE4 and UE5 only");
    if (!p.stereo.engineLimits.empty())
        throw std::runtime_error("profile " + p.source + ": [stereo] engine_limits is taken in UE4 and UE5 only");
    for (const ue::Path& path : p.vr.glass) CheckProfilePath(path, canCall, p.source);
    if (!p.vr.ownScope.empty()) throw std::runtime_error("profile " + p.source + ": [vr] own_scope is taken in UE4 and UE5 only");
    if (!p.vr.flatWhile.empty())
        throw std::runtime_error("profile " + p.source + ": [vr] flat_while is taken in UE4 and UE5 only");
    if (p.vr.crosshair || p.vr.marksBeforeDraw || !p.vr.marksLate.empty() || !p.vr.marksBy.empty() || p.vr.cullsBeforeDraw || p.vr.aimMark || !p.vr.hands.empty())
        throw std::runtime_error("profile " + p.source + ": [vr] crosshair, marks_before_draw, marks_late, marks_by, culls_before_draw, aim_mark and hands are taken in UE4 and UE5 only");
    if (!p.cursorGate || !p.viewTargetGate)
        throw std::runtime_error("profile " + p.source + ": [gates] cursor and view_target are UE4's and UE5's engine "
                                 "gates; UE3 has paused alone");
    if (p.worldSpaceYaw)
        throw std::runtime_error("profile " + p.source + ": [view] yaw_mode is not taken on UE3, where the yaw mode is "
                                 "the player's setting");
    for (const std::string& name : p.modules)
        if (name != profile::kSpeedBlur) throw std::runtime_error("profile " + p.source + ": [[module]] " + name + " is code for a UE4 or UE5 game");
    // A light is placed through ForceUpdateComponents and a head's bone found
    // through GetBoneQuaternion, both script natives called through ProcessEvent.
    if (!p.follows.empty() && !canCall)
        throw std::runtime_error("profile " + p.source + ": [[follow]] places its light through ProcessEvent, and this build's was not found");
    for (const profile::Follow& f : p.follows) {
        if (f.framed)
            throw std::runtime_error("profile " + p.source + ": [[follow]] framed is UE4's and UE5's, where GameFov is "
                                     "drawn; UE3 keeps the game's FOV");
        CheckProfilePath(f.component, canCall, p.source);
    }
    if (p.head) {
        if (!canCall)
            throw std::runtime_error("profile " + p.source + ": [head] reads its bone through ProcessEvent, and this build's was not found");
        if (!p.head->neck.empty() || p.head->neckShare != head_bones::kNeckShare)
            throw std::runtime_error("profile " + p.source + ": UE3's [head] turns what hangs from the head bone, and has no neck to share the turn with");
        if (!p.head->camera)
            throw std::runtime_error("profile " + p.source + ": UE3's [head] turns the view too, so camera = false cannot apply");
        if (p.head->viewCarries)
            throw std::runtime_error("profile " + p.source + ": [head] view_carries is UE4's and UE5's; UE3's view has no free-look rotation to take off");
        if (!p.head->pieces.empty())
            throw std::runtime_error("profile " + p.source + ": [head] pieces is UE4's and UE5's");
        if (p.head->online)
            throw std::runtime_error("profile " + p.source + ": UE3's [head] has no online relay");
        CheckProfilePath(p.head->mesh, canCall, p.source);
    }
    if (p.hudProjection) {
#if !defined(_WIN64)
        throw std::runtime_error("profile " + p.source + ": [hud_projection] finds the camera's Update method by reading "
                                 "64-bit code, and this is a 32-bit game");
#endif
        if (p.firstPerson)
            throw std::runtime_error("profile " + p.source + ": [hud_projection] turns the matrix the game's camera "
                                     "built, and [first_person] moves the view to an eye that camera does not use");
        CheckProfilePath(p.hudProjection->camera, canCall, p.source);
    }
    if (p.weaponViewFov)
        throw std::runtime_error("profile " + p.source + ": [weapon] view_fov_collection is UE4's and UE5's; UE3 has no material parameter collections");
    // The weapon's parts are placed through the owner's ForceUpdateComponents.
    if (p.weapon) {
        if (!canCall)
            throw std::runtime_error("profile " + p.source + ": [weapon] places its parts through ProcessEvent, and this build's was not found");
        if (!p.weapon->fov)
            throw std::runtime_error("profile " + p.source + ": [weapon] fov_parameter is UE4's and UE5's; UE3 names "
                                     "the path to the weapon's FOV in fov");
        if (!p.weapon->viewBone.empty() || !p.weapon->turnBone.empty())
            throw std::runtime_error("profile " + p.source + ": [weapon] view_bone and turn_bone are UE4's and UE5's; UE3 moves its "
                                     "weapon parts, not their bones");
        for (const ue::Path& path : p.weapon->parts) CheckProfilePath(path, canCall, p.source);
        CheckProfilePath(*p.weapon->fov, canCall, p.source);
        if (p.weapon->fovScale) CheckProfilePath(*p.weapon->fovScale, canCall, p.source);
    }
    // The eye is placed and the head hidden through script natives called
    // through ProcessEvent; the view keeps the game's FOV and near clip.
    if (p.firstPerson) {
        if (!canCall)
            throw std::runtime_error("profile " + p.source + ": [first_person] places the eye through ProcessEvent, and this build's was not found");
        if (p.firstPerson->aimByCameraView)
            throw std::runtime_error("profile " + p.source + ": [first_person] aim_by_camera_view is UE4's and UE5's");
        if (!p.firstPerson->spareBone.empty())
            throw std::runtime_error("profile " + p.source + ": [first_person] spare_bone is UE4's");
        if (p.firstPerson->keepOffWalls)
            throw std::runtime_error("profile " + p.source + ": [first_person] keep_off_walls is taken in UE4 and UE5 only");
        if (p.firstPerson->fov > 0)
            throw std::runtime_error("profile " + p.source + ": [first_person] fov is not taken on UE3, where the eye keeps the game's FOV");
        if (p.firstPerson->facing != profile::FirstPerson::Facing::Control)
            throw std::runtime_error("profile " + p.source + ": [first_person] facing is not taken on UE3, where the eye faces the controller");
        if (p.firstPerson->nearClipM != profile::FirstPerson{}.nearClipM)
            throw std::runtime_error("profile " + p.source + ": [first_person] near_clip_m is not taken on UE3, where the eye keeps the engine's near clip");
        CheckProfilePath(p.firstPerson->body, canCall, p.source);
        for (const ue::Path& path : p.firstPerson->hideComponents) CheckProfilePath(path, canCall, p.source);
        for (const auto& w : p.firstPerson->faceView) CheckProfilePath(w.path, canCall, p.source);
        for (const ue::Path& path : p.firstPerson->faceViewUnless) CheckProfilePath(path, canCall, p.source);
    }
    if (p.collision.line)
        throw std::runtime_error("profile " + p.source + ": [collision] line_function is UE4's and UE5's; UE3 takes the engine's line check");
    if (p.collision.channel != 0 || p.collision.complex)
        throw std::runtime_error("profile " + p.source +
                                 ": [collision] channel and complex are UE4's and UE5's; UE3 takes trace_flags");
    if (p.zoom.base)
        throw std::runtime_error("profile " + p.source +
                                 ": UE3 reads the FOV a frame is drawn at, not the game's setting, so [zoom] base "
                                 "cannot apply");
    if (p.ads)
        for (const ue::Path& path : p.ads->aiming) CheckProfilePath(path, canCall, p.source);
    for (const profile::Gate& gate : p.gates) {
        if (gate.kind == profile::Gate::Kind::ViewNear)
            throw std::runtime_error("profile " + p.source + ": a view_near gate is not read on UE3");
        CheckProfilePath(gate.path, canCall, p.source);
        for (const ue::Path& path : gate.unless) CheckProfilePath(path, canCall, p.source);
        for (const ue::Path& path : gate.unlessAny) CheckProfilePath(path, canCall, p.source);
    }
}

std::optional<Property> PathReader::Find(std::uintptr_t type, const ue::Path::Segment& seg) {
    // A typed name takes the first property of the name only if it is of that type.
    for (const std::string& name : seg.names)
        if (auto p = refl_.FindProperty(type, name); p && (seg.type.empty() || p->type == seg.type)) return p;
    return std::nullopt;
}

std::uintptr_t PathReader::Function(std::uintptr_t cls, const std::string& name, std::string& why) {
    const auto key = std::make_pair(cls, name);
    // Kept while the class is the one at its address: a map's classes, and their functions, go with the map.
    const std::int32_t index = refl_.Mem().Or0<std::int32_t>(cls + refl_.Offsets().objectIndex);
    auto it = functions_.find(key);
    if (it != functions_.end() && (it->second.index != index || refl_.Object(index) != cls)) {
        functions_.erase(it);
        it = functions_.end();
    }
    if (it == functions_.end()) {
        std::string reason;
        const std::uintptr_t fn = refl_.FindCallable(cls, name, reason);
        it = functions_.emplace(key, Found{index, fn, reason}).first;
    }
    if (!it->second.fn) why = it->second.why;
    return it->second.fn;
}

std::optional<ue::Value> PathReader::ReadProperty(const Property& p, const cameraunlock::memory::Memory& values, std::uintptr_t at,
                                                  std::string& why) const {
    ue::Value v;
    bool ok = true;
    if (p.type == "BoolProperty") {
        const auto mask = refl_.BoolMask(p);
        if (!mask) {
            why = "the bool's mask is not a single bit";
            return std::nullopt;
        }
        std::uint32_t word = 0;
        ok = values.Get(at, word);
        v.kind = ue::Value::Kind::Bool;
        v.i = (word & *mask) != 0;
    } else if (p.type == "ByteProperty") {
        std::uint8_t b = 0;
        ok = values.Get(at, b);
        v.i = b;
    } else if (p.type == "IntProperty" || p.type == "NameProperty") {
        std::int32_t i = 0;
        ok = values.Get(at, i);
        v.i = i;
    } else if (p.type == "FloatProperty") {
        float f = 0;
        ok = values.Get(at, f);
        v.kind = ue::Value::Kind::Real;
        v.real = f;
    } else if (IsObject(p.type)) {
        ok = values.Get(at, v.object);
        v.kind = ue::Value::Kind::Object;
    } else if (p.type == "ArrayProperty" || p.type == "StrProperty") {
        std::int32_t count = 0;
        ok = values.Get(at + sizeof(std::uintptr_t), count);
        v.i = count;
    } else {
        why = "a " + p.type + " is not a value";
        return std::nullopt;
    }
    if (!ok) {
        why = "the value does not read";
        return std::nullopt;
    }
    return v;
}

std::optional<ue::Value> PathReader::Read(const ue::Path& path, std::uintptr_t root, std::string& why, bool* missing) {
    return Walk(path, root, why, missing, nullptr);
}

std::optional<ue::Value> PathReader::Write(const ue::Path& path, std::uintptr_t root, double value, std::string& why) {
    if (path.segments.empty()) {
        why = "path '" + path.text + "' names no property to write";
        return std::nullopt;
    }
    return Walk(path, root, why, nullptr, &value);
}

bool PathReader::Put(const Property& p, std::uintptr_t at, double value, std::string& why) const {
    std::uint32_t probe = 0;
    if (!refl_.Mem().Read(at, &probe, p.type == "ByteProperty" ? 1 : 4)) {
        why = "its memory does not read";
        return false;
    }
    if (p.type == "BoolProperty") {
        const std::optional<std::uint32_t> mask = refl_.BoolMask(p);
        if (!mask) {
            why = "its bit is not known";
            return false;
        }
        const std::uint32_t bits = value != 0 ? (probe | *mask) : (probe & ~*mask);
        store_(at, &bits, sizeof bits);
    } else if (p.type == "ByteProperty") {
        if (!(value >= 0 && value <= 255) || value != std::floor(value)) {
            why = "a byte takes a whole number from 0 to 255, not " + std::to_string(value);
            return false;
        }
        const auto b = static_cast<std::uint8_t>(value);
        store_(at, &b, sizeof b);
    } else if (p.type == "IntProperty") {
        if (!(value >= INT32_MIN && value <= INT32_MAX) || value != std::floor(value)) {
            why = "an int takes a whole 32-bit number, not " + std::to_string(value);
            return false;
        }
        const auto n = static_cast<std::int32_t>(value);
        store_(at, &n, sizeof n);
    } else if (p.type == "FloatProperty") {
        const auto f = static_cast<float>(value);
        store_(at, &f, sizeof f);
    } else {
        why = "a " + p.type + " is not written";
        return false;
    }
    return true;
}

std::optional<ue::Value> PathReader::Walk(const ue::Path& path, std::uintptr_t root, std::string& why, bool* missing,
                                          const double* write) {
    if (missing) *missing = false;
    if (!root) {
        why = path.root + " is null";
        return std::nullopt;
    }
    if (path.segments.empty()) {
        // A bare root is the object itself, for a class gate on the
        // controller: "controller" with forbid = ["*_Menu*"].
        ue::Value v;
        v.kind = ue::Value::Kind::Object;
        v.object = root;
        return v;
    }
    const cameraunlock::memory::Memory& mem = refl_.Mem();
    std::uintptr_t object = root, container = root, type = refl_.Class(root);
    bool inStruct = false;
    std::string walked = path.root;
    for (std::size_t i = 0; i < path.segments.size(); ++i) {
        const ue::Path::Segment& seg = path.segments[i];
        const bool last = i + 1 == path.segments.size();
        std::optional<ue::Value> value;
        if (seg.step == ue::Path::Segment::Step::Call) {
            if (write) {
                why = walked + ": " + seg.names[0] + "() is a call, and a written path does not call";
                return std::nullopt;
            }
            if (inStruct) {
                why = walked + " is a struct, not an object to call " + seg.names[0] + " on";
                return std::nullopt;
            }
            const std::uintptr_t fn = Function(type, seg.names[0], why);
            if (!fn) {
                if (missing) *missing = true;
                return std::nullopt;
            }
            const std::string param = seg.out.empty() ? "ReturnValue" : seg.out;
            const auto p = refl_.FindProperty(fn, param);
            if (!p) {
                if (missing) *missing = true;
                why = seg.names[0] + " has no parameter " + param;
                return std::nullopt;
            }
            std::vector<std::uint8_t> params(static_cast<std::size_t>(refl_.PropertiesSize(fn)) + 16, 0);
            invoke_(object, fn, params.data());
            const Block block(params);
            value = ReadProperty(*p, block, static_cast<std::uintptr_t>(p->offset), why);
            if (!value) return std::nullopt;
        } else {
            const auto p = Find(type, seg);
            if (!p) {
                if (missing) *missing = true;
                why = refl_.Name(type) + " has no property " + seg.names[0];
                return std::nullopt;
            }
            std::uintptr_t at = container + static_cast<std::uintptr_t>(p->offset);
            Property element = *p;
            if (seg.index >= 0) {
                // A TArray is {data, count, max}; its Inner property says what each element is.
                if (p->type != "ArrayProperty") {
                    why = walked + "." + seg.names[0] + " is a " + p->type + ", not an array to index";
                    return std::nullopt;
                }
                const std::uintptr_t inner = refl_.Extra(*p);
                const std::uintptr_t data = mem.Ptr(at);
                const std::int32_t count = mem.Or0<std::int32_t>(at + sizeof(std::uintptr_t));
                if (!inner || seg.index >= count || !data) {
                    why = walked + "." + seg.names[0] + " has " + std::to_string(count) + " elements, so no [" +
                          std::to_string(seg.index) + "]";
                    return std::nullopt;
                }
                element.at = inner;
                element.type = refl_.ClassName(inner);
                element.offset = 0;
                element.elementSize = refl_.Size(inner + refl_.Offsets().elementSize);
                element.arrayDim = 1;
                if (element.elementSize <= 0) {
                    why = walked + "." + seg.names[0] + "'s elements have no size";
                    return std::nullopt;
                }
                at = data + static_cast<std::uintptr_t>(seg.index) * static_cast<std::uintptr_t>(element.elementSize);
            }
            const std::string named = seg.names[0] + (seg.index >= 0 ? "[" + std::to_string(seg.index) + "]" : "");
            if (!last && element.type == "StructProperty") {
                container = at;
                type = refl_.Extra(element);
                inStruct = true;
                walked += "." + named;
                continue;
            }
            if (last && write && !Put(element, at, *write, why)) {
                why = walked + "." + named + ": " + why;
                return std::nullopt;
            }
            value = ReadProperty(element, mem, at, why);
            if (!value) {
                why = walked + "." + named + ": " + why;
                return std::nullopt;
            }
        }
        walked += "." + seg.names[0] + (seg.step == ue::Path::Segment::Step::Call ? "()" : "") +
                  (seg.index >= 0 ? "[" + std::to_string(seg.index) + "]" : "");
        if (last) return value;
        if (value->kind != ue::Value::Kind::Object) {
            why = walked + " is not an object";
            return std::nullopt;
        }
        if (!value->object) {
            why = walked + " is null";
            return std::nullopt;
        }
        object = container = value->object;
        type = refl_.Class(object);
        inStruct = false;
    }
    why = "path '" + path.text + "' names no property";
    return std::nullopt;
}

std::uintptr_t FindEngine(const Reflection& refl) {
    for (std::int32_t i = 0, n = refl.ObjectCount(); i < n; ++i) {
        const std::uintptr_t obj = refl.Object(i);
        if (!obj || !refl.IsA(obj, "GameEngine") || refl.Name(obj).rfind("Default__", 0) == 0) continue;
        const auto players = refl.FindProperty(refl.Class(obj), "GamePlayers");
        if (players && players->type == "ArrayProperty") return obj;
    }
    return 0;
}

int LocalPlayerOf(const Reflection& refl, std::uintptr_t engine, std::uintptr_t controller, int maxPlayers) {
    const cameraunlock::memory::Memory& mem = refl.Mem();
    const auto player = refl.FindProperty(refl.Class(controller), "Player");
    const auto players = engine ? refl.FindProperty(refl.Class(engine), "GamePlayers") : std::nullopt;
    if (!player || player->type != "ObjectProperty" || !players || players->type != "ArrayProperty")
        return kPlayerUnread;
    const std::uintptr_t local = mem.Ptr(controller + static_cast<std::uintptr_t>(player->offset));
    const std::uintptr_t data = mem.Ptr(engine + static_cast<std::uintptr_t>(players->offset));
    const std::int32_t count = mem.Or0<std::int32_t>(engine + static_cast<std::uintptr_t>(players->offset) + sizeof(std::uintptr_t));
    if (!local || !data || count <= 0) return kPlayerUnread;
    for (std::int32_t i = 0; i < count && i < maxPlayers; ++i)
        if (mem.Ptr(data + sizeof(std::uintptr_t) * static_cast<std::uintptr_t>(i)) == local) return i;
    return -1;
}

}  // namespace uht::ue3
