// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "game.h"

#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <cstring>

#include <cameraunlock/logging/file_log.h>

namespace uht::odyssey::game {
namespace {

std::uintptr_t g_base = 0;
cameraunlock::memory::pe::Section g_text;

bool Finite(const float* v, int n) {
    for (int i = 0; i < n; ++i)
        if (!std::isfinite(v[i])) return false;
    return true;
}

}  // namespace

void Init(std::uintptr_t imageBase, const cameraunlock::memory::pe::Section& text) {
    g_base = imageBase;
    g_text = text;
}
std::uintptr_t At(std::uint32_t rva) { return g_base + rva; }
bool InCode(std::uintptr_t fn) { return fn > g_base && g_text.Contains(fn - g_base); }

std::uintptr_t ClientInternal(const found::Client& c) {
    const std::uintptr_t manager = Read<std::uintptr_t>(At(c.manager)).value_or(0);
    const std::uintptr_t client = Read<std::uintptr_t>(manager + c.client).value_or(0);
    return Read<std::uintptr_t>(client + c.internal).value_or(0);
}

std::optional<int> InputClass(const found::Client& c) {
    const std::uintptr_t internal = ClientInternal(c);
    if (!internal) return std::nullopt;
    return Read<int>(internal + c.inputClass);
}

std::optional<CameraFields> ReadCamera(const found::Camera& c, std::uintptr_t camera) {
    float position[3], orientation[4], fov, nearPlane;
    if (!cameraunlock::memory::SafeCopy(position, camera + c.position, sizeof position) || !cameraunlock::memory::SafeCopy(orientation, camera + c.orientation, sizeof orientation) ||
        !cameraunlock::memory::SafeCopy(&fov, camera + c.fov, sizeof fov) || !cameraunlock::memory::SafeCopy(&nearPlane, camera + c.nearPlane, sizeof nearPlane))
        return std::nullopt;
    if (!Finite(position, 3) || !Finite(orientation, 4) || !std::isfinite(fov) || !std::isfinite(nearPlane)) return std::nullopt;
    CameraFields f;
    f.position = {position[0], position[1], position[2]};
    f.orientation = {orientation[0], orientation[1], orientation[2], orientation[3]};
    f.fov = fov;
    f.nearPlane = nearPlane;
    return f;
}

void WritePose(const found::Camera& c, std::uintptr_t camera, const V3& position, const Quat& orientation) {
    float* p = reinterpret_cast<float*>(camera + c.position);
    p[0] = static_cast<float>(position.x);
    p[1] = static_cast<float>(position.y);
    p[2] = static_cast<float>(position.z);
    float* q = reinterpret_cast<float*>(camera + c.orientation);
    q[0] = static_cast<float>(orientation.w);
    q[1] = static_cast<float>(orientation.x);
    q[2] = static_cast<float>(orientation.y);
    q[3] = static_cast<float>(orientation.z);
}

void WriteLens(const found::Camera& c, std::uintptr_t camera, double fov, double nearPlane) {
    *reinterpret_cast<float*>(camera + c.fov) = static_cast<float>(fov);
    *reinterpret_cast<float*>(camera + c.nearPlane) = static_cast<float>(nearPlane);
}

namespace {

struct Point {
    float x, y, z;
};
using RayFn = int(__thiscall*)(void* scene, Point start, Point end, Point* hit, void* result);
using NodeFn = int(__thiscall*)(void* model, const char* name, float* position, float* orientation);

}  // namespace

std::uintptr_t FollowedModel(const found::Look& l, std::uintptr_t camera) {
    const std::uintptr_t mode = Read<std::uintptr_t>(camera + l.modeInCamera).value_or(0);
    if (!mode || Read<std::uintptr_t>(mode + l.cameraInMode).value_or(0) != camera + 4) return 0;
    return Read<std::uintptr_t>(mode + l.modelInMode).value_or(0);
}

std::optional<Node> NodeOf(const found::Look& l, std::uintptr_t model, const char* name) {
    const std::uintptr_t vtable = Read<std::uintptr_t>(model).value_or(0);
    const std::uintptr_t fn = Read<std::uintptr_t>(vtable + l.node).value_or(0);
    if (!InCode(fn)) return std::nullopt;
    float position[3] = {}, orientation[4] = {};
    if (!reinterpret_cast<NodeFn>(fn)(reinterpret_cast<void*>(model), name, position, orientation)) return std::nullopt;
    if (!Finite(position, 3) || !Finite(orientation, 4)) return std::nullopt;
    return Node{{position[0], position[1], position[2]}, {orientation[0], orientation[1], orientation[2], orientation[3]}};
}

std::optional<V3> FreeLookNode(const found::Look& l, std::uintptr_t camera) {
    const std::uintptr_t model = FollowedModel(l, camera);
    if (!model) return std::nullopt;
    const std::optional<Node> node = NodeOf(l, model, "FreeLookHook");
    if (!node) return std::nullopt;
    return node->at;
}

RayResult Ray(const found::Camera& c, std::uintptr_t scene, const V3& a, const V3& b) {
    const std::uintptr_t vtable = Read<std::uintptr_t>(scene).value_or(0);
    const std::uintptr_t fn = Read<std::uintptr_t>(vtable + c.ray).value_or(0);
    if (!InCode(fn)) return {};
    Point hit{};
    const Point from{static_cast<float>(a.x), static_cast<float>(a.y), static_cast<float>(a.z)};
    const Point to{static_cast<float>(b.x), static_cast<float>(b.y), static_cast<float>(b.z)};
    // No result of our own, as the game's own callers that read the outcome
    // at once do (the query resets its shared result, 0x7B93A8 in Steam
    // build 4143502, on entry and every reader reads it inside the function
    // that ran the query), so a query between theirs changes nothing they read.
    // A result of ours would register itself with what it hit and be written
    // to after we return.
    const int met = reinterpret_cast<RayFn>(fn)(reinterpret_cast<void*>(scene), from, to, &hit, nullptr);
    if (!met) return {true, std::nullopt, 0};
    return {true, V3{hit.x, hit.y, hit.z}, met};
}

namespace {

// Far above the 174 models the Endar Spire's start held in rig run k12, so a
// count read off a scene being let go is not walked.
constexpr int kMostModels = 4096;

// The field a model's owner type getter returns, when the getter is
// `mov eax, [ecx + field]; ret`, as the door's, the placeable's and the
// creature's are in Steam build 4143502.
std::optional<std::uint32_t> TypeField(std::uintptr_t getter) {
    std::uint8_t code[7];
    if (!InCode(getter) || !cameraunlock::memory::SafeCopy(code, getter, sizeof code) || code[0] != 0x8B || code[1] != 0x81 || code[6] != 0xC3)
        return std::nullopt;
    std::uint32_t field;
    std::memcpy(&field, code + 2, sizeof field);
    return field;
}

}  // namespace

void Solids(const found::Solids& s, std::uintptr_t scene, SolidsRead& out) {
    out.answered = false;
    out.boxes.clear();
    out.undecoded = 0;
    const std::optional<std::uintptr_t> list = Read<std::uintptr_t>(scene + s.models);
    const std::optional<int> count = Read<int>(scene + s.count);
    if (!list || !count || *count < 0 || *count > kMostModels || (*count > 0 && !*list)) return;
    std::uintptr_t lastGetter = 0;
    std::optional<std::uint32_t> field;
    for (int i = 0; i < *count; ++i) {
        // A list entry or a vtable that does not read is a scene being let go.
        const std::optional<std::uintptr_t> model = Read<std::uintptr_t>(*list + 4 * static_cast<std::uintptr_t>(i));
        const std::optional<std::uintptr_t> vtable = model ? Read<std::uintptr_t>(*model) : std::nullopt;
        const std::optional<std::uintptr_t> getter = vtable ? Read<std::uintptr_t>(*vtable + s.ownerType) : std::nullopt;
        if (!getter) {
            out.boxes.clear();
            out.undecoded = 0;
            return;
        }
        if (*getter != lastGetter) {
            lastGetter = *getter;
            field = TypeField(*getter);
        }
        if (!field) {
            out.undecoded = *getter;
            continue;
        }
        const int type = Read<int>(*model + *field).value_or(0);
        // Creatures are left out: the player's own body is one.
        if (type != s.types.placeable && type != s.types.door) continue;
        float place[3], turn[4], low[3], high[3];
        if (!cameraunlock::memory::SafeCopy(place, *model + s.position, sizeof place) || !cameraunlock::memory::SafeCopy(turn, *model + s.orientation, sizeof turn) ||
            !cameraunlock::memory::SafeCopy(low, *model + s.boxMin, sizeof low) || !cameraunlock::memory::SafeCopy(high, *model + s.boxMax, sizeof high))
            continue;
        if (const std::optional<TurnedBox> box = BoxOf(place, turn, low, high)) out.boxes.push_back({*box, type == s.types.door});
    }
    out.answered = true;
}

namespace {

// The look-at's target: a node of our own that answers with the point the
// head should face. The controller asks it nothing else (its update reads
// only the world-point virtual, and its constructor, stop and destructor do
// not touch it), and it lives as long as the game.
struct TargetNode {
    const void* const* vtable;
};
// The bone the game turns when appearance.2da names none, as it names none
// for any appearance (its HEADBONE column is empty, read 2026-11-12).
constexpr const char* kHeadBone = "hturn_g";
float g_target[3] = {};
// The head LookAt last turned.
std::uintptr_t g_model = 0;

void __fastcall TargetWorld(void*, void*, float* position, float*) {
    position[0] = g_target[0];
    position[1] = g_target[1];
    position[2] = g_target[2];
}

void* g_targetVtable[found::Head::kMostNodeSlots] = {};
TargetNode g_targetNode{g_targetVtable};

using LookAtFn = std::uintptr_t(__thiscall*)(void* model, void* target, const char* targetNode, const char* ownBone, float arcAcross,
                                             float arcUpDown, float rate, float reach);
using StopFn = void(__thiscall*)(void* model);

// The head's look-at is one built here, not yet stopped.
bool Ours(const found::Head& h, std::uintptr_t model) {
    const std::uintptr_t controller = Read<std::uintptr_t>(model + h.controllerInModel).value_or(0);
    return controller && Read<std::uintptr_t>(controller + h.targetInController).value_or(0) == reinterpret_cast<std::uintptr_t>(&g_targetNode) &&
           Read<std::uint8_t>(controller + h.stoppedInController).value_or(1) == 0;
}

// The model and the models attached to it: a creature's head is a model of
// its own hung off its body, and only the head holds the bone (in rig run k7
// the followed body "body47" had no controller in a conversation while the
// head "head12" attached to it had the game's).
// The models attached to `model`; false when the list does not read.
bool Attached(const found::Head& h, std::uintptr_t model, std::vector<std::uintptr_t>& out) {
    // A creature carries a head and what it holds; more is a list that did not read right.
    constexpr int kMostAttached = 64;
    const std::optional<int> count = Read<int>(model + h.childCount);
    const std::optional<std::uintptr_t> attached = Read<std::uintptr_t>(model + h.children);
    if (!count || !attached || *count < 0 || *count > kMostAttached || (*count > 0 && !*attached)) return false;
    for (int i = 0; i < *count; ++i) {
        const std::optional<std::uintptr_t> child = Read<std::uintptr_t>(*attached + 4 * static_cast<std::uintptr_t>(i));
        if (!child) return false;
        if (*child) out.push_back(*child);
    }
    return true;
}

template <class Pick>
std::uintptr_t ModelOrAttached(const found::Head& h, std::uintptr_t model, Pick pick) {
    if (pick(model)) return model;
    std::vector<std::uintptr_t> attached;
    if (!Attached(h, model, attached)) return 0;
    for (const std::uintptr_t child : attached)
        if (pick(child)) return child;
    return 0;
}

}  // namespace

std::string LookAt(const found::Head& h, const found::Look& l, std::uintptr_t body, const V3& point, double arcAcross, double arcUpDown) {
    g_target[0] = static_cast<float>(point.x);
    g_target[1] = static_cast<float>(point.y);
    g_target[2] = static_cast<float>(point.z);
    if (const std::uintptr_t ours = ModelOrAttached(h, body, [&](std::uintptr_t m) { return Ours(h, m); })) {
        // Back on a head that still had ours (the party leader changed back):
        // the one turned since is stopped, so it does not follow this view.
        if (ours != g_model && !StopLooking(h)) return "the head look-at's stop is not in the exe's code";
        g_model = ours;
        return {};
    }
    // Ours on another model (the party leader changed) is stopped first.
    if (!StopLooking(h)) return "the head look-at's stop is not in the exe's code";
    const std::uintptr_t model = ModelOrAttached(h, body, [&](std::uintptr_t m) {
        const std::uintptr_t vtable = Read<std::uintptr_t>(m).value_or(0);
        return vtable && Read<std::uintptr_t>(vtable + h.lookAt).value_or(0) == At(h.builder) && NodeOf(l, m, kHeadBone).has_value();
    });
    if (!model)
        return "neither the player's model nor one attached to it (or its attached models did not read) has the head look-at and the " +
               std::string(kHeadBone) + " bone";
    g_targetVtable[h.nodeWorld / 4] = reinterpret_cast<void*>(&TargetWorld);
    // The look-at deletes the one on the head (the game keeps its own there
    // in play: rig run k9 found head12's, reach 10 m, toward Trask) and builds
    // ours with the head as its own target, so the reach is checked against a
    // distance of 0 and never stops it. The game builds again only when what
    // its creature looks at changes, and in conversations. The rate is the
    // one the game's own calls pass.
    constexpr float kRate = 0.25f, kReach = 100.0f;
    reinterpret_cast<LookAtFn>(At(h.builder))(reinterpret_cast<void*>(model), reinterpret_cast<void*>(model), kHeadBone, kHeadBone,
                                              static_cast<float>(arcAcross), static_cast<float>(arcUpDown), kRate, kReach);
    const std::uintptr_t controller = Read<std::uintptr_t>(model + h.controllerInModel).value_or(0);
    // A look-at that cannot find its bones stops the one already there and
    // returns; a new one is not stopped. The new one can take the old one's
    // address (rig run k11), so the address does not tell them apart.
    if (!controller || Read<std::uintptr_t>(controller).value_or(0) != At(h.controllerVtable) ||
        Read<std::uint8_t>(controller + h.stoppedInController).value_or(1) != 0)
        return "the head look-at built no controller on the head";
    *reinterpret_cast<std::uintptr_t*>(controller + h.targetInController) = reinterpret_cast<std::uintptr_t>(&g_targetNode);
    g_model = model;
    ::cameraunlock::logging::Line("head: the look-at on the player's head (model %08X) now follows the tracked head", static_cast<unsigned>(model));
    return {};
}

std::vector<std::uintptr_t> HeadModels(const found::Head& h, const found::Look& l, std::uintptr_t body) {
    std::vector<std::uintptr_t> attached;
    if (!Attached(h, body, attached)) return {};
    const auto head = std::find_if(attached.begin(), attached.end(), [&](std::uintptr_t m) { return NodeOf(l, m, kHeadBone).has_value(); });
    if (head == attached.end()) return {};
    std::vector<std::uintptr_t> models{*head};
    if (!Attached(h, *head, models)) return {};
    return models;
}

bool StopLooking(const found::Head& h) {
    if (!g_model) return true;
    if (Ours(h, g_model)) {
        const std::uintptr_t vtable = Read<std::uintptr_t>(g_model).value_or(0);
        const std::uintptr_t stop = Read<std::uintptr_t>(vtable + h.lookAt + 4).value_or(0);
        if (!InCode(stop)) return false;
        reinterpret_cast<StopFn>(stop)(reinterpret_cast<void*>(g_model));
        ::cameraunlock::logging::Line("head: the look-at on model %08X stopped; the head goes back to the game", static_cast<unsigned>(g_model));
    }
    g_model = 0;
    return true;
}

}  // namespace uht::odyssey::game
