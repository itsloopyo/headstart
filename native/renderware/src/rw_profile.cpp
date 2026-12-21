// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "rw_profile.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <set>
#include <stdexcept>

namespace uht::rw::profile {
namespace {

using Gate = uht::profile::BasicGate<Path>;
using Reader = uht::profile::Reader;

using find::ValidName;

std::int64_t ParseInteger(const std::string& s) {
    std::size_t used = 0;
    const long long v = std::stoll(s, &used, 0);
    if (used != s.size()) throw std::invalid_argument(s);
    return v;
}

Path ParsePath(const std::string& text) {
    Path p;
    p.text = text;
    const std::size_t eq = text.find('=');
    p.value = text.substr(0, eq);
    if (!ValidName(p.value))
        throw std::invalid_argument("path '" + text + "' must be a value name, or <value>=A|B|7 (letters, digits and _)");
    // The choices after = are resolved once [names] is read.
    if (eq != std::string::npos && eq + 1 == text.size())
        throw std::invalid_argument("path '" + text + "' names no value to compare with after =");
    return p;
}

Width ParseWidth(Reader& r, const std::string& w) {
    if (w == "u8") return Width::U8;
    if (w == "i8") return Width::I8;
    if (w == "u16") return Width::U16;
    if (w == "i16") return Width::I16;
    if (w == "u32") return Width::U32;
    if (w == "i32") return Width::I32;
    if (w == "f32") return Width::F32;
    if (w == "ptr") return Width::Ptr;
    if (w == "matrix") return Width::Matrix;
    r.Fail("width must be u8, i8, u16, i16, u32, i32, f32, ptr or matrix, not " + w);
}

const toml::table* SubTable(Reader& r, const toml::table& t, const char* key, const std::string& where) {
    const toml::node* n = r.Node(t, key);
    if (!n) return nullptr;
    if (!n->as_table()) r.Fail(where + " " + key + " must be a table");
    return n->as_table();
}

// A table whose keys are names the profile chooses; each is then read through
// the reader, so Finish() sees it read.
std::vector<std::string> Keys(const toml::table& t) {
    std::vector<std::string> out;
    for (const auto& [k, v] : t) out.emplace_back(k.str());
    return out;
}

// The reader checks the tables it hands out for keys nobody read; an inline
// table in [values] is checked here against the keys it may have.
void OnlyKeys(Reader& r, const toml::table& t, std::initializer_list<const char*> allowed, const std::string& where) {
    for (const std::string& k : Keys(t))
        if (std::none_of(allowed.begin(), allowed.end(), [&k](const char* a) { return k == a; }))
            r.Fail(where + " has a key '" + k + "' the RenderWare backend does not read");
}

std::string CaptureName(Reader& r, const std::string& name, const std::string& where) {
    if (!ValidName(name)) r.Fail(where + ": '" + name + "' is not a capture name (letters, digits and _)");
    return name;
}

ValueSpec ParseValue(Reader& r, const toml::table& t, const std::string& where) {
    OnlyKeys(r, t, {"at", "index", "stride", "hops", "width", "mask"}, where);
    ValueSpec v;
    const auto at = r.String(t, "at");
    if (!at) r.Fail(where + " needs at, the captures it lies at added together");
    for (std::size_t start = 0;;) {
        const std::size_t plus = at->find('+', start);
        std::string term = at->substr(start, plus == std::string::npos ? std::string::npos : plus - start);
        term.erase(0, term.find_first_not_of(' '));
        term.erase(term.find_last_not_of(' ') + 1);
        v.at.push_back(CaptureName(r, term, where + " at"));
        if (plus == std::string::npos) break;
        start = plus + 1;
    }
    if (const auto index = r.String(t, "index")) {
        v.index = *index;
        const auto stride = r.String(t, "stride");
        if (!stride) r.Fail(where + " indexes by " + *index + " and needs a stride, the capture it steps by");
        v.stride = CaptureName(r, *stride, where + " stride");
    } else if (r.Node(t, "stride")) {
        r.Fail(where + " has a stride and no index");
    }
    if (const toml::node* hops = r.Node(t, "hops")) {
        const toml::array* list = hops->as_array();
        if (!list) r.Fail(where + " hops must be a list of captures");
        for (const toml::node& h : *list) {
            const auto name = h.value<std::string>();
            if (!name) r.Fail(where + " hops must be a list of captures");
            v.hops.push_back(CaptureName(r, *name, where + " hops"));
        }
    }
    const auto width = r.String(t, "width");
    if (!width) r.Fail(where + " needs a width");
    v.width = ParseWidth(r, *width);
    if (const auto mask = r.String(t, "mask")) {
        if (v.width != Width::U8 && v.width != Width::U16 && v.width != Width::U32)
            r.Fail(where + " masks a " + *width + "; a mask goes on u8, u16 or u32");
        v.mask = CaptureName(r, *mask, where + " mask");
    }
    return v;
}

// `text` as a path; a path that does not parse fails with `where` before why.
Path PathIn(Reader& r, const std::string& text, const std::string& where) {
    try {
        return ParsePath(text);
    } catch (const std::invalid_argument& e) {
        r.Fail(where + ": " + e.what());
    }
}

// Fails unless each value named (an empty name names none) has width `w`.
void NeedWidth(Reader& r, const Profile& p, std::initializer_list<const std::string*> values, Width w, const std::string& where,
               const char* width) {
    for (const std::string* v : values)
        if (!v->empty() && p.values.at(*v).width != w) r.Fail(where + " " + *v + " must have width " + width);
}

void ReadCamera(Reader& r, Profile& p) {
    if (const toml::table* t = r.Section("world")) {
        p.unitsPerMetre = r.Number(*t, "units_per_metre").value_or(p.unitsPerMetre);
        if (!(p.unitsPerMetre > 0)) r.Fail("[world] units_per_metre must be above 0");
        const std::string up = r.String(*t, "up").value_or("z");
        if (up != "z" && up != "y") r.Fail("[world] up must be z or y, not '" + up + "'");
        p.yUp = up == "y";
    }
    if (const toml::table* t = r.Section("camera")) {
        p.cameraPointer = r.String(*t, "pointer").value_or("");
        p.cameraFrame = r.String(*t, "frame").value_or("");
        p.cameraViewWindow = r.String(*t, "view_window").value_or("");
        p.cameraViewWindowHeight = r.String(*t, "view_window_height").value_or("");
    }
    if (const toml::table* t = r.Section("render")) {
        p.poseAt = r.String(*t, "pose_at").value_or("");
        p.worldIntoTexture = r.Bool(*t, "world_into_texture").value_or(false);
        if (p.worldIntoTexture && p.poseAt.empty()) r.Fail("[render] world_into_texture needs pose_at, where the pose goes on before the texture does");
        p.poseAfter = r.String(*t, "pose_after").value_or("");
        p.putBackAfter = r.String(*t, "put_back_after").value_or("");
    }
    if (p.cameraFrame.empty() != p.poseAfter.empty() || p.cameraFrame.empty() != p.putBackAfter.empty())
        r.Fail("[camera] frame, [render] pose_after and [render] put_back_after go together");
    if (!p.cameraFrame.empty() && (!p.cameraPointer.empty() || !p.poseAt.empty()))
        r.Fail("[camera] frame replaces the scene RwCamera, so [camera] pointer and [render] pose_at do not apply");
    for (const toml::table* t : r.List("camera_copy")) {
        CameraCopy c;
        const auto value = r.String(*t, "value");
        if (!value) r.Fail("[[camera_copy]] needs a value");
        c.value = *value;
        const std::string kind = r.String(*t, "kind").value_or("");
        if (kind == "to_world") c.toWorld = true;
        else if (kind == "to_camera") c.toWorld = false;
        else r.Fail("[[camera_copy]] kind must be to_world or to_camera, not '" + kind + "'");
        p.copies.push_back(std::move(c));
    }
}

// [reticle], then what the [camera] view window goes with.
void ReadReticle(Reader& r, Profile& p) {
    if (const toml::table* t = r.Section("reticle")) {
        Reticle ret;
        uht::profile::ReadReticle(r, *t, ret.shared);
        ret.x = r.String(*t, "x").value_or("");
        ret.y = r.String(*t, "y").value_or("");
        if (ret.x.empty() || ret.y.empty()) r.Fail("[reticle] needs x and y, the values the crosshair is drawn at");
        const auto hudWidth = r.Number(*t, "hud_width");
        const auto hudHeight = r.Number(*t, "hud_height");
        if (hudWidth.has_value() != hudHeight.has_value())
            r.Fail("[reticle] hud_width and hud_height go together: the HUD's size, which x and y are in");
        if (hudWidth) {
            if (!(*hudWidth > 0 && *hudHeight > 0)) r.Fail("[reticle] hud_width and hud_height must be above 0");
            ret.hudWidth = *hudWidth;
            ret.hudHeight = *hudHeight;
        }
        if (const auto only = r.String(*t, "while")) ret.onlyWhile = PathIn(r, *only, "[reticle] while");
        p.reticle = std::move(ret);
    }
    if (!p.cameraViewWindow.empty() && !p.zoom.enabled && !p.reticle)
        r.Fail("[camera] view_window goes with zoom compensation on or a [reticle]: it is read for nothing else");
    if (!p.cameraViewWindowHeight.empty() && !p.reticle)
        r.Fail("[camera] view_window_height goes with a [reticle]: it is read for nothing else");
    if (!p.cameraViewWindowHeight.empty() && p.cameraViewWindow.empty())
        r.Fail("[camera] view_window_height goes with view_window, the half-width");
    if ((!p.cameraViewWindow.empty() || !p.cameraViewWindowHeight.empty()) && p.cameraFrame.empty())
        r.Fail("[camera] view_window and view_window_height are for the [camera] frame path; a scene RwCamera's view window is read off the camera");
    if (p.reticle && !p.cameraFrame.empty() && (p.cameraViewWindow.empty() || p.cameraViewWindowHeight.empty()))
        r.Fail("[reticle] on the [camera] frame path needs [camera] view_window and view_window_height, the view the aim is projected through");
}

void ReadCollision(Reader& r, Profile& p) {
    const toml::table* t = r.Section("collision");
    if (!t) return;
    Collision c;
    uht::profile::ReadCollision(r, *t, c.shared);
    c.lineOfSight = r.String(*t, "line_of_sight").value_or("");
    c.ignoreEntity = r.String(*t, "ignore_entity").value_or("");
    c.player = r.String(*t, "player").value_or("");
    c.vehicle = r.String(*t, "vehicle").value_or("");
    if (const auto in = r.String(*t, "in_vehicle")) c.inVehicle = PathIn(r, *in, "[collision] in_vehicle");
    if (c.lineOfSight.empty()) {
        if (c.shared.enabled) r.Fail("[collision] needs line_of_sight, the game's line test, or enabled = false");
        if (!c.ignoreEntity.empty() || !c.player.empty() || !c.vehicle.empty() || c.inVehicle)
            r.Fail("[collision] names what the line test skips but no line_of_sight");
    } else {
        if (c.ignoreEntity.empty() || c.player.empty())
            r.Fail("[collision] line_of_sight needs ignore_entity and player, so the test skips the player");
        if (c.vehicle.empty() != !c.inVehicle) r.Fail("[collision] vehicle and in_vehicle go together");
        p.collision = std::move(c);
    }
}

void ReadHead(Reader& r, Profile& p) {
    const toml::table* t = r.Section("head");
    if (!t) return;
    Head h;
    h.head = r.String(*t, "head").value_or("");
    h.neck = r.String(*t, "neck").value_or("");
    h.clump = r.String(*t, "clump").value_or("");
    h.hierarchyOfClump = r.String(*t, "hierarchy_of_clump").value_or("");
    const auto bone = [&r, t](const char* key) -> std::int32_t {
        const auto id = r.Integer(*t, key);
        if (!id) return -1;
        if (*id < 0 || *id > 0x7FFFFFFF) r.Fail(std::string("[head] ") + key + " must be a node ID from 0");
        return static_cast<std::int32_t>(*id);
    };
    h.headBone = bone("head_bone");
    h.neckBone = bone("neck_bone");
    if (h.neckBone >= 0 && h.neckBone == h.headBone) r.Fail("[head] neck_bone and head_bone name the same node");
    if (h.clump.empty() != h.hierarchyOfClump.empty()) r.Fail("[head] clump and hierarchy_of_clump go together");
    if (h.clump.empty()) {
        if (h.head.empty()) r.Fail("[head] needs head, the value holding the head's RwFrame, or clump, hierarchy_of_clump and head_bone");
        if (h.headBone >= 0 || h.neckBone >= 0) r.Fail("[head] head_bone and neck_bone go with a skinned clump");
    } else {
        if (!h.head.empty() || !h.neck.empty()) r.Fail("[head] names frames (head, neck) or a skinned clump, not both");
        if (h.headBone < 0) r.Fail("[head] a skinned clump needs head_bone, the head's node ID");
    }
    p.head = std::move(h);
}

void ReadFirstPerson(Reader& r, Profile& p) {
    const toml::table* t = r.Section("first_person");
    if (!t) return;
    FirstPerson fp;
    const auto name = [&r, t](const char* key) {
        const auto s = r.String(*t, key);
        if (s && !ValidName(*s)) r.Fail(std::string("[first_person] ") + key + " must be a name (letters, digits and _)");
        return s.value_or("");
    };
    const auto paths = [&r, t](const char* key) {
        std::vector<Path> out;
        try {
            for (const std::string& u : r.Strings(*t, key, true)) out.push_back(ParsePath(u));
        } catch (const std::invalid_argument& e) {
            r.Fail(std::string("[first_person] ") + key + ": " + e.what());
        }
        return out;
    };
    fp.hierarchy = name("hierarchy");
    fp.head = name("head");
    fp.hideAfter = name("hide_after");
    fp.headFrame = name("head_frame");
    fp.clump = name("clump");
    fp.hierarchyOfClump = name("hierarchy_of_clump");
    fp.hierarchyOfFrame = name("hierarchy_of_frame");
    if (const auto bone = r.Integer(*t, "head_bone")) {
        if (*bone < 0 || *bone > 0x7FFFFFFF) r.Fail("[first_person] head_bone must be a node ID from 0");
        fp.headBone = static_cast<std::int32_t>(*bone);
    }
    const bool packed = !fp.hierarchy.empty() || !fp.head.empty() || !fp.hideAfter.empty();
    const bool framed = !fp.headFrame.empty();
    const bool skinned = !fp.clump.empty() || !fp.hierarchyOfClump.empty() || !fp.hierarchyOfFrame.empty() || fp.headBone >= 0;
    if (static_cast<int>(packed) + static_cast<int>(framed) + static_cast<int>(skinned) != 1)
        r.Fail("[first_person] needs one head: hierarchy, head and hide_after (a packed hierarchy), head_frame (an RwFrame), or clump, "
               "hierarchy_of_clump or hierarchy_of_frame, and head_bone (a skinned clump)");
    if (packed) {
        if (fp.hierarchy.empty()) r.Fail("[first_person] needs hierarchy, the value holding the player's skinned hierarchy");
        if (fp.head.empty()) r.Fail("[first_person] needs head, the value lying at the head node's position in the hierarchy's matrices");
        if (fp.hideAfter.empty()) r.Fail("[first_person] needs hide_after, the function after which the game has posed the peds it draws");
        fp.kind = HeadKind::Packed;
    } else if (framed) {
        fp.kind = HeadKind::Frame;
    } else {
        if (fp.clump.empty() || fp.hierarchyOfClump.empty() == fp.hierarchyOfFrame.empty() || fp.headBone < 0)
            r.Fail("[first_person] a skinned clump needs clump, one of hierarchy_of_clump and hierarchy_of_frame, and head_bone");
        fp.kind = HeadKind::Skinned;
    }
    fp.position = name("position");
    if (fp.position.empty()) r.Fail("[first_person] needs position, the value lying at the player's position");
    fp.onlyWhile = paths("while");
    if (fp.onlyWhile.empty()) r.Fail("[first_person] needs while, the paths that read true while the view is the game's own camera");
    fp.outWhile = paths("out_while");
    if (const toml::node* n = r.Node(*t, "eye_offset_m")) {
        const toml::array* a = n->as_array();
        if (!a || a->size() != 3) r.Fail("[first_person] eye_offset_m must be [right, up, ahead] in metres");
        for (std::size_t i = 0; i < 3; ++i) {
            const auto v = (*a)[i].value<double>();
            if (!v || !std::isfinite(*v) || std::fabs(*v) > 1.0)
                r.Fail("[first_person] eye_offset_m must be [right, up, ahead] in metres, each within 1");
            fp.eyeOffsetM[i] = *v;
        }
    }
    fp.startOn = r.Bool(*t, "start_on").value_or(false);
    if (const auto nearClip = r.Number(*t, "near_clip_m")) {
        if (!(*nearClip >= 0.01 && *nearClip <= 1.0)) r.Fail("[first_person] near_clip_m must be from 0.01 to 1 metre");
        fp.nearClipM = *nearClip;
    }
    fp.setNearClip = name("set_near_clip");
    if ((fp.nearClipM > 0) != !fp.setNearClip.empty()) r.Fail("[first_person] near_clip_m and set_near_clip go together");
    fp.turnBodyWhile = paths("turn_body_while");
    fp.face = name("face");
    fp.player = name("player");
    fp.heading = name("heading");
    fp.faceUnless = paths("face_unless");
    if (fp.face.empty() != fp.player.empty() || fp.face.empty() != fp.heading.empty())
        r.Fail("[first_person] face, player and heading go together");
    if (fp.face.empty() && !fp.faceUnless.empty()) r.Fail("[first_person] face_unless goes with face");
    fp.lookX = name("look_x");
    fp.lookY = name("look_y");
    fp.lookSensitivity = name("look_sensitivity");
    fp.lookDegreesPerCount = r.Number(*t, "look_degrees_per_count").value_or(0);
    if (const auto invert = r.String(*t, "look_invert")) fp.lookInvert = PathIn(r, *invert, "[first_person] look_invert");
    fp.lookStillWhile = paths("look_still_while");
    fp.lookUnless = paths("look_unless");
    for (const std::string& v : r.Strings(*t, "look_behind", true)) {
        if (!ValidName(v)) r.Fail("[first_person] look_behind must hold names (letters, digits and _)");
        fp.lookBehind.push_back(v);
    }
    fp.lookBehindObject = name("look_behind_object");
    fp.lookBehindVtable = name("look_behind_vtable");
    if (fp.lookBehind.empty() != fp.lookBehindObject.empty() || fp.lookBehind.empty() != fp.lookBehindVtable.empty())
        r.Fail("[first_person] look_behind, look_behind_object and look_behind_vtable go together");
    const bool looks = !fp.lookX.empty();
    if (looks != !fp.lookY.empty() || looks != (fp.lookDegreesPerCount != 0))
        r.Fail("[first_person] look_x, look_y and look_degrees_per_count go together");
    if (looks && !(fp.lookDegreesPerCount > 0 && fp.lookDegreesPerCount <= 1))
        r.Fail("[first_person] look_degrees_per_count must be above 0 and at most 1 degree");
    if (!looks && (!fp.lookSensitivity.empty() || fp.lookInvert || !fp.lookStillWhile.empty() || !fp.lookUnless.empty() || !fp.lookBehind.empty()))
        r.Fail("[first_person] look_sensitivity, look_invert, look_still_while, look_unless and look_behind go with look_x");
    if (const toml::node* hold = r.Node(*t, "hold")) {
        const toml::array* list = hold->as_array();
        if (!list) r.Fail("[first_person] hold must be a list of { value, set }");
        for (const toml::node& n : *list) {
            const toml::table* w = n.as_table();
            if (!w) r.Fail("[first_person] hold must be a list of { value, set }");
            OnlyKeys(r, *w, {"value", "set"}, "[first_person] hold");
            HeldValue h;
            h.value = r.String(*w, "value").value_or("");
            if (!ValidName(h.value)) r.Fail("[first_person] hold needs value, a value name");
            const auto set = r.Integer(*w, "set");
            if (!set || *set < 0 || *set > 0xFF) r.Fail("[first_person] hold " + h.value + " needs set, a number from 0 to 255");
            h.set = static_cast<std::uint8_t>(*set);
            for (const HeldValue& other : fp.hold)
                if (other.value == h.value) r.Fail("[first_person] hold names " + h.value + " twice");
            fp.hold.push_back(std::move(h));
        }
    }
    if (const toml::table* w = SubTable(r, *t, "walk", "[first_person]")) {
        if (!p.cameraFrame.empty()) r.Fail("[first_person] walk is for the scene camera path");
        OnlyKeys(r, *w, {"control", "velocity", "player", "heading", "heading_goal", "shift_x", "shift_y", "pushed"}, "[first_person] walk");
        Walk walk;
        for (const auto& [key, to] : std::initializer_list<std::pair<const char*, std::string*>>{
                 {"control", &walk.control}, {"velocity", &walk.velocity}, {"player", &walk.player}, {"heading", &walk.heading},
                 {"heading_goal", &walk.headingGoal}, {"shift_x", &walk.shiftX}, {"shift_y", &walk.shiftY}, {"pushed", &walk.pushed}}) {
            *to = r.String(*w, key).value_or("");
            if (!ValidName(*to)) r.Fail(std::string("[first_person] walk needs ") + key + ", a name");
        }
        fp.walk = std::move(walk);
    }
    if (packed) {
        if (p.cameraFrame.empty()) r.Fail("[first_person] a packed hierarchy is for the [camera] frame path");
        if (!fp.turnBodyWhile.empty() && fp.heading.empty())
            r.Fail("[first_person] turn_body_while with a packed hierarchy needs heading (with face and player), the body's heading it turns from");
        if (fp.nearClipM > 0) r.Fail("[first_person] near_clip_m is for the scene camera path; the frame path keeps the game's near plane");
    } else {
        if (looks) r.Fail("[first_person] look_x is for a packed hierarchy on the [camera] frame path, where the view steers the player");
        if (!p.cameraFrame.empty())
            r.Fail("[first_person] head_frame and a skinned clump are for the scene camera path, not the [camera] frame path");
        if (!fp.face.empty()) r.Fail("[first_person] face goes with a packed hierarchy; a frame or skinned head turns the body with turn_body_while");
    }
    p.firstPerson = std::move(fp);
}

void ReadFrameRate(Reader& r, Profile& p) {
    const toml::table* t = r.Section("frame_rate");
    if (!t) return;
    FrameRate f;
    f.limit = r.String(*t, "limit").value_or("");
    if (f.limit.empty()) r.Fail("[frame_rate] needs limit, the value holding the frames per second the game's limiter waits for");
    if (const toml::node* raised = r.Node(*t, "while_raised")) {
        const toml::array* list = raised->as_array();
        if (!list) r.Fail("[frame_rate] while_raised must be a list of { value, set }");
        for (const toml::node& n : *list) {
            const toml::table* w = n.as_table();
            if (!w) r.Fail("[frame_rate] while_raised must be a list of { value, set }");
            OnlyKeys(r, *w, {"value", "set"}, "[frame_rate] while_raised");
            RaisedWrite rw;
            rw.value = r.String(*w, "value").value_or("");
            if (!ValidName(rw.value)) r.Fail("[frame_rate] while_raised needs value, a value name");
            const auto set = r.Integer(*w, "set");
            if (!set || *set < 0 || *set > 0xFFFFFFFFll) r.Fail("[frame_rate] while_raised " + rw.value + " needs set, a number from 0");
            rw.set = static_cast<std::uint32_t>(*set);
            f.whileRaised.push_back(std::move(rw));
        }
    }
    if (const toml::node* floors = r.Node(*t, "step_floors")) {
        const toml::array* list = floors->as_array();
        if (!list) r.Fail("[frame_rate] step_floors must be a list of { value, holds }");
        for (const toml::node& n : *list) {
            const toml::table* w = n.as_table();
            if (!w) r.Fail("[frame_rate] step_floors must be a list of { value, holds }");
            OnlyKeys(r, *w, {"value", "holds"}, "[frame_rate] step_floors");
            StepFloor sf;
            sf.value = r.String(*w, "value").value_or("");
            if (!ValidName(sf.value)) r.Fail("[frame_rate] step_floors needs value, a value name");
            const std::string holds = r.String(*w, "holds").value_or("");
            if (holds == "f32") sf.holds = Holds::F32;
            else if (holds == "f64") sf.holds = Holds::F64;
            else r.Fail("[frame_rate] step_floors " + sf.value + " needs holds, \"f32\" or \"f64\": what the operand points at");
            f.stepFloors.push_back(std::move(sf));
        }
        if (f.stepFloors.size() > kMostStepFloors)
            r.Fail("[frame_rate] step_floors names more than " + std::to_string(kMostStepFloors) + " floors");
    }
    const toml::node* fps = r.Node(*t, "fps");
    if (!fps) r.Fail("[frame_rate] needs fps: \"display\" for the display's refresh, or a number of frames per second");
    if (const auto word = fps->value<std::string>()) {
        if (*word != "display") r.Fail("[frame_rate] fps must be \"display\" or a number, not \"" + *word + "\"");
    } else if (const auto n = fps->value<std::int64_t>(); n && fps->is_integer()) {
        if (*n < 1 || *n > 1000) r.Fail("[frame_rate] fps must be from 1 to 1000, not " + std::to_string(*n));
        f.fps = static_cast<int>(*n);
    } else {
        r.Fail("[frame_rate] fps must be \"display\" or a whole number of frames per second");
    }
    if (const toml::node* whole = r.Node(*t, "whole_ms")) {
        const auto b = whole->value<bool>();
        if (!b || !whole->is_boolean()) r.Fail("[frame_rate] whole_ms must be true or false");
        f.wholeMs = *b;
    }
    p.frameRate = std::move(f);
}

void ReadFxaa(Reader& r, Profile& p) {
    const toml::table* t = r.Section("fxaa");
    if (!t) return;
    Fxaa x;
    const auto need = [&r, t](const char* key, const char* what) {
        const auto s = r.String(*t, key);
        if (!s || !ValidName(*s)) r.Fail(std::string("[fxaa] needs ") + key + ", " + what);
        return *s;
    };
    x.before = need("before", "the function the game calls after its 3D scene is drawn and before its HUD");
    x.device = need("device", "the value holding the game's IDirect3DDevice9");
    p.fxaa = std::move(x);
}

void ReadVideoModes(Reader& r, Profile& p) {
    const toml::table* t = r.Section("video_modes");
    if (!t) return;
    VideoModes v;
    const auto need = [&r, t](const char* key, const char* what) {
        const auto s = r.String(*t, key);
        if (!s || !ValidName(*s)) r.Fail(std::string("[video_modes] needs ") + key + ", " + what);
        return *s;
    };
    v.count = need("count", "the game's RwEngineGetNumVideoModes");
    v.info = need("info", "the game's RwEngineGetVideoModeInfo");
    v.set = need("set", "the game's RwEngineSetVideoMode");
    v.width = r.Strings(*t, "width", true);
    v.height = r.Strings(*t, "height", true);
    if (v.width.empty() || v.height.empty())
        r.Fail("[video_modes] needs width and height, the values the game keeps the screen's size in");
    p.videoModes = std::move(v);
}

void ReadWidescreen(Reader& r, Profile& p) {
    const toml::table* t = r.Section("widescreen");
    if (!t) return;
    Widescreen w;
    const auto need = [&r, t](const char* key, const char* what) {
        const auto s = r.String(*t, key);
        if (!s || !ValidName(*s)) r.Fail(std::string("[widescreen] needs ") + key + ", " + what);
        return *s;
    };
    const auto optionalName = [&r, t](const char* key, const char* what) {
        const std::string s = r.String(*t, key).value_or("");
        if (!s.empty() && !ValidName(s)) r.Fail(std::string("[widescreen] ") + key + " must name " + what);
        return s;
    };
    w.setViewWindow = need("set_view_window", "the game's RwCameraSetViewWindow");
    w.camera = optionalName("camera", "a value");
    if (w.camera.empty()) {
        if (!p.cameraFrame.empty())
            r.Fail("[widescreen] on the [camera] frame path needs camera, the value holding the RwCamera the game draws through");
        w.engine = need("engine", "the value holding RenderWare's engine instance");
        w.device = need("device", "the value lying at the engine's RwDevice");
    } else {
        if (p.cameraFrame.empty())
            r.Fail("[widescreen] camera is for a game drawn from a [camera] frame; a scene camera is widened as it begins its update");
        w.screenWidth = need("screen_width", "the i32 value the game keeps the screen's width in");
        w.screenHeight = need("screen_height", "the i32 value the game keeps the screen's height in");
        for (const char* key : {"engine", "device", "hud", "hud_text", "black_sides_while"})
            if (t->contains(key)) r.Fail(std::string("[widescreen] with camera draws the 2D as the game draws it, so it takes no ") + key);
    }
    w.frustum = optionalName("frustum", "a value");
    w.frustumAfter = optionalName("frustum_after", "a function");
    if (!w.frustumAfter.empty() && w.frustum.empty()) r.Fail("[widescreen] frustum_after needs frustum, the planes it works out");
    if (!w.camera.empty() && w.frustum.empty())
        r.Fail("[widescreen] with camera needs frustum, the planes the game culls against, or the widened sides are left empty");
    if (!w.camera.empty() && w.frustumAfter.empty())
        r.Fail("[widescreen] with camera widens its frustum after frustum_after, the function the game works the planes out in");
    if (const auto stride = r.Integer(*t, "frustum_stride")) {
        if (w.frustum.empty()) r.Fail("[widescreen] frustum_stride needs frustum");
        if (*stride < 12 || *stride > 64 || *stride % 4 != 0) r.Fail("[widescreen] frustum_stride must be 12 to 64, in whole floats");
        w.frustumStride = static_cast<int>(*stride);
    }
    if (w.camera.empty()) {
        w.hud = optionalName("hud", "a function");
        w.hudText = optionalName("hud_text", "a function");
        if (!w.hudText.empty() && w.hud.empty()) r.Fail("[widescreen] hud_text needs hud, the function the rest of the HUD is drawn in");
        for (const std::string& black : r.Strings(*t, "black_sides_while", true))
            w.blackSidesWhile.push_back(PathIn(r, black, "[widescreen] black_sides_while"));
        if (t->contains("black_sides_while") && w.blackSidesWhile.empty()) r.Fail("[widescreen] black_sides_while names no value");
    }
    p.widescreen = std::move(w);
}

// A section that is a capture for each of its keys, all of them needed.
template <typename Part>
std::optional<Part> ReadCaptures(Reader& r, const std::string& section, const std::vector<std::pair<const char*, std::string Part::*>>& keys) {
    const toml::table* t = r.Section(section.c_str());
    if (!t) return std::nullopt;
    Part part;
    for (const auto& [key, field] : keys) {
        const auto s = r.String(*t, key);
        if (!s) r.Fail("[" + section + "] needs " + key + ", a capture");
        part.*field = CaptureName(r, *s, "[" + section + "] " + key);
    }
    return part;
}

template <typename Part>
void CheckCaptures(Reader& r, const std::string& section, const std::optional<Part>& part,
                   const std::vector<std::pair<const char*, std::string Part::*>>& keys, const std::set<std::string>& captured) {
    if (!part) return;
    for (const auto& [key, field] : keys)
        if (!captured.count(*part.*field)) r.Fail("[" + section + "] " + key + " names " + *part.*field + ", which no [[find]] captures");
}

void ReadEntityCull(Reader& r, Profile& p) {
    p.entityCull = ReadCaptures(r, "entity_cull", EntityCullKeys());
    if (p.entityCull && !p.cameraFrame.empty()) r.Fail("[entity_cull] follows the scene camera's update, which a game drawn from a [camera] frame has none of");
}

void ReadGlow(Reader& r, Profile& p) {
    p.glow = ReadCaptures(r, "glow", GlowKeys());
    if (p.glow && (!p.widescreen || p.widescreen->device.empty())) r.Fail("[glow] draws through [widescreen] device, which the profile does not name");
}

// [names], [[find]] and [values]: what the game's code is searched for, and
// where each value lies from what that turns up.
void ReadPlaces(Reader& r, Profile& p) {
    if (const toml::table* names = r.Section("names")) {
        for (const std::string& value : Keys(*names)) {
            const toml::table* t = SubTable(r, *names, value.c_str(), "[names]");
            if (!t) continue;
            auto& out = p.names[value];
            for (const std::string& name : Keys(*t)) {
                if (!ValidName(name)) r.Fail("[names." + value + "] " + name + " is not a name (letters, digits and _)");
                out[name] = *r.Integer(*t, name.c_str());
            }
        }
    }
    for (const toml::table* t : r.List("find")) {
        const auto code = r.String(*t, "code");
        if (!code) r.Fail("[[find]] needs code, the shape it looks for");
        const std::string in = r.String(*t, "in").value_or("");
        const auto span = r.Integer(*t, "span");
        if (span && (*span <= 0 || *span > 0x10000)) r.Fail("[[find]] span must be from 1 to 0x10000 bytes");
        try {
            p.finds.push_back(find::Compile(*code, in, span ? static_cast<std::uint32_t>(*span) : 0));
        } catch (const std::invalid_argument& e) {
            r.Fail("[[find]] " + *code + ": " + e.what());
        }
    }
    if (const toml::table* values = r.Section("values"))
        for (const std::string& v : Keys(*values)) {
            if (!ValidName(v)) r.Fail("[values] '" + v + "' is not a name");
            const toml::table* spec = SubTable(r, *values, v.c_str(), "[values]");
            if (!spec) r.Fail("[values] " + v + " must be a table");
            p.values[v] = ParseValue(r, *spec, "[values] " + v);
        }
}

// The choices after a path's =, each a number or a name in [names.<value>].
void ResolveChoices(Reader& r, const Profile& p, Path& path) {
    const std::size_t eq = path.text.find('=');
    if (eq == std::string::npos) return;
    std::string rest = path.text.substr(eq + 1);
    std::size_t start = 0;
    for (;;) {
        const std::size_t bar = rest.find('|', start);
        const std::string item = rest.substr(start, bar == std::string::npos ? std::string::npos : bar - start);
        if (item.empty()) r.Fail("path '" + path.text + "' has an empty choice");
        std::int64_t number = 0;
        if (std::isdigit(static_cast<unsigned char>(item[0])) || item[0] == '-') {
            try {
                number = ParseInteger(item);
            } catch (const std::exception&) {
                r.Fail("path '" + path.text + "': '" + item + "' is not a number");
            }
        } else {
            const auto table = p.names.find(path.value);
            if (table == p.names.end()) r.Fail("path '" + path.text + "' names " + item + " but there is no [names." + path.value + "]");
            const auto found = table->second.find(item);
            if (found == table->second.end()) r.Fail("path '" + path.text + "': [names." + path.value + "] has no " + item);
            number = found->second;
        }
        path.oneOf.push_back(number);
        if (bar == std::string::npos) break;
        start = bar + 1;
    }
}

// Every path's choices, now that [names] is read.
void ResolvePaths(Reader& r, Profile& p) {
    const auto resolve = [&r, &p](Path& path) { ResolveChoices(r, p, path); };
    for (Gate& g : p.gates) {
        if (g.kind == Gate::Kind::Class || g.kind == Gate::Kind::ViewNear)
            r.Fail("the RenderWare backend has no class or view_near gates; compare a value with <value>=A|B instead");
        resolve(g.path);
        for (Path& u : g.unless) resolve(u);
        for (Path& u : g.unlessAny) resolve(u);
        if (g.kind != Gate::Kind::WhileTrue && g.kind != Gate::Kind::WhileFalse && !g.path.oneOf.empty())
            r.Fail("a gate comparing with a number takes a plain value, not " + g.path.text);
    }
    if (p.ads)
        for (Path& a : p.ads->aiming) resolve(a);
    if (p.collision && p.collision->inVehicle) resolve(*p.collision->inVehicle);
    if (p.reticle && p.reticle->onlyWhile) resolve(*p.reticle->onlyWhile);
    if (p.widescreen)
        for (Path& b : p.widescreen->blackSidesWhile) resolve(b);
    if (p.firstPerson) {
        for (std::vector<Path>* list : {&p.firstPerson->onlyWhile, &p.firstPerson->outWhile, &p.firstPerson->turnBodyWhile, &p.firstPerson->faceUnless,
                                        &p.firstPerson->lookStillWhile, &p.firstPerson->lookUnless})
            for (Path& u : *list) resolve(u);
        if (p.firstPerson->lookInvert) resolve(*p.firstPerson->lookInvert);
    }
}

// [zoom] base_deg, and what the backend does not carry.
void ReadZoom(Reader& r, Profile& p) {
    if (p.zoom.base) r.Fail("[zoom] base is not read by the RenderWare backend: name the FOV play is drawn at with base_deg");
    if (const toml::table* t = r.Section("zoom")) {
        if (const auto deg = r.Number(*t, "base_deg")) {
            if (!(*deg > 0 && *deg < 180)) r.Fail("[zoom] base_deg must be between 0 and 180 degrees");
            if (!p.zoom.enabled) r.Fail("[zoom] base_deg goes with zoom compensation on");
            if (!p.cameraFrame.empty() && p.cameraViewWindow.empty())
                r.Fail("[zoom] base_deg on the [camera] frame path needs [camera] view_window, the FOV it compares with");
            p.zoomBaseDeg = *deg;
        }
    }
    if (!p.follows.empty()) r.Fail("the RenderWare backend does not carry [[follow]] lights yet");
    if (!p.cameraFrame.empty() && p.head) r.Fail("the [camera] frame path turns no head yet");
    // The head's turn and the body's are worked out about Z; first person's eye and heading follow [world] up.
    if (p.yUp && p.head) r.Fail("[world] up = \"y\" turns no head yet");
    if (p.yUp && p.firstPerson && (!p.cameraFrame.empty() || !p.firstPerson->turnBodyWhile.empty() || p.firstPerson->walk))
        r.Fail("[world] up = \"y\" adds first person only on the scene camera path, with the body left to the game (no turn_body_while or walk)");
}

// Each name a shape needs is captured by an earlier one, and no name is
// captured twice. Returns every name captured.
std::set<std::string> CheckFinds(Reader& r, const Profile& p) {
    std::set<std::string> captured;
    for (const find::Shape& f : p.finds) {
        for (const std::string& n : find::Needs(f))
            if (!captured.count(n)) r.Fail("[[find]] " + f.code + " needs " + n + ", which no [[find]] before it captures");
        for (const std::string& n : find::Captures(f))
            if (!captured.insert(n).second) r.Fail("[[find]] " + f.code + " captures " + n + ", which an earlier [[find]] captures");
    }
    return captured;
}

void ReadLayout(Reader& r, Profile& p) {
    const toml::table* t = r.Section("layout");
    if (!t) return;
    for (const std::string& key : Keys(*t)) {
        const auto capture = r.String(*t, key.c_str());
        if (!capture) r.Fail("[layout] " + key + " must name a capture");
        p.layout[key] = CaptureName(r, *capture, "[layout] " + key);
    }
}

// The keys [layout] must have are there and capture something, and it has no other.
void CheckLayout(Reader& r, const Profile& p, const std::set<std::string>& captured) {
    std::set<std::string> needed;
    for (const std::vector<std::string>& keys :
         {LayoutFrame(), LayoutViewWindow(p), LayoutNearPlane(p), LayoutFrameTree(p), LayoutColPoint(p), LayoutHierarchy(p), LayoutHAnim(p)})
        needed.insert(keys.begin(), keys.end());
    for (const std::string& key : needed)
        if (!p.layout.count(key)) r.Fail("[layout] needs " + key + ", the capture holding where the game's RenderWare keeps it");
    for (const auto& [key, capture] : p.layout) {
        if (!needed.count(key)) r.Fail("[layout] " + key + " is not read by anything this profile turns on");
        if (!captured.count(capture)) r.Fail("[layout] " + key + " names " + capture + ", which no [[find]] captures");
    }
}

// Each value read is placed, each value placed is read, and each lies at captures.
void CheckValues(Reader& r, const Profile& p, const std::set<std::string>& captured, const std::vector<std::string>& used) {
    const auto capture = [&](const std::string& n, const std::string& where) {
        if (!captured.count(n)) r.Fail(where + " names " + n + ", which no [[find]] captures");
    };
    for (const std::string& v : used)
        if (!p.values.count(v)) r.Fail("the profile reads " + v + ", which [values] does not place");
    for (const auto& [name, v] : p.values) {
        const std::string where = "[values] " + name;
        if (std::find(used.begin(), used.end(), name) == used.end()) r.Fail(where + " is not read by anything");
        for (const std::string& n : v.at) capture(n, where + " at");
        if (!v.stride.empty()) capture(v.stride, where + " stride");
        for (const std::string& n : v.hops) capture(n, where + " hops");
        if (!v.mask.empty()) capture(v.mask, where + " mask");
        // A read follows the index, so a loop of indexes would never end.
        std::set<std::string> chain{name};
        for (const ValueSpec* at = &v; !at->index.empty();) {
            if (!chain.insert(at->index).second) r.Fail(where + " is indexed through " + at->index + " back to itself");
            const auto next = p.values.find(at->index);
            if (next == p.values.end()) break;
            at = &next->second;
        }
    }
    for (const std::string& f : FunctionsUsed(p)) capture(f, "the profile");
}

void CheckWidths(Reader& r, const Profile& p, const std::set<std::string>& captured) {
    for (const CameraCopy& c : p.copies) NeedWidth(r, p, {&c.value}, Width::Matrix, "[[camera_copy]]", "matrix");
    if (p.reticle) NeedWidth(r, p, {&p.reticle->x, &p.reticle->y}, Width::F32, "[reticle]", "f32");
    NeedWidth(r, p, {&p.cameraPointer}, Width::Ptr, "[camera] pointer", "ptr");
    if (p.videoModes) {
        for (const std::string& v : p.videoModes->width) NeedWidth(r, p, {&v}, Width::I32, "[video_modes] width", "i32");
        for (const std::string& v : p.videoModes->height) NeedWidth(r, p, {&v}, Width::I32, "[video_modes] height", "i32");
    }
    if (p.fxaa) NeedWidth(r, p, {&p.fxaa->device}, Width::Ptr, "[fxaa] device", "ptr");
    if (p.widescreen) {
        NeedWidth(r, p, {&p.widescreen->engine}, Width::Ptr, "[widescreen] engine", "ptr");
        NeedWidth(r, p, {&p.widescreen->camera}, Width::Ptr, "[widescreen] camera", "ptr");
        NeedWidth(r, p, {&p.widescreen->frustum}, Width::F32, "[widescreen] frustum", "f32");
        NeedWidth(r, p, {&p.widescreen->screenWidth, &p.widescreen->screenHeight}, Width::I32, "[widescreen] screen", "i32");
    }
    NeedWidth(r, p, {&p.cameraFrame}, Width::Ptr, "[camera] frame", "ptr");
    NeedWidth(r, p, {&p.cameraViewWindow, &p.cameraViewWindowHeight}, Width::F32, "[camera] view window", "f32");
    if (p.collision)
        NeedWidth(r, p, {&p.collision->ignoreEntity, &p.collision->player, &p.collision->vehicle}, Width::Ptr, "[collision]", "ptr");
    if (p.head) NeedWidth(r, p, {&p.head->head, &p.head->neck, &p.head->clump}, Width::Ptr, "[head]", "ptr");
    if (p.firstPerson) {
        const FirstPerson& fp = *p.firstPerson;
        NeedWidth(r, p, {&fp.hierarchy, &fp.player, &fp.headFrame, &fp.clump}, Width::Ptr, "[first_person]", "ptr");
        NeedWidth(r, p, {&fp.head, &fp.position, &fp.heading, &fp.lookSensitivity}, Width::F32, "[first_person]", "f32");
        NeedWidth(r, p, {&fp.lookX, &fp.lookY}, Width::I32, "[first_person]", "i32");
        NeedWidth(r, p, {&fp.lookBehindObject}, Width::Ptr, "[first_person]", "ptr");
        if (fp.walk) {
            NeedWidth(r, p, {&fp.walk->player}, Width::Ptr, "[first_person] walk", "ptr");
            NeedWidth(r, p, {&fp.walk->heading, &fp.walk->headingGoal, &fp.walk->shiftX, &fp.walk->shiftY, &fp.walk->pushed}, Width::F32, "[first_person] walk", "f32");
        }
        for (const HeldValue& h : fp.hold) {
            NeedWidth(r, p, {&h.value}, Width::U8, "[first_person] hold", "u8");
            const ValueSpec& spec = p.values.at(h.value);
            if (!spec.hops.empty() || !spec.index.empty() || !spec.mask.empty())
                r.Fail("[first_person] hold " + h.value + " is one byte at a fixed place: it takes no hops, index or mask");
        }
        std::vector<std::string> behindCaptures = fp.lookBehind;
        if (!fp.lookBehindVtable.empty()) behindCaptures.push_back(fp.lookBehindVtable);
        for (const std::string& n : behindCaptures)
            if (!captured.count(n)) r.Fail("[first_person] look_behind names " + n + ", which no [[find]] captures");
    }
}

// What [frame_rate] writes into the game's code: whole values, each of a
// width that holds what is written and written once.
void CheckFrameRateWrites(Reader& r, const Profile& p) {
    if (!p.frameRate) return;
    const Width w = p.values.at(p.frameRate->limit).width;
    if (w != Width::U32 && w != Width::I32) r.Fail("[frame_rate] limit " + p.frameRate->limit + " must have width u32 or i32");
    std::vector<std::string> written{p.frameRate->limit};
    for (const RaisedWrite& rw : p.frameRate->whileRaised) {
        const Width ww = p.values.at(rw.value).width;
        const std::uint64_t most = ww == Width::U8 ? 0xFF : ww == Width::U16 ? 0xFFFF : ww == Width::U32 ? 0xFFFFFFFF : 0;
        if (!most) r.Fail("[frame_rate] while_raised " + rw.value + " must have width u8, u16 or u32");
        if (rw.set > most) r.Fail("[frame_rate] while_raised " + rw.value + " sets " + std::to_string(rw.set) + ", more than its width holds");
        if (std::find(written.begin(), written.end(), rw.value) != written.end())
            r.Fail("[frame_rate] writes " + rw.value + " twice");
        written.push_back(rw.value);
    }
    for (const StepFloor& sf : p.frameRate->stepFloors) {
        if (p.values.at(sf.value).width != Width::U32)
            r.Fail("[frame_rate] step_floors " + sf.value + " must have width u32: it is the address of the floor in an instruction");
        if (std::find(written.begin(), written.end(), sf.value) != written.end())
            r.Fail("[frame_rate] writes " + sf.value + " twice");
        written.push_back(sf.value);
    }
    for (const std::string& v : written) {
        const ValueSpec& spec = p.values.at(v);
        if (!spec.hops.empty() || !spec.index.empty() || !spec.mask.empty())
            r.Fail("[frame_rate] " + v + " is written whole where it lies in the code: it takes no hops, index or mask");
    }
}

}  // namespace

std::size_t WidthBytes(Width w) {
    switch (w) {
        case Width::U8:
        case Width::I8:
            return 1;
        case Width::U16:
        case Width::I16:
            return 2;
        case Width::U32:
        case Width::I32:
        case Width::F32:
        case Width::Ptr:
            return 4;
        case Width::Matrix:
            return 0x40;
    }
    return 0;
}

Profile Parse(const std::string& text, const std::string& source) {
    Reader r(text, source);
    const uht::profile::PathRules<Path> rules{ParsePath, ParsePath};
    Profile p;
    uht::profile::ReadShared(r, "renderware", rules, p);
    ReadCamera(r, p);
    ReadReticle(r, p);
    ReadCollision(r, p);
    ReadHead(r, p);
    ReadFirstPerson(r, p);
    ReadFrameRate(r, p);
    ReadFxaa(r, p);
    ReadVideoModes(r, p);
    ReadWidescreen(r, p);
    ReadEntityCull(r, p);
    ReadGlow(r, p);
    ReadPlaces(r, p);
    ReadLayout(r, p);
    ResolvePaths(r, p);
    ReadZoom(r, p);
    const std::set<std::string> captured = CheckFinds(r, p);
    CheckLayout(r, p, captured);
    CheckCaptures(r, "entity_cull", p.entityCull, EntityCullKeys(), captured);
    CheckCaptures(r, "glow", p.glow, GlowKeys(), captured);
    const std::vector<std::string> used = ValuesUsed(p);
    CheckValues(r, p, captured, used);
    CheckWidths(r, p, captured);
    CheckFrameRateWrites(r, p);
    for (const auto& [value, table] : p.names) {
        (void)table;
        if (std::find(used.begin(), used.end(), value) == used.end()) r.Fail("[names." + value + "] names a value the profile never reads");
    }
    r.Finish();
    return p;
}

std::vector<std::string> ValuesUsed(const Profile& p) {
    std::set<std::string> out;
    const auto add = [&out](const Path& path) { out.insert(path.value); };
    for (const Gate& g : p.gates) {
        add(g.path);
        for (const Path& u : g.unless) add(u);
        for (const Path& u : g.unlessAny) add(u);
    }
    if (p.ads)
        for (const Path& a : p.ads->aiming) add(a);
    for (const CameraCopy& c : p.copies) out.insert(c.value);
    if (p.widescreen) {
        for (const std::string* v : {&p.widescreen->engine, &p.widescreen->device, &p.widescreen->frustum, &p.widescreen->camera,
                                     &p.widescreen->screenWidth, &p.widescreen->screenHeight})
            if (!v->empty()) out.insert(*v);
        for (const Path& b : p.widescreen->blackSidesWhile) add(b);
    }
    if (p.videoModes) {
        out.insert(p.videoModes->width.begin(), p.videoModes->width.end());
        out.insert(p.videoModes->height.begin(), p.videoModes->height.end());
    }
    if (p.reticle) {
        out.insert(p.reticle->x), out.insert(p.reticle->y);
        if (p.reticle->onlyWhile) add(*p.reticle->onlyWhile);
    }
    if (!p.cameraPointer.empty()) out.insert(p.cameraPointer);
    if (!p.cameraFrame.empty()) out.insert(p.cameraFrame);
    if (p.fxaa) out.insert(p.fxaa->device);
    if (!p.cameraViewWindow.empty()) out.insert(p.cameraViewWindow);
    if (!p.cameraViewWindowHeight.empty()) out.insert(p.cameraViewWindowHeight);
    if (p.frameRate) {
        out.insert(p.frameRate->limit);
        for (const RaisedWrite& rw : p.frameRate->whileRaised) out.insert(rw.value);
        for (const StepFloor& sf : p.frameRate->stepFloors) out.insert(sf.value);
    }
    if (p.collision) {
        for (const std::string* v : {&p.collision->ignoreEntity, &p.collision->player, &p.collision->vehicle})
            if (!v->empty()) out.insert(*v);
        if (p.collision->inVehicle) add(*p.collision->inVehicle);
    }
    if (p.head)
        for (const std::string* v : {&p.head->head, &p.head->neck, &p.head->clump})
            if (!v->empty()) out.insert(*v);
    if (p.firstPerson) {
        const FirstPerson& fp = *p.firstPerson;
        for (const std::string* v : {&fp.hierarchy, &fp.head, &fp.position, &fp.player, &fp.heading, &fp.headFrame, &fp.clump, &fp.lookX, &fp.lookY,
                                     &fp.lookSensitivity})
            if (!v->empty()) out.insert(*v);
        for (const std::vector<Path>* list : {&fp.onlyWhile, &fp.outWhile, &fp.turnBodyWhile, &fp.faceUnless, &fp.lookStillWhile, &fp.lookUnless})
            for (const Path& u : *list) add(u);
        if (fp.lookInvert) add(*fp.lookInvert);
        if (!fp.lookBehindObject.empty()) out.insert(fp.lookBehindObject);
        for (const HeldValue& h : fp.hold) out.insert(h.value);
        if (fp.walk)
            for (const std::string* v : {&fp.walk->player, &fp.walk->heading, &fp.walk->headingGoal, &fp.walk->shiftX, &fp.walk->shiftY, &fp.walk->pushed}) out.insert(*v);
    }
    for (std::size_t before = 0; before != out.size();) {
        before = out.size();
        for (const auto& [name, v] : p.values)
            if (out.count(name) && !v.index.empty()) out.insert(v.index);
    }
    return {out.begin(), out.end()};
}

std::vector<std::string> LayoutFrame() { return {"frame_modelling", "frame_ltm"}; }

std::vector<std::string> LayoutViewWindow(const Profile& p) {
    if (!p.cameraFrame.empty()) return {};
    return {"camera_view_window"};
}

std::vector<std::string> LayoutNearPlane(const Profile& p) {
    if (!p.glow && (!p.firstPerson || p.firstPerson->setNearClip.empty())) return {};
    return {"camera_near_plane"};
}

std::vector<std::string> LayoutFrameTree(const Profile& p) {
    const bool walked = p.firstPerson && (p.firstPerson->kind == HeadKind::Frame || !p.firstPerson->hierarchyOfFrame.empty());
    if (!(p.head && !p.head->head.empty()) && !walked) return {};
    return {"frame_root", "frame_child", "frame_next"};
}

std::vector<std::string> LayoutColPoint(const Profile& p) {
    if (!p.collision) return {};
    return {"col_point_normal"};
}

std::vector<std::string> LayoutHierarchy(const Profile& p) {
    if (!p.firstPerson || p.firstPerson->kind != HeadKind::Packed) return {};
    return {"hierarchy_count", "hierarchy_matrices", "hierarchy_nodes", "hierarchy_node_size", "hierarchy_node_flags", "hierarchy_matrix_size"};
}

std::vector<std::string> LayoutHAnim(const Profile& p) {
    if (!(p.head && !p.head->clump.empty()) && !(p.firstPerson && p.firstPerson->kind == HeadKind::Skinned)) return {};
    return {"hanim_flags", "hanim_count", "hanim_matrices", "hanim_nodes", "hanim_parent_frame", "hanim_node_size", "hanim_node_flags"};
}

std::vector<std::pair<const char*, std::string EntityCull::*>> EntityCullKeys() {
    return {{"render", &EntityCull::render},
            {"sphere_test", &EntityCull::sphereTest},
            {"box_test", &EntityCull::boxTest},
            {"set_angles", &EntityCull::setAngles},
            {"set_corners", &EntityCull::setCorners},
            {"set_planes", &EntityCull::setPlanes},
            {"set_sphere", &EntityCull::setSphere},
            {"volume", &EntityCull::volume},
            {"sphere", &EntityCull::sphere},
            {"matrix", &EntityCull::matrix},
            {"far", &EntityCull::farDistance},
            {"entity_sphere", &EntityCull::entitySphere},
            {"entity_first_plane", &EntityCull::entityFirstPlane},
            {"entity_flags", &EntityCull::entityFlags},
            {"entity_last_drawn", &EntityCull::entityLastDrawn}};
}

std::vector<std::pair<const char*, std::string Glow::*>> GlowKeys() {
    return {{"draw", &Glow::draw},
            {"sprite", &Glow::sprite},
            {"sprite_return", &Glow::spriteReturn},
            {"position", &Glow::position},
            {"flags", &Glow::flags},
            {"distance", &Glow::distance},
            {"depth_scale", &Glow::depthScale},
            {"depth_shift", &Glow::depthShift}};
}

std::vector<std::string> FunctionsUsed(const Profile& p) {
    std::vector<std::string> out;
    if (!p.poseAt.empty()) out.push_back(p.poseAt);
    if (!p.poseAfter.empty()) out.push_back(p.poseAfter), out.push_back(p.putBackAfter);
    if (p.collision) out.push_back(p.collision->lineOfSight);
    if (p.fxaa) out.push_back(p.fxaa->before);
    if (p.videoModes) out.push_back(p.videoModes->count), out.push_back(p.videoModes->info), out.push_back(p.videoModes->set);
    if (p.widescreen) {
        out.push_back(p.widescreen->setViewWindow);
        if (!p.widescreen->hud.empty()) out.push_back(p.widescreen->hud);
        if (!p.widescreen->hudText.empty()) out.push_back(p.widescreen->hudText);
        if (!p.widescreen->frustumAfter.empty()) out.push_back(p.widescreen->frustumAfter);
    }
    if (p.entityCull)
        for (const std::string EntityCull::*f : {&EntityCull::render, &EntityCull::sphereTest, &EntityCull::boxTest, &EntityCull::setAngles,
                                                 &EntityCull::setCorners, &EntityCull::setPlanes, &EntityCull::setSphere})
            out.push_back(*p.entityCull.*f);
    if (p.glow) out.push_back(p.glow->draw), out.push_back(p.glow->sprite);
    if (p.head && !p.head->hierarchyOfClump.empty()) out.push_back(p.head->hierarchyOfClump);
    if (p.firstPerson)
        for (const std::string* f : {&p.firstPerson->hideAfter, &p.firstPerson->face, &p.firstPerson->hierarchyOfClump, &p.firstPerson->hierarchyOfFrame,
                                     &p.firstPerson->setNearClip})
            if (!f->empty()) out.push_back(*f);
    if (p.firstPerson && p.firstPerson->walk) out.push_back(p.firstPerson->walk->control), out.push_back(p.firstPerson->walk->velocity);
    return out;
}

Profile Load(const std::wstring& dir, const std::wstring& exeName) {
    if (auto p = uht::profile::Find<Profile>(dir, exeName, Parse)) return std::move(*p);
    throw std::runtime_error("no profile in " + uht::profile::Narrow(dir) + " names " + uht::profile::Narrow(exeName) +
                             "; the RenderWare backend reads each game's menus, cutscenes and camera from its profile");
}

}  // namespace uht::rw::profile
