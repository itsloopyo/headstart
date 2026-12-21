// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "profile.h"

#include <Windows.h>

#include <cmath>
#include <stdexcept>

namespace uht::exported::profile {
namespace {

using uht::profile::Reader;

const uht::profile::PathRules<Path> kRules{
    [](const std::string& text) { return ParsePath(text); },
    [](const std::string& text) { return ParsePath(text); },
};

// A key's text, empty when the key is not there.
std::string Text(Reader& r, const toml::table& t, const char* key) { return r.String(t, key).value_or(std::string{}); }

Path ParseText(Reader& r, const std::string& text) { return uht::profile::detail::ParseWith(r, kRules.path, text); }

Path Required(Reader& r, const toml::table& t, const char* key, const char* where) {
    const auto text = r.String(t, key);
    if (!text) r.Fail(std::string(where) + " needs " + key);
    return ParseText(r, *text);
}

std::optional<Path> Optional(Reader& r, const toml::table& t, const char* key) {
    const auto text = r.String(t, key);
    if (!text) return std::nullopt;
    return ParseText(r, *text);
}

// The index of a path that is a hook argument and nothing more.
int BareArg(Reader& r, const Path& p, const char* what) {
    if (p.root != Path::Root::Arg || !p.steps.empty() || p.read != ReadAs::None || p.mask || !p.maskName.empty() || !p.contains.empty())
        r.Fail(std::string(what) + " must be a hook argument alone (argN), not " + p.text);
    return p.arg;
}

Type TypeWord(Reader& r, const std::string& word) {
    static const std::pair<const char*, Type> kWords[] = {
        {"void", {Kind::Void, 0, "void"}},     {"bool", {Kind::Bool, 1, "bool"}},  {"i8", {Kind::Int, 1, "i8"}},
        {"u8", {Kind::UInt, 1, "u8"}},         {"i16", {Kind::Int, 2, "i16"}},     {"u16", {Kind::UInt, 2, "u16"}},
        {"i32", {Kind::Int, 4, "i32"}},        {"u32", {Kind::UInt, 4, "u32"}},    {"i64", {Kind::Int, 8, "i64"}},
        {"u64", {Kind::UInt, 8, "u64"}},       {"f32", {Kind::Float, 4, "f32"}},   {"f64", {Kind::Double, 8, "f64"}},
        {"ptr", {Kind::Pointer, kPointerSize, "ptr"}},
    };
    for (const auto& [name, type] : kWords)
        if (word == name) return type;
    r.Fail("'" + word + "' is not a type (void bool i8 u8 i16 u16 i32 u32 i64 u64 f32 f64 ptr)");
}

Patch ReadPatch(Reader& r, const toml::table& t, const std::string& where) {
    const std::string patch = r.String(t, "patch").value_or(std::string("detour"));
    if (patch == "detour") return Patch::Detour;
    if (patch == "callers") return Patch::Callers;
    if (patch == "pointers") return Patch::Pointers;
    r.Fail(where + " patch must be detour, callers or pointers, not " + patch);
}

Axis ReadAxis(Reader& r, const std::string& word) {
    Axis a;
    std::string w = word;
    if (!w.empty() && (w[0] == '-' || w[0] == '+')) {
        a.sign = w[0] == '-' ? -1 : 1;
        w.erase(0, 1);
    }
    if (w == "x") a.component = 0;
    else if (w == "y") a.component = 1;
    else if (w == "z") a.component = 2;
    else r.Fail("[view] axes takes x, y or z, signed, not " + word);
    return a;
}

Recipe ReadSymbol(Reader& r, const toml::table& t, const std::vector<Recipe>& before) {
    Recipe s;
    s.name = Text(r, t, "name");
    if (s.name.empty()) r.Fail("[[symbol]] needs a name");
    for (const Recipe& other : before)
        if (other.name == s.name) r.Fail("two [[symbol]] rows are named " + s.name);
    s.module = Text(r, t, "module");
    s.sig.member = r.Bool(t, "member").value_or(false);
    s.sig.type = TypeWord(r, r.String(t, "returns").value_or(std::string("void")));
    for (const std::string& w : r.Strings(t, "params")) s.sig.params.push_back(TypeWord(r, w));
    if (s.sig.member && (s.sig.params.empty() || s.sig.params.front().kind != Kind::Pointer))
        r.Fail("[[symbol]] " + s.name + " is a member function, so its first param is the ptr `this`");
    if (s.sig.member) s.sig.params.erase(s.sig.params.begin());
    s.usesString = Text(r, t, "uses_string");
    s.memberCallIn = Text(r, t, "member_call_in");
    s.klass = Text(r, t, "class");
    s.after = Text(r, t, "after");
    s.overrides = Text(r, t, "overrides");
    s.slotCalledBy = Text(r, t, "slot_called_by");
    s.importThunk = Text(r, t, "import_thunk");
    s.calledIn = Text(r, t, "called_in");
    const auto call = r.Integer(t, "call");
    if (s.calledIn.empty() != !call)
        r.Fail("[[symbol]] " + s.name + " called_in and call go together: the call-th function called_in calls");
    if (call && (*call < 1 || *call > 64))
        r.Fail("[[symbol]] " + s.name + " call counts from 1 (at most 64), not " + std::to_string(*call));
    if (call) s.call = static_cast<int>(*call);
    const int slotWays = !s.after.empty() + !s.overrides.empty() + !s.slotCalledBy.empty();
    const bool byClass = !s.klass.empty() && slotWays == 1;
    const bool bare = s.klass.empty() && slotWays == 0;
    const int ways = !s.usesString.empty() + !s.memberCallIn.empty() + byClass + !s.importThunk.empty() + !s.calledIn.empty();
    if (ways != 1 || (!byClass && !bare))
        r.Fail("[[symbol]] " + s.name + " is found one way: uses_string, member_call_in, import_thunk, called_in, or class with "
               "one of after, overrides and slot_called_by");
    if (!s.after.empty() && s.after.find("::") == std::string::npos)
        r.Fail("[[symbol]] " + s.name + " after names a virtual function as Class::function, not " + s.after);
    if (!s.overrides.empty() && s.overrides.find("::") == std::string::npos)
        r.Fail("[[symbol]] " + s.name + " overrides names a virtual function as Class::function, not " + s.overrides);
    if (!s.overrides.empty() && s.overrides.substr(0, s.overrides.rfind("::")) == s.klass)
        r.Fail("[[symbol]] " + s.name + " overrides names a function of " + s.klass + " itself, not of a base it overrides");
    if (!s.module.empty() && !s.calledIn.empty())
        r.Fail("[[symbol]] " + s.name + " module is for uses_string, class and import_thunk; called_in reads the module " + s.calledIn +
               " is in");
    if (!s.module.empty() && !s.memberCallIn.empty())
        r.Fail("[[symbol]] " + s.name + " module is for uses_string, class and import_thunk; member_call_in reads the module " +
               s.memberCallIn + " is in");
    return s;
}

Member ReadMember(Reader& r, const toml::table& t, const std::vector<Member>& before) {
    Member m;
    m.name = Text(r, t, "name");
    m.in = Text(r, t, "in");
    if (m.name.empty() || m.in.empty()) r.Fail("[[member]] needs name and in");
    for (const Member& other : before)
        if (other.name == m.name) r.Fail("two [[member]] rows are named " + m.name);
    m.module = Text(r, t, "module");
    m.passedTo = Text(r, t, "passed_to");
    m.printed = Text(r, t, "printed");
    m.base = Text(r, t, "base");
    m.copyOf = Text(r, t, "copy_of");
    m.bit = Text(r, t, "bit");
    if (!m.bit.empty() && m.bit != "saved_and_cleared") r.Fail("[[member]] " + m.name + " bit can only be \"saved_and_cleared\"");
    m.object = Text(r, t, "object");
    if (!m.object.empty() && m.object != "called_virtually")
        r.Fail("[[member]] " + m.name + " object can only be \"called_virtually\"");
    m.variable = Text(r, t, "variable");
    m.getterOf = Text(r, t, "getter_of");
    if (m.variable.empty() != m.getterOf.empty()) r.Fail("[[member]] " + m.name + " takes variable and getter_of together");
    if (!m.passedTo.empty() + !m.printed.empty() + !m.base.empty() + !m.copyOf.empty() + !m.bit.empty() + !m.object.empty() +
            !m.variable.empty() !=
        1)
        r.Fail("[[member]] " + m.name + " is found one way: passed_to, printed, base, copy_of, bit, object or variable");
    if (!m.module.empty() && m.base.empty() && m.variable.empty())
        r.Fail("[[member]] " + m.name + " module is for base and variable; passed_to, printed, copy_of and object read the module "
               "function `in` is in, bit the module the global `in` is in");
    return m;
}

void ReadView(Reader& r, View& view) {
    const toml::table* v = r.Section("view");
    if (!v) r.Fail("a profile needs [view]: the function that places the camera and where the camera is");
    view.hook = Text(r, *v, "hook");
    if (view.hook.empty()) r.Fail("[view] needs hook");
    view.patch = ReadPatch(r, *v, "[view]");
    view.callersCalling = r.Strings(*v, "callers_calling");
    if (!view.callersCalling.empty() && view.patch != Patch::Callers)
        r.Fail("[view] callers_calling chooses call sites, so it needs patch = \"callers\"");
    const std::vector<std::string> axes = r.Strings(*v, "axes");
    if (axes.size() != 3) r.Fail("[view] axes names the game's axes along forward, right and up: three of x, y, z, signed");
    bool seen[3] = {};
    for (std::size_t i = 0; i < 3; ++i) {
        view.axes[i] = ReadAxis(r, axes[i]);
        if (seen[view.axes[i].component]) r.Fail("[view] axes names one axis twice");
        seen[view.axes[i].component] = true;
    }
    view.unitsPerMetre = r.Number(*v, "units_per_metre").value_or(1.0);
    if (!(view.unitsPerMetre > 0)) r.Fail("[view] units_per_metre must be above 0");
    view.position = Required(r, *v, "position", "[view]");
    const auto forward = Optional(r, *v, "forward");
    const auto backward = Optional(r, *v, "backward");
    if (forward.has_value() == backward.has_value()) r.Fail("[view] needs forward or backward, one of them");
    view.forward = forward ? *forward : *backward;
    view.backward = backward.has_value();
    view.up = Required(r, *v, "up", "[view]");
    view.right = Optional(r, *v, "right");
    view.fov = Optional(r, *v, "fov");
    if (view.fov) {
        const std::string axis = Text(r, *v, "fov_axis");
        if (axis != "vertical" && axis != "horizontal") r.Fail("[view] fov_axis must be vertical or horizontal, the way fov spans the screen");
        view.verticalFov = axis == "vertical";
    }
    view.getFov = Text(r, *v, "get_fov");
    view.setFov = Text(r, *v, "set_fov");
    view.weaponMatrix = Text(r, *v, "weapon_matrix");
    view.weaponProjection = Text(r, *v, "weapon_projection");
    if (view.weaponMatrix.empty() != view.weaponProjection.empty())
        r.Fail("[view] weapon_matrix and weapon_projection find what fits the weapon to its own FOV together: give both or neither");
    if (!view.weaponMatrix.empty()) {
        view.weaponScale = r.Number(*v, "weapon_scale").value_or(1.0);
        if (!(view.weaponScale > 0) || !(view.weaponScale <= 1)) r.Fail("[view] weapon_scale is the share of its size the weapon is drawn at, above 0 and up to 1");
    }
    if (view.getFov.empty() != view.setFov.empty()) r.Fail("[view] get_fov and set_fov draw GameFov together: give both or neither");
    if (!view.setFov.empty() && !view.fov) r.Fail("[view] set_fov needs fov, the FOV the view is drawn at");
    view.camera = Optional(r, *v, "camera");
    for (const toml::table* t : r.List("copy")) {
        View::Copy c{Required(r, *t, "position", "[[copy]]"), Required(r, *t, "forward", "[[copy]]"), Required(r, *t, "up", "[[copy]]"),
                     Optional(r, *t, "right"), r.Strings(*t, "tracked_during")};
        view.copies.push_back(std::move(c));
    }
}

// `component` is the light's argument, read by the shared [[follow]] reader.
Follow ReadFollow(Reader& r, const toml::table& t, const Path& component) {
    Follow f;
    if (t.contains("screen_x")) {
        for (const char* key : {"hook", "patch", "direction", "backward", "position_hook", "position", "position_of", "position_at",
                                "also", "reach_m", "within_deg"})
            if (t.contains(key))
                r.Fail(std::string("[[follow]] screen_x is a beam the game draws on the screen, which has no ") + key);
        f.component = component;
        f.screenX = Required(r, t, "screen_x", "[[follow]]");
        f.screenY = Required(r, t, "screen_y", "[[follow]] screen_x");
        f.screenXPer = r.Number(t, "screen_x_per").value_or(0);
        f.screenYPer = r.Number(t, "screen_y_per").value_or(0);
        if (!std::isfinite(f.screenXPer) || !std::isfinite(f.screenYPer) || f.screenXPer == 0 || f.screenYPer == 0)
            r.Fail("[[follow]] screen_x needs screen_x_per and screen_y_per, how far each moves the beam per tangent of its "
                   "angle off the view's centre, signed, not 0");
        f.classes = r.Strings(t, "classes", true);
        return f;
    }
    for (const char* key : {"screen_y", "screen_x_per", "screen_y_per"})
        if (t.contains(key)) r.Fail(std::string("[[follow]] ") + key + " needs screen_x");
    f.object = BareArg(r, component, "[[follow]] component");
    f.hook = Text(r, t, "hook");
    f.patch = ReadPatch(r, t, "[[follow]]");
    if (f.hook.empty()) r.Fail("[[follow]] needs hook, the function that sets the light's direction");
    f.direction = BareArg(r, Required(r, t, "direction", "[[follow]]"), "[[follow]] direction");
    f.backward = r.Bool(t, "backward").value_or(false);
    f.positionHook = Text(r, t, "position_hook");
    if (const auto pos = Optional(r, t, "position")) f.position = BareArg(r, *pos, "[[follow]] position");
    else if (!f.positionHook.empty()) r.Fail("[[follow]] position_hook needs position, the argument it is handed");
    f.positionOf = Text(r, t, "position_of");
    f.positionAt = Optional(r, t, "position_at");
    if (f.positionOf.empty() == !f.positionAt.has_value())
        r.Fail("[[follow]] needs one of position_of, a getter of the light's place, and position_at, a path to it, to tell a "
               "carried light");
    for (const std::string& a : r.Strings(t, "also")) f.also.push_back(BareArg(r, ParseText(r, a), "[[follow]] also"));
    for (const int a : f.also)
        if (a == f.object || a == f.direction) r.Fail("[[follow]] also names the light or its direction again");
    f.classes = r.Strings(t, "classes", true);
    f.reachM = r.Number(t, "reach_m").value_or(f.reachM);
    f.withinDeg = r.Number(t, "within_deg").value_or(f.withinDeg);
    if (!(f.reachM > 0) || !(f.withinDeg > 0)) r.Fail("[[follow]] reach_m and within_deg must be above 0");
    return f;
}

void ReadCollisionCall(Reader& r, Collision& collision) {
    const toml::table* c = r.Section("collision");
    if (!c) r.Fail("a profile needs [collision]: the world query that keeps a lean out of walls, or enabled = false");
    uht::profile::ReadCollision(r, *c, collision);
    collision.call = Text(r, *c, "call");
    collision.args = r.Strings(*c, "args");
    collision.onlyWhile = Optional(r, *c, "only_while");
    collision.nearClip = Optional(r, *c, "near_clip");
    if (collision.enabled && collision.call.empty()) r.Fail("[collision] needs call and args, the world query, or enabled = false");
}

using CallKey = std::pair<const char*, std::string*>;

// The keys of an element's member functions, and of a GUI element's.
std::vector<CallKey> ElementCalls(Reticle& ret) {
    return {{"get_position", &ret.getPosition}, {"get_top_left", &ret.getTopLeft}, {"set_position", &ret.setPosition},
            {"parent", &ret.parent},             {"to_local", &ret.toLocal},        {"set_visible", &ret.setVisible},
            {"is_visible", &ret.isVisible}};
}

// What an element names in place of to_local and get_top_left on an engine
// that has neither (profile.h Reticle).
std::vector<CallKey> ScreenCalls(Reticle& ret) { return {{"screen_position", &ret.screenPosition}, {"size", &ret.size}}; }

std::vector<CallKey> GuiCalls(Reticle& ret) {
    return {{"layout", &ret.layout}, {"set_x", &ret.setX}, {"set_y", &ret.setY},
            {"get_x", &ret.getX},    {"get_y", &ret.getY}, {"screen_to_local", &ret.screenToLocal}};
}

// [reticle] names one way to move the crosshair (profile.h Reticle) and
// nothing that belongs to another. `xText` and `yText` are point's x and y.
void CheckReticleWay(Reader& r, Reticle& ret, const std::optional<std::string>& xText, const std::optional<std::string>& yText) {
    const std::vector<CallKey> calls = ElementCalls(ret), guiCalls = GuiCalls(ret), screenCalls = ScreenCalls(ret);
    const bool byScreen = !ret.screenPosition.empty() || !ret.size.empty();
    if (byScreen && ret.element.empty()) r.Fail("[reticle] screen_position and size are for an element, named by element");
    if (!ret.gui) {
        for (const auto& [key, into] : guiCalls)
            if (!into->empty()) r.Fail(std::string("[reticle] ") + key + " is for a GUI element, named by gui");
    }
    if (ret.gui) {
        if (!ret.element.empty() || !ret.hook.empty() || !ret.point.empty() || !ret.lock.empty() || !ret.unlock.empty() ||
            !ret.hooks.empty() || xText || yText)
            r.Fail("[reticle] gui places a GUI element from the [view] hook; element, hooks, hook, point, lock, unlock, x and y "
                   "are for the other ways");
        for (const auto& [key, into] : calls)
            if (!into->empty() && std::string(key) != "parent") r.Fail(std::string("[reticle] ") + key + " is for an element, named by element");
        if (ret.parent.empty()) r.Fail("[reticle] gui needs parent, the element's exported member function");
        for (const auto& [key, into] : guiCalls)
            if (into->empty()) r.Fail(std::string("[reticle] gui needs ") + key + ", an exported member function");
    } else if (ret.element.empty()) {
        if (!ret.hooks.empty()) r.Fail("[reticle] hooks is for an element; points are placed while hook draws");
        for (const auto& [key, into] : calls)
            if (!into->empty()) r.Fail(std::string("[reticle] ") + key + " is for an element, named by element");
        const bool vertices = !ret.lock.empty() || !ret.unlock.empty();
        if (ret.hook.empty() || (vertices ? !ret.point.empty() : ret.point.empty()))
            r.Fail("[reticle] needs hook, the crosshair's draw, and one of point, the call that places each of its points, "
                   "and lock with unlock, the vertex stream it writes them into; or element, the crosshair's UI class");
        if (vertices) {
            if (ret.lock.empty() || ret.unlock.empty()) r.Fail("[reticle] lock and unlock go together: the vertex stream's two calls the hook makes");
            if (xText || yText) r.Fail("[reticle] x and y are point's arguments; locked vertices hold their pixel first");
        } else {
            if (!xText || !yText) r.Fail("[reticle] needs x and y, the arguments of point that hold the pixel");
            ret.x = BareArg(r, ParseText(r, *xText), "[reticle] x");
            ret.y = BareArg(r, ParseText(r, *yText), "[reticle] y");
        }
    } else {
        if (!ret.hook.empty() || !ret.point.empty() || !ret.lock.empty() || !ret.unlock.empty() || xText || yText)
            r.Fail("[reticle] element moves a UI element; hook, point, lock, unlock, x and y are for a crosshair the hook draws");
        if (ret.hooks.empty()) r.Fail("[reticle] element needs hooks, the virtual functions the UI calls on it each frame");
        for (const auto& [key, into] : calls) {
            const bool replaced = std::string(key) == "to_local" || std::string(key) == "get_top_left";
            if (byScreen && replaced && !into->empty())
                r.Fail(std::string("[reticle] ") + key + " and screen_position with size are two ways to measure the element; name one");
            if (into->empty() && !(byScreen && replaced))
                r.Fail(std::string("[reticle] element needs ") + key + ", one of the element's exported member functions");
        }
        if (byScreen)
            for (const auto& [key, into] : screenCalls)
                if (into->empty()) r.Fail(std::string("[reticle] screen_position and size go together; element needs ") + key);
    }
}

std::optional<Reticle> ReadReticle(Reader& r, const View& view) {
    const toml::table* t = r.Section("reticle");
    if (!t) return std::nullopt;
    Reticle ret;
    ret.hook = Text(r, *t, "hook");
    ret.point = Text(r, *t, "point");
    ret.lock = Text(r, *t, "lock");
    ret.unlock = Text(r, *t, "unlock");
    ret.element = Text(r, *t, "element");
    ret.hooks = r.Strings(*t, "hooks");
    for (const auto& [key, into] : ElementCalls(ret)) *into = Text(r, *t, key);
    for (const auto& [key, into] : GuiCalls(ret)) *into = Text(r, *t, key);
    for (const auto& [key, into] : ScreenCalls(ret)) *into = Text(r, *t, key);
    ret.childCount = Text(r, *t, "child_count");
    ret.child = Text(r, *t, "child");
    if (ret.childCount.empty() != ret.child.empty()) r.Fail("[reticle] child_count and child are named together or not at all");
    if (!ret.child.empty() && ret.element.empty()) r.Fail("[reticle] child_count and child are for an element, named by element");
    if (!ret.child.empty() && ret.screenPosition.empty())
        r.Fail("[reticle] child_count and child need screen_position: the elements below are measured on the UI's screen");
    ret.gui = Optional(r, *t, "gui");
    const auto xText = r.String(*t, "x");
    const auto yText = r.String(*t, "y");
    CheckReticleWay(r, ret, xText, yText);
    ret.distance = Optional(r, *t, "distance");
    ret.width = Required(r, *t, "width", "[reticle]");
    ret.height = Required(r, *t, "height", "[reticle]");
    uht::profile::ReadReticle(r, *t, ret.shared);
    if (!view.fov) r.Fail("[reticle] needs [view] fov to project the aim");
    return ret;
}

std::optional<Weapon> ReadWeapon(Reader& r, const View& view) {
    const toml::table* t = r.Section("weapon");
    if (!t) return std::nullopt;
    Weapon w;
    w.hook = Text(r, *t, "hook");
    const bool patched = t->contains("patch");
    w.patch = ReadPatch(r, *t, "[weapon]");
    w.classes = r.Strings(*t, "classes");
    if (w.hook.empty()) {
        if (patched) r.Fail("[weapon] patch says how its hook is reached, so it needs hook");
        if (w.classes.empty()) r.Fail("[weapon] needs classes, the RTTI classes of the camera whose weapon camera it turns");
    } else if (!w.classes.empty()) {
        r.Fail("[weapon] classes picks the [view] hook's camera; with hook the function that poses the weapon is hooked itself");
    }
    w.position = Required(r, *t, "position", "[weapon]");
    w.forward = Required(r, *t, "forward", "[weapon]");
    w.up = Required(r, *t, "up", "[weapon]");
    w.right = Optional(r, *t, "right");
    w.fovScale = Required(r, *t, "fov_scale", "[weapon]");
    if (!view.fov) r.Fail("[weapon] needs [view] fov, which fov_scale is a share of");
    if (w.right.has_value() != view.right.has_value()) r.Fail("[weapon] right needs [view] right, and the other way round");
    return w;
}

}  // namespace

Profile Parse(const std::string& text, const std::string& source) {
    Reader r(text, source);
    Profile p;
    // Only a game whose camera takes an FOV draws GameFov.
    const toml::table* view = r.Section("view");
    uht::profile::ReadShared(r, "exported", kRules, p,
                             view && view->contains("set_fov") ? uht::profile::DrawsGameFov::Yes : uht::profile::DrawsGameFov::No);
    for (const Gate& g : p.gates) {
        if (g.kind == Gate::Kind::ViewNear) r.Fail("the exported backend has no view_near gate (" + g.reason + ")");
        if (g.unreadable == Gate::Unreadable::PassIfMissing)
            r.Fail("[[gate]] " + g.reason +
                   ": unreadable = \"pass_if_missing\" has no meaning here, a path that does not read is one case to the exported "
                   "backend, which cannot tell a missing name from a null link; use block or pass");
    }
    for (const toml::table* t : r.List("symbol")) p.symbols.push_back(ReadSymbol(r, *t, p.symbols));
    for (const toml::table* t : r.List("member")) p.members.push_back(ReadMember(r, *t, p.members));
    ReadView(r, p.view);
    const std::vector<const toml::table*> follows = r.List("follow");
    for (std::size_t i = 0; i < follows.size(); ++i) p.followHooks.push_back(ReadFollow(r, *follows[i], p.follows[i].component));
    ReadCollisionCall(r, p.collision);
    p.reticle = ReadReticle(r, p.view);
    p.weapon = ReadWeapon(r, p.view);
    r.Finish();
    return p;
}

Profile Load(const std::wstring& dir, const std::wstring& exeName, const std::function<uht::profile::ExeFacts()>& exe) {
    std::optional<Profile> found = uht::profile::Find<Profile>(dir, exeName, Parse, exe);
    if (!found)
        throw std::runtime_error("no profile in " + uht::profile::Narrow(dir) + " is for " + uht::profile::Narrow(exeName) +
                                 " with its [game] product and files matching; this backend has no engine defaults");
    return std::move(*found);
}

}  // namespace uht::exported::profile
