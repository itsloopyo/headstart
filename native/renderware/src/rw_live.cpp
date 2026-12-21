// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "rw_live.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <stdexcept>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

#include "memory.h"
#include "rw_types.h"

namespace uht::rw::live {
namespace {

namespace log = cameraunlock::logging;
using Gate = uht::profile::BasicGate<profile::Path>;

std::map<std::string, profile::ValueSpec> g_values;
find::Names g_found;
bool g_failed = false;

// A value every capture was found for, with the captures put in, so a read
// looks its value up once and no capture names.
struct Resolved {
    profile::Width width{};
    std::uintptr_t base = 0;
    const Resolved* index = nullptr;
    std::uint32_t stride = 0;
    std::vector<std::uint32_t> hops;
    std::optional<std::uint32_t> mask;
};
std::map<std::string, Resolved> g_resolved;

const Resolved* Find(const std::string& name) {
    const auto it = g_resolved.find(name);
    return it == g_resolved.end() ? nullptr : &it->second;
}

std::optional<std::uint32_t> Found(const std::string& capture) {
    const auto it = g_found.find(capture);
    if (it == g_found.end()) return std::nullopt;
    return it->second;
}

std::optional<double> ReadAt(std::uintptr_t address, profile::Width width) {
    using W = profile::Width;
    switch (width) {
        case W::U8:
            if (auto v = mem::Read<std::uint8_t>(address)) return *v;
            break;
        case W::I8:
            if (auto v = mem::Read<std::int8_t>(address)) return *v;
            break;
        case W::U16:
            if (auto v = mem::Read<std::uint16_t>(address)) return *v;
            break;
        case W::I16:
            if (auto v = mem::Read<std::int16_t>(address)) return *v;
            break;
        case W::U32:
        case W::Ptr:
            if (auto v = mem::Read<std::uint32_t>(address)) return *v;
            break;
        case W::I32:
            if (auto v = mem::Read<std::int32_t>(address)) return *v;
            break;
        case W::F32:
            if (auto v = mem::Read<float>(address); v && std::isfinite(*v)) return *v;
            break;
        case W::Matrix:
            break;
    }
    return std::nullopt;
}

std::optional<double> NumberOf(const Resolved& r);

std::uintptr_t AddressOf(const Resolved& r) {
    std::uintptr_t address = r.base;
    if (r.index) {
        const std::optional<double> index = NumberOf(*r.index);
        if (!index || *index < 0 || *index > 4096) return 0;
        address += static_cast<std::uintptr_t>(*index) * r.stride;
    }
    for (const std::uint32_t hop : r.hops) {
        const auto next = mem::Read<std::uint32_t>(address);
        if (!next || !*next) return 0;
        address = *next + hop;
    }
    return address;
}

std::optional<double> NumberOf(const Resolved& r) {
    const std::uintptr_t address = AddressOf(r);
    if (!address) return std::nullopt;
    const std::optional<double> read = ReadAt(address, r.width);
    if (!read || !r.mask) return read;
    return static_cast<double>(static_cast<std::uint32_t>(static_cast<std::int64_t>(*read)) & *r.mask);
}

}  // namespace

void Set(std::map<std::string, profile::ValueSpec> values, find::Names found) {
    g_values = std::move(values);
    g_found = std::move(found);
    g_resolved.clear();
    for (const auto& [name, v] : g_values) {
        if (!Missing(name).empty()) continue;
        Resolved r;
        r.width = v.width;
        for (const std::string& n : v.at) r.base += g_found.at(n);
        if (!v.index.empty()) r.stride = g_found.at(v.stride);
        for (const std::string& hop : v.hops) r.hops.push_back(g_found.at(hop));
        if (!v.mask.empty()) r.mask = g_found.at(v.mask);
        g_resolved.emplace(name, std::move(r));
    }
    // Missing found each index too, so each is resolved.
    for (auto& [name, r] : g_resolved)
        if (const std::string& index = g_values.at(name).index; !index.empty()) r.index = &g_resolved.at(index);
}

std::string Missing(const std::string& value) {
    const auto it = g_values.find(value);
    if (it == g_values.end()) return value;
    const profile::ValueSpec& v = it->second;
    for (const std::string& n : v.at)
        if (!Found(n)) return n;
    if (!v.index.empty()) {
        if (!Found(v.stride)) return v.stride;
        if (const std::string m = Missing(v.index); !m.empty()) return m;
    }
    for (const std::string& n : v.hops)
        if (!Found(n)) return n;
    if (!v.mask.empty()) {
        const std::optional<std::uint32_t> mask = Found(v.mask);
        const std::uint32_t widest = v.width == profile::Width::U8 ? 0xFF : v.width == profile::Width::U16 ? 0xFFFF : 0xFFFFFFFF;
        if (!mask || *mask == 0 || (*mask & ~widest)) return v.mask;
    }
    return {};
}

std::uintptr_t AddressOf(const std::string& name) {
    const Resolved* r = Find(name);
    return r ? AddressOf(*r) : 0;
}

std::uintptr_t FunctionAddress(const std::string& name) { return Found(name).value_or(0); }

std::optional<std::uint32_t> Capture(const std::string& name) { return Found(name); }

std::optional<double> Number(const std::string& name) {
    const Resolved* r = Find(name);
    return r ? NumberOf(*r) : std::nullopt;
}

std::optional<bool> Truth(const profile::Path& path) {
    const std::optional<double> v = Number(path.value);
    if (!v) return std::nullopt;
    if (path.oneOf.empty()) return *v != 0;
    for (const std::int64_t n : path.oneOf)
        if (*v == static_cast<double>(n)) return true;
    return false;
}

float* WritableFloat(const std::string& name) {
    const std::uintptr_t address = AddressOf(name);
    return address && cameraunlock::memory::RangeWritable(address, sizeof(float)) ? reinterpret_cast<float*>(address) : nullptr;
}

bool Failed() { return g_failed; }

void Reject(const std::string& reason) {
    if (!g_failed) log::Line("live: %s; the backend writes nothing more this session", reason.c_str());
    g_failed = true;
}

bool AnyTruthy(const std::vector<profile::Path>& paths) {
    for (const profile::Path& p : paths)
        if (live::Truth(p).value_or(false)) return true;
    return false;
}

bool AllTruthy(const std::vector<profile::Path>& paths) {
    for (const profile::Path& p : paths)
        if (!live::Truth(p).value_or(false)) return false;
    return true;
}

std::string HeldBy(const profile::Profile& profile) {
    for (const Gate& gate : profile.gates) {
        if (!gate.unless.empty() && AllTruthy(gate.unless)) continue;
        if (AnyTruthy(gate.unlessAny)) continue;
        std::optional<bool> held;
        if (gate.kind == Gate::Kind::WhileTrue || gate.kind == Gate::Kind::WhileFalse) {
            const std::optional<bool> v = live::Truth(gate.path);
            if (v) held = gate.kind == Gate::Kind::WhileTrue ? *v : !*v;
        } else {
            const std::optional<double> v = live::Number(gate.path.value);
            if (v) {
                switch (gate.kind) {
                    case Gate::Kind::WhileEquals: held = *v == gate.value; break;
                    case Gate::Kind::UnlessEquals: held = *v != gate.value; break;
                    case Gate::Kind::WhileAbove: held = *v > gate.value; break;
                    case Gate::Kind::WhileBelow: held = *v < gate.value; break;
                    default: break;
                }
            }
        }
        if (!held) {
            if (gate.unreadable == Gate::Unreadable::Block) return gate.reason + " (cannot be read)";
            continue;
        }
        if (*held && !::uht::profile::CutsceneLifted(gate)) return gate.reason;
    }
    if (live::Failed()) return "a live check failed";
    return {};
}

namespace {

// Why a part of the profile cannot run: the first value or function it names
// that the shapes did not find, or empty.
std::vector<std::string> VideoModeValues(const profile::VideoModes& v) {
    std::vector<std::string> out = v.width;
    out.insert(out.end(), v.height.begin(), v.height.end());
    return out;
}

std::string WhyNot(const std::vector<std::string>& values, const std::vector<std::string>& functions) {
    for (const std::string& v : values) {
        if (v.empty()) continue;
        if (const std::string m = Missing(v); !m.empty()) return v + " lies at " + m + ", which no [[find]] turned up";
    }
    for (const std::string& f : functions)
        if (!f.empty() && !FunctionAddress(f)) return "no [[find]] turned up " + f;
    return {};
}

// The offset a [layout] key's capture found, or 0 with `why` when it was not.
std::uint32_t LayoutField(const profile::Profile& p, const std::string& key, std::string& why) {
    const std::string& capture = p.layout.at(key);
    const std::optional<std::uint32_t> at = Found(capture);
    if (!at) {
        if (why.empty()) why = "no [[find]] turned up " + capture + " ([layout] " + key + ")";
        return 0;
    }
    return *at;
}

// Each offset at least `least`, and the field `size` bytes from it ends by `end`.
void Within(const profile::Profile& p, const std::vector<std::string>& keys, std::uint32_t least, std::size_t size, std::size_t end,
            std::string& why) {
    for (const std::string& key : keys) {
        const std::uint32_t at = LayoutField(p, key, why);
        if (!why.empty()) return;
        if (at < least || at + size > end) {
            char text[160];
            std::snprintf(text, sizeof(text), "[layout] %s was found at +0x%X, outside the 0x%X to 0x%zX it can lie in", key.c_str(), at, least,
                          end - size);
            why = text;
            return;
        }
    }
}

// The frame's matrices: after the object header, inside the frame, and apart.
std::string WhyNotFrame(const profile::Profile& p) {
    std::string why;
    const std::size_t matrix = p.cameraFrame.empty() ? sizeof(Matrix) : sizeof(float) * 13;
    Within(p, profile::LayoutFrame(), 8, matrix, 0x100, why);
    if (!why.empty()) return why;
    const std::uint32_t modelling = LayoutField(p, "frame_modelling", why), ltm = LayoutField(p, "frame_ltm", why);
    if ((modelling < ltm ? ltm - modelling : modelling - ltm) < matrix) return "[layout] frame_modelling and frame_ltm overlap";
    return {};
}

// A frame's tree links: pointers past its matrices.
std::string WhyNotFrameTree(const profile::Profile& p) {
    std::string why;
    const std::uint32_t modelling = LayoutField(p, "frame_modelling", why), ltm = LayoutField(p, "frame_ltm", why);
    if (!why.empty()) return why;
    Within(p, profile::LayoutFrameTree(p), std::max(modelling, ltm) + static_cast<std::uint32_t>(sizeof(Matrix)), 4, 0x100, why);
    return why;
}

std::string WhyNotViewWindow(const profile::Profile& p) {
    std::string why;
    Within(p, profile::LayoutViewWindow(p), 8, sizeof(V2), camera::kExtent, why);
    return why;
}

std::string WhyNotNearPlane(const profile::Profile& p) {
    std::string why;
    Within(p, profile::LayoutNearPlane(p), 8, sizeof(float), camera::kExtent, why);
    return why;
}

// Why a part made of captures cannot run: the first of them the shapes did not find, or empty.
template <typename Part>
std::string WhyNotCaptures(const Part& part, const std::vector<std::pair<const char*, std::string Part::*>>& keys) {
    for (const auto& [key, field] : keys)
        if (!Found(part.*field)) return "no [[find]] turned up " + part.*field;
    return {};
}

std::string WhyNotEntityCull(const profile::EntityCull& c) {
    if (std::string why = WhyNotCaptures(c, profile::EntityCullKeys()); !why.empty()) return why;
    const std::uint32_t volume = *Found(c.volume), matrix = *Found(c.matrix);
    if (matrix < volume || matrix - volume > profile::kCullVolumeRoom - sizeof(std::uint32_t)) return c.matrix + " does not lie in " + c.volume;
    return {};
}

std::string WhyNotGlow(const profile::Glow& g) {
    if (std::string why = WhyNotCaptures(g, profile::GlowKeys()); !why.empty()) return why;
    for (const std::string& field : {g.depthScale, g.depthShift})
        if (*Found(field) > profile::kGlowCameraRoom - sizeof(float)) return field + " is not a field of an RwCamera";
    return {};
}

std::string WhyNotColPoint(const profile::Profile& p) {
    std::string why;
    Within(p, profile::LayoutColPoint(p), 3 * sizeof(float), 3 * sizeof(float), kColPointRoom, why);
    return why;
}

// A packed matrix is at least the twelve floats the backend reads, and a node
// info holds its flags.
std::string WhyNotHierarchy(const profile::Profile& p) {
    std::string why;
    Within(p, {"hierarchy_count", "hierarchy_matrices", "hierarchy_nodes"}, 0, 4, 0x40, why);
    Within(p, {"hierarchy_matrix_size"}, 12 * sizeof(float), 0, 0x100, why);
    Within(p, {"hierarchy_node_size"}, 4, 0, 0x100, why);
    if (!why.empty()) return why;
    const std::uint32_t flags = LayoutField(p, "hierarchy_node_flags", why), node = LayoutField(p, "hierarchy_node_size", why);
    if (!why.empty()) return why;
    if (flags + 4 > node) return "[layout] hierarchy_node_flags lies past the end of a node info";
    return {};
}

// A skinned hierarchy's pointers and count, and a node info that holds its
// ID (its first member) and its flags.
std::string WhyNotHAnim(const profile::Profile& p) {
    if (profile::LayoutHAnim(p).empty()) return {};
    std::string why;
    Within(p, {"hanim_flags", "hanim_count", "hanim_matrices", "hanim_nodes", "hanim_parent_frame"}, 0, 4, 0x40, why);
    Within(p, {"hanim_node_size"}, 8, 0, 0x100, why);
    if (!why.empty()) return why;
    const std::uint32_t flags = LayoutField(p, "hanim_node_flags", why), node = LayoutField(p, "hanim_node_size", why);
    if (!why.empty()) return why;
    if (flags < 4 || flags + 4 > node) return "[layout] hanim_node_flags lies outside a node info, past its ID";
    return {};
}

std::vector<std::string> FloorValues(const profile::FrameRate& f) {
    std::vector<std::string> out;
    for (const profile::StepFloor& sf : f.stepFloors) out.push_back(sf.value);
    return out;
}

std::vector<std::string> PathValues(const std::vector<profile::Path>& paths) {
    std::vector<std::string> out;
    for (const profile::Path& p : paths) out.push_back(p.value);
    return out;
}

// [first_person] less what the shapes did not find: all of it without the
// head, when it is drawn or its `while` paths, else each optional part (the
// near plane, the body's turn, the mouse look, the facing) on its own.
void UsableFirstPerson(const profile::Profile& p, profile::Profile& out, std::map<std::string, std::string>& off) {
    const profile::FirstPerson& fp = *p.firstPerson;
    std::vector<std::string> values{fp.hierarchy, fp.head, fp.headFrame, fp.clump, fp.position};
    for (const std::vector<profile::Path>* list : {&fp.onlyWhile, &fp.outWhile})
        for (const std::string& v : PathValues(*list)) values.push_back(v);
    std::string why = WhyNot(values, {fp.hideAfter, fp.hierarchyOfClump, fp.hierarchyOfFrame});
    if (why.empty() && (fp.kind == profile::HeadKind::Frame || !fp.hierarchyOfFrame.empty())) why = WhyNotFrameTree(p);
    if (why.empty() && fp.kind == profile::HeadKind::Packed) why = WhyNotHierarchy(p);
    if (why.empty() && fp.kind == profile::HeadKind::Skinned) why = WhyNotHAnim(p);
    std::string whyNear = fp.setNearClip.empty() ? std::string() : WhyNot({}, {fp.setNearClip});
    if (whyNear.empty()) whyNear = WhyNotNearPlane(p);
    if (!why.empty()) {
        off["first-person"] = "the player's head, when the game draws it, or when its camera is the player's, was not found in the game's code: " + why;
        out.firstPerson.reset();
    } else if (!whyNear.empty()) {
        log::Line("find: in first person the game's near plane stays: %s", whyNear.c_str());
        out.firstPerson->setNearClip.clear();
        out.firstPerson->nearClipM = 0;
        if (!p.glow) out.layout.erase("camera_near_plane");
    }
    if (out.firstPerson && !fp.turnBodyWhile.empty()) {
        std::vector<std::string> turnValues = PathValues(fp.turnBodyWhile);
        if (fp.kind == profile::HeadKind::Packed) turnValues.push_back(fp.heading);
        if (const std::string whyTurn = WhyNot(turnValues, {}); !whyTurn.empty()) {
            log::Line("find: in first person the body is drawn as the game turned it, not turned to the view: %s", whyTurn.c_str());
            out.firstPerson->turnBodyWhile.clear();
        }
    }
    if (out.firstPerson && fp.walk) {
        const profile::Walk& w = *fp.walk;
        if (const std::string whyWalk = WhyNot({w.player, w.heading, w.headingGoal, w.shiftX, w.shiftY, w.pushed}, {w.control, w.velocity}); !whyWalk.empty()) {
            log::Line("find: in first person the player's walk is left to the game: %s", whyWalk.c_str());
            out.firstPerson->walk.reset();
        }
    }
    if (out.firstPerson) {
        out.firstPerson->hold.clear();
        for (const profile::HeldValue& h : fp.hold) {
            if (const std::string whyHold = WhyNot({h.value}, {}); !whyHold.empty()) {
                log::Line("find: in first person %s is left as the game has it, not held at %u: %s", h.value.c_str(), static_cast<unsigned>(h.set),
                          whyHold.c_str());
                continue;
            }
            out.firstPerson->hold.push_back(h);
        }
    }
    if (out.firstPerson && !fp.lookX.empty()) {
        std::vector<std::string> lookValues{fp.lookX, fp.lookY, fp.lookSensitivity};
        if (fp.lookInvert) lookValues.push_back(fp.lookInvert->value);
        lookValues.push_back(fp.lookBehindObject);
        for (const std::vector<profile::Path>* list : {&fp.lookStillWhile, &fp.lookUnless})
            for (const std::string& v : PathValues(*list)) lookValues.push_back(v);
        std::string whyLook = WhyNot(lookValues, {});
        std::vector<std::string> lookCaptures = fp.lookBehind;
        if (!fp.lookBehindVtable.empty()) lookCaptures.push_back(fp.lookBehindVtable);
        for (const std::string& c : lookCaptures)
            if (whyLook.empty() && !Found(c)) whyLook = "no [[find]] turned up " + c;
        if (!whyLook.empty()) {
            log::Line("find: in first person the view turns as the game's camera does, not with the mouse itself: %s", whyLook.c_str());
            out.firstPerson->lookX.clear();
            out.firstPerson->lookY.clear();
            out.firstPerson->lookSensitivity.clear();
            out.firstPerson->lookDegreesPerCount = 0;
            out.firstPerson->lookInvert.reset();
            out.firstPerson->lookStillWhile.clear();
            out.firstPerson->lookUnless.clear();
            out.firstPerson->lookBehind.clear();
            out.firstPerson->lookBehindObject.clear();
            out.firstPerson->lookBehindVtable.clear();
        }
    }
    if (out.firstPerson && !fp.face.empty()) {
        std::vector<std::string> faceValues{fp.player, fp.heading};
        for (const std::string& v : PathValues(fp.faceUnless)) faceValues.push_back(v);
        if (const std::string whyFace = WhyNot(faceValues, {fp.face}); !whyFace.empty()) {
            log::Line("find: in first person the body is left to the game, not turned to the view: %s", whyFace.c_str());
            out.firstPerson->face.clear();
            out.firstPerson->player.clear();
            if (out.firstPerson->turnBodyWhile.empty() || fp.kind != profile::HeadKind::Packed) out.firstPerson->heading.clear();
            out.firstPerson->faceUnless.clear();
        }
    }
}

}  // namespace

profile::Profile Usable(const profile::Profile& p, std::map<std::string, std::string>& off) {
    profile::Profile out = p;
    if (const std::string why = WhyNotFrame(p); !why.empty())
        throw std::runtime_error("where the game's RwFrame keeps its matrices was not found, so there is no view: " + why);
    const std::string whyNoWindow = WhyNotViewWindow(p);
    if (!whyNoWindow.empty()) {
        off["zoom"] = "the scene camera's view window was not found in the game's code: " + whyNoWindow;
        out.layout.erase("camera_view_window");
        if (p.reticle) {
            off["crosshair"] = "the scene camera's view window, which the crosshair is moved through, was not found in the game's code: " +
                               whyNoWindow;
            out.reticle.reset();
        }
    }
    if (const std::string why = WhyNotFrameTree(p); !why.empty() && p.head && !p.head->head.empty()) {
        off["head"] = "the player's head frame's tree was not found in the game's code: " + why;
        out.head.reset();
    }
    if (const std::string why = WhyNotHAnim(p); !why.empty() && p.head && !p.head->clump.empty()) {
        off["head"] = "the player's skinned hierarchy was not found in the game's code: " + why;
        out.head.reset();
    }
    if (const std::string why = WhyNotColPoint(p); !why.empty() && p.collision) {
        off["lean-collision"] = "where the game's line test puts the point and normal it hits was not found in its code: " + why;
        out.collision.reset();
    }
    if (!p.cameraFrame.empty())
        if (const std::string why = WhyNot({p.cameraFrame}, {p.poseAfter, p.putBackAfter}); !why.empty())
            throw std::runtime_error("the camera frame path cannot run: " + why);
    std::string whyNoFrameWindow;
    if (!p.cameraViewWindow.empty())
        if (const std::string why = WhyNot({p.cameraViewWindow}, {}); !why.empty()) {
            off["zoom"] = "the camera's view window was not found in the game's code: " + why;
            out.cameraViewWindow.clear();
            whyNoFrameWindow = why;
        }
    if (!p.cameraPointer.empty())
        if (const std::string why = WhyNot({p.cameraPointer}, {}); !why.empty())
            throw std::runtime_error("the global the game keeps its scene camera in ([camera] pointer) was not found: " + why);
    if (!p.poseAt.empty())
        if (const std::string why = WhyNot({}, {p.poseAt}); !why.empty()) {
            log::Line("find: [render] pose_at is left out (%s): the pose goes on as the camera begins its update, after the game has culled with the clean view",
                      why.c_str());
            out.poseAt.clear();
        }
    out.copies.clear();
    for (const profile::CameraCopy& c : p.copies) {
        if (const std::string why = WhyNot({c.value}, {}); !why.empty()) {
            log::Line("find: the camera copy %s is left as the game wrote it: %s", c.value.c_str(), why.c_str());
            continue;
        }
        out.copies.push_back(c);
    }
    if (p.reticle) {
        std::vector<std::string> values{p.reticle->x, p.reticle->y};
        if (p.reticle->onlyWhile) values.push_back(p.reticle->onlyWhile->value);
        if (!p.cameraFrame.empty()) values.push_back(p.cameraViewWindow), values.push_back(p.cameraViewWindowHeight);
        if (const std::string why = WhyNot(values, {}); !why.empty()) {
            off["crosshair"] = "the crosshair's place, or the view it is moved through, was not found in the game's code: " + why;
            out.reticle.reset();
        }
    }
    if (p.collision) {
        std::vector<std::string> values{p.collision->ignoreEntity, p.collision->player, p.collision->vehicle};
        if (p.collision->inVehicle) values.push_back(p.collision->inVehicle->value);
        if (const std::string why = WhyNot(values, {p.collision->lineOfSight}); !why.empty()) {
            off["lean-collision"] = "the game's line test was not found in its code: " + why;
            out.collision.reset();
        }
    }
    if (p.head)
        if (const std::string why = WhyNot({p.head->head, p.head->neck, p.head->clump}, {p.head->hierarchyOfClump}); !why.empty()) {
            off["head"] = "the player's head was not found in the game's code: " + why;
            out.head.reset();
        }
    if (p.firstPerson) UsableFirstPerson(p, out, off);
    if (!whyNoWindow.empty() && out.firstPerson) {
        off["first-person"] = "the scene camera's view window, which gives first person the view's width, was not found in the game's code: " +
                              whyNoWindow;
        out.firstPerson.reset();
    }
    // The frame path draws first person at the FOV read off the camera's view window.
    if (!whyNoFrameWindow.empty() && out.firstPerson) {
        off["first-person"] = "the camera's view window, which gives first person the view's width, was not found in the game's code: " +
                              whyNoFrameWindow;
        out.firstPerson.reset();
    }
    if (p.frameRate) {
        if (const std::string why = WhyNot({p.frameRate->limit}, {}); !why.empty()) {
            off["frame-rate"] = "the game's frame limit was not found in its code: " + why;
            out.frameRate.reset();
        } else if (const std::string whyFloor = WhyNot(FloorValues(*p.frameRate), {}); !whyFloor.empty()) {
            off["frame-rate"] = "a floor on the game's time step was not found in its code, and above it the game would run fast: " + whyFloor;
            out.frameRate.reset();
        } else {
            out.frameRate->whileRaised.clear();
            for (const profile::RaisedWrite& rw : p.frameRate->whileRaised) {
                if (const std::string whyNot = WhyNot({rw.value}, {}); !whyNot.empty()) {
                    log::Line("find: %s is left as the game has it at a raised frame rate: %s", rw.value.c_str(), whyNot.c_str());
                    continue;
                }
                out.frameRate->whileRaised.push_back(rw);
            }
        }
    }
    if (p.fxaa)
        if (const std::string why = WhyNot({p.fxaa->device}, {p.fxaa->before}); !why.empty()) {
            off["fxaa"] = "where the game draws its HUD, or its Direct3D device, was not found in its code: " + why;
            out.fxaa.reset();
        }
    if (p.videoModes)
        if (const std::string why = WhyNot(VideoModeValues(*p.videoModes), {p.videoModes->count, p.videoModes->info, p.videoModes->set}); !why.empty()) {
            log::Line("find: no windowed sizes are added to the video mode list: %s", why.c_str());
            out.videoModes.reset();
        }
    if (p.widescreen) {
        std::vector<std::string> values = {p.widescreen->engine,     p.widescreen->device,      p.widescreen->frustum,
                                           p.widescreen->camera,     p.widescreen->screenWidth, p.widescreen->screenHeight};
        for (const profile::Path& b : p.widescreen->blackSidesWhile) values.push_back(b.value);
        std::string why = WhyNot(values, {p.widescreen->setViewWindow, p.widescreen->hud, p.widescreen->hudText, p.widescreen->frustumAfter});
        if (why.empty() && !whyNoWindow.empty()) why = "the scene camera's view window: " + whyNoWindow;
        if (!why.empty()) {
            off["widescreen"] = why;
            log::Line("find: a screen wider than the game's 3D is drawn stretched, as the game draws it: %s", why.c_str());
            out.widescreen.reset();
        }
    }
    if (p.entityCull)
        if (const std::string why = WhyNotEntityCull(*p.entityCull); !why.empty()) {
            log::Line("find: objects past the game's own 4:3 view, or towards a head turn, may be missing: %s", why.c_str());
            out.entityCull.reset();
        }
    if (p.glow) {
        std::string why = WhyNotGlow(*p.glow);
        if (why.empty()) why = WhyNotNearPlane(p);
        if (why.empty() && !out.widescreen) why = "it draws through [widescreen], which was not found";
        if (!why.empty()) {
            log::Line("find: light glows turn with the view, as the game draws them: %s", why.c_str());
            out.glow.reset();
        }
    }
    if (p.ads) {
        if (const std::string why = WhyNot(PathValues(p.ads->aiming), {}); !why.empty()) {
            off["ads"] = "what says the sights are up was not found in the game's code: " + why;
            out.ads.reset();
        } else if (!whyNoWindow.empty()) {
            off["ads"] = "the scene camera's view window, which gives the sights the view's width, was not found in the game's code: " + whyNoWindow;
            out.ads.reset();
        }
    }
    for (const Gate& g : p.gates) {
        std::vector<std::string> values{g.path.value};
        for (const std::vector<profile::Path>* list : {&g.unless, &g.unlessAny})
            for (const profile::Path& u : *list) values.push_back(u.value);
        if (const std::string why = WhyNot(values, {}); !why.empty())
            log::Line("find: the gate \"%s\" cannot be read (%s), so it %s", g.reason.c_str(), why.c_str(),
                      g.unreadable == Gate::Unreadable::Block ? "holds the pose off" : "lets the pose through");
    }
    return out;
}

Layout LayoutOf(const profile::Profile& usable) {
    Layout out;
    const std::map<std::string, std::size_t Layout::*> fields{
        {"frame_modelling", &Layout::frameModelling},
        {"frame_ltm", &Layout::frameLtm},
        {"frame_root", &Layout::frameRoot},
        {"frame_child", &Layout::frameChild},
        {"frame_next", &Layout::frameNext},
        {"camera_view_window", &Layout::cameraViewWindow},
        {"camera_near_plane", &Layout::cameraNearPlane},
        {"col_point_normal", &Layout::colPointNormal},
        {"hierarchy_count", &Layout::hierarchyCount},
        {"hierarchy_matrices", &Layout::hierarchyMatrices},
        {"hierarchy_nodes", &Layout::hierarchyNodes},
        {"hierarchy_node_size", &Layout::hierarchyNodeSize},
        {"hierarchy_node_flags", &Layout::hierarchyNodeFlags},
        {"hierarchy_matrix_size", &Layout::hierarchyMatrixSize},
        {"hanim_flags", &Layout::hanimFlags},
        {"hanim_count", &Layout::hanimCount},
        {"hanim_matrices", &Layout::hanimMatrices},
        {"hanim_nodes", &Layout::hanimNodes},
        {"hanim_parent_frame", &Layout::hanimParentFrame},
        {"hanim_node_size", &Layout::hanimNodeSize},
        {"hanim_node_flags", &Layout::hanimNodeFlags},
    };
    for (const std::vector<std::string>& keys :
         {profile::LayoutFrame(), profile::LayoutViewWindow(usable), profile::LayoutNearPlane(usable), profile::LayoutFrameTree(usable),
          profile::LayoutColPoint(usable), profile::LayoutHierarchy(usable), profile::LayoutHAnim(usable)})
        for (const std::string& key : keys)
            if (const auto capture = usable.layout.find(key); capture != usable.layout.end())
                if (const std::optional<std::uint32_t> at = Found(capture->second)) out.*fields.at(key) = *at;
    return out;
}

}  // namespace uht::rw::live
