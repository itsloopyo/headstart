// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "profile.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <set>
#include <stdexcept>

namespace uht::criterion::profile {
namespace {

using uht::profile::Reader;

// The features [absent] may name, as the feature lines name them.
constexpr const char* kAbsent[] = {"first-person", "ads"};
// The most [cull] widen_deg may open each side of the culled view by.
constexpr double kMostWidenDeg = 30.0;

// Fails on a key of `t` that is not in `keys`.
void OnlyKeys(const Reader& r, const toml::table& t, std::initializer_list<const char*> keys, const std::string& where) {
    for (const auto& [key, node] : t) {
        bool known = false;
        for (const char* k : keys) known = known || key.str() == k;
        if (!known) r.Fail(where + " has no key '" + std::string(key.str()) + "'");
    }
}

std::string RequiredString(const Reader& r, const toml::table& t, const char* key, const std::string& where) {
    const toml::node* node = t.get(key);
    if (!node) r.Fail(where + " needs " + key);
    const auto value = node->value<std::string>();
    if (!value || value->empty()) r.Fail(where + " " + key + " must be a string that is not empty");
    return *value;
}

std::int64_t RequiredInteger(const Reader& r, const toml::table& t, const char* key, const std::string& where, std::int64_t least,
                             std::int64_t most) {
    const toml::node* node = t.get(key);
    if (!node) r.Fail(where + " needs " + key);
    const auto value = node->value<std::int64_t>();
    if (!value || !node->is_integer() || *value < least || *value > most)
        r.Fail(where + " " + key + " must be a whole number from " + std::to_string(least) + " to " + std::to_string(most));
    return *value;
}

scan::Pattern Bytes(const Reader& r, const std::string& text, const std::string& where) {
    try {
        return scan::Parse(text);
    } catch (const std::invalid_argument& e) {
        r.Fail(where + ": " + e.what());
    }
}

GateValue ParseValue(const Reader& r, const std::string& name, const toml::table& t) {
    const std::string where = "[values." + name + "]";
    GateValue v;
    v.name = name;
    v.why = RequiredString(r, t, "why", where);
    const std::string recipe = RequiredString(r, t, "recipe", where);
    if (recipe == "pushed_string_store") {
        OnlyKeys(r, t, {"recipe", "why", "string", "store", "window", "mask"}, where);
        v.recipe = GateValue::Recipe::kPushedStringStore;
        v.text = RequiredString(r, t, "string", where);
        v.store = Bytes(r, RequiredString(r, t, "store", where), where + " store");
        v.window = static_cast<std::size_t>(RequiredInteger(r, t, "window", where, 1, 256));
    } else if (recipe == "flag_word") {
        OnlyKeys(r, t, {"recipe", "why", "mask"}, where);
        v.recipe = GateValue::Recipe::kFlagWord;
        if (!t.get("mask")) r.Fail(where + " needs mask, the bits of the flag word that hold the pose off");
    } else if (recipe == "function_store") {
        OnlyKeys(r, t, {"recipe", "why", "string", "mask", "object_made_by"}, where);
        v.recipe = GateValue::Recipe::kFunctionStore;
        v.text = RequiredString(r, t, "string", where);
        if (t.get("object_made_by")) {
            if (t.get("mask")) r.Fail(where + " a value that names an object (object_made_by) takes no mask");
            v.objectMadeBy = RequiredString(r, t, "object_made_by", where);
        }
    } else {
        r.Fail(where + " recipe '" + recipe + "': the Criterion backend knows pushed_string_store, flag_word and function_store");
    }
    if (t.get("mask")) v.mask = static_cast<std::uint32_t>(RequiredInteger(r, t, "mask", where, 1, 0xFFFFFFFFll));
    return v;
}

CameraConstant ParseCameraConstant(Reader& r, const toml::table& t) {
    CameraConstant c;
    const auto name = r.String(t, "name");
    if (!name || name->empty()) r.Fail("[[camera_constant]] needs a name");
    c.name = *name;
    const std::string where = "[[camera_constant]] '" + c.name + "' ";
    const auto shader = r.String(t, "shader");
    if (shader == "vertex") c.shader = CameraConstant::Shader::kVertex;
    else if (shader == "pixel") c.shader = CameraConstant::Shader::kPixel;
    else r.Fail(where + "shader: give \"vertex\" or \"pixel\"");
    const auto layout = r.String(t, "layout");
    if (layout == "rows") c.layout = projection::Layout::kRows;
    else if (layout == "columns") c.layout = projection::Layout::kColumns;
    else r.Fail(where + "layout: give \"rows\" (out = v.x c0 + v.y c1 + v.z c2 + v.w c3) or \"columns\" (out.i = dot(c_i, v))");
    const auto maps = r.String(t, "maps");
    if (maps == "into_clip") c.maps = CameraConstant::Maps::kIntoClip;
    else if (maps == "from_clip") c.maps = CameraConstant::Maps::kFromClip;
    else if (maps == "from_main_clip") c.maps = CameraConstant::Maps::kFromMainClip;
    else r.Fail(where + "maps: give \"into_clip\", \"from_clip\" or \"from_main_clip\"");
    return c;
}

Cull ParseCull(Reader& r, const toml::table& t) {
    Cull c;
    const auto job = r.String(t, "frustum_job");
    if (!job || job->empty()) r.Fail("[cull] needs frustum_job, the name the game gives its frustum test job");
    c.frustumJob = *job;
    const auto view = r.String(t, "render_view");
    if (!view || view->empty()) r.Fail("[cull] needs render_view, the name of the constant slot the render list fills with its view-projection");
    c.renderView = *view;
    const auto widen = r.Number(t, "widen_deg");
    if (!widen || !std::isfinite(*widen) || *widen < 0.0 || *widen > kMostWidenDeg)
        r.Fail("[cull] needs widen_deg, how far the culled view's sides open past the drawn view's, from 0 to 30 degrees");
    c.widenDeg = *widen;
    return c;
}

// [gates]: each name gates (true) or is only logged (false), read through
// [values.<name>]; every [values.<name>] is named in [gates].
std::vector<GateValue> ParseGates(Reader& r) {
    std::vector<GateValue> out;
    std::set<std::string> named;
    if (const toml::table* gates = r.Section("gates")) {
        const toml::table* values = r.Section("values");
        for (const auto& [key, node] : *gates) {
            const std::string name(key.str());
            const auto on = r.Bool(*gates, name.c_str());
            const toml::node* value = values ? values->get(name) : nullptr;
            if (!value || !value->as_table()) r.Fail("[gates] " + name + " has no [values." + name + "] table to read it through");
            if (values) r.Node(*values, name.c_str());
            GateValue v = ParseValue(r, name, *value->as_table());
            v.gates = *on;
            out.push_back(std::move(v));
            named.insert(name);
        }
    }
    if (const toml::table* values = r.Section("values"))
        for (const auto& [key, node] : *values)
            if (!named.count(std::string(key.str())))
                r.Fail("[values." + std::string(key.str()) + "] is named in no [gates] key (true gates, false only logs it)");
    return out;
}

std::map<std::string, std::string> ParseAbsent(Reader& r, const toml::table& t) {
    std::map<std::string, std::string> absent;
    for (const auto& [key, node] : t) {
        const std::string name(key.str());
        if (std::find(std::begin(kAbsent), std::end(kAbsent), name) == std::end(kAbsent))
            r.Fail("[absent] " + name + " is not a feature [absent] can name");
        const std::string why = r.String(t, name.c_str()).value_or(std::string{});
        if (why.empty()) r.Fail("[absent] " + name + " must say why the game goes without it");
        absent[name] = why;
    }
    return absent;
}

}  // namespace

Profile Parse(const std::string& text, const std::string& source) {
    Reader r(text, source);
    Profile p;
    uht::profile::ReadSharedNoPath(r, "criterion", "the Criterion backend reads nothing by name", p);
    // The backend has no world query to hold a lean with.
    if (const toml::table* collision = r.Section("collision"))
        if (const auto enabled = r.Bool(*collision, "enabled"); enabled && *enabled)
            r.Fail("[collision] enabled: the Criterion backend has no world query to keep a lean out of walls");
    for (const toml::table* t : r.List("camera_constant")) {
        CameraConstant c = ParseCameraConstant(r, *t);
        for (const CameraConstant& other : p.cameraConstants)
            if (other.name == c.name && other.shader == c.shader) r.Fail("[[camera_constant]] '" + c.name + "' is named twice for the same shader");
        p.cameraConstants.push_back(std::move(c));
    }
    if (const toml::table* t = r.Section("cull")) p.cull = ParseCull(r, *t);
    p.gateValues = ParseGates(r);
    if (const toml::table* t = r.Section("absent")) p.absent = ParseAbsent(r, *t);
    r.Finish();
    return p;
}

Profile Load(const std::wstring& dir, const std::wstring& exeName) {
    if (std::optional<Profile> p = uht::profile::Find<Profile>(dir, exeName, Parse)) return std::move(*p);
    throw std::runtime_error("no profile in " + uht::profile::Narrow(dir) + " names " + uht::profile::Narrow(exeName));
}

}  // namespace uht::criterion::profile
