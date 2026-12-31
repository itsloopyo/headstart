// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "profile.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <regex>
#include <stdexcept>

#include "weapon_fov.h"

namespace uht::profile {
namespace {

ue::Path Rooted(ue::Path path) {
    bool known = path.anyRoot;
    for (const char* r : kRoots) known = known || path.root == r;
    if (!known) throw std::invalid_argument("path '" + path.text + "' starts from '" + path.root + "', which is not a root");
    return path;
}

bool EndsInOneProperty(const ue::Path& path) {
    return !path.segments.empty() && path.segments.back().step == ue::Path::Segment::Step::Property &&
           path.segments.back().names.size() == 1;
}

// A picture shape written [16, 9], as width over height; 0 without the key.
double ReadAspect(Reader& r, const toml::table& t, const char* section) {
    const toml::node* aspect = r.Node(t, "fov_aspect");
    if (!aspect) return 0;
    const toml::array* a = aspect->as_array();
    const auto width = a && a->size() == 2 ? (*a)[0].value<double>() : std::nullopt;
    const auto height = a && a->size() == 2 ? (*a)[1].value<double>() : std::nullopt;
    if (!width || !height || !(*width >= *height && *height > 0 && *width <= 4 * *height))
        r.Fail(std::string(section) + " fov_aspect must be the picture shape the FOV is horizontal at, as [16, 9]");
    return *width / *height;
}

const PathRules<ue::Path> kRules{
    [](const std::string& text) { return Rooted(ue::ParsePath(text)); },
    [](const std::string& text) { return Rooted(ue::Path{text, text, false, {}}); },
};

}  // namespace

Profile Parse(const std::string& text, const std::string& source) {
    Reader r(text, source);
    Profile p;
    ReadShared(r, "unreal", kRules, p, DrawsGameFov::Yes);
    // [[follow]] light = false: worn on the face, so turned exactly with the
    // view (1.0) whatever the player's LightMultiplier. framed = true: laid out
    // by the game for its own FOV, stretched to the drawn one (follow.h).
    {
        const std::vector<const toml::table*> follows = r.List("follow");
        for (std::size_t i = 0; i < follows.size() && i < p.follows.size(); ++i) {
            p.follows[i].light = r.Bool(*follows[i], "light").value_or(true);
            p.follows[i].framed = r.Bool(*follows[i], "framed").value_or(false);
            p.follows[i].aimsInGlass = r.Bool(*follows[i], "aims_in_glass").value_or(false);
            if (p.follows[i].framed && p.follows[i].light)
                r.Fail("[[follow]] framed is for something worn on the face, which turns with the view: give it light = false too");
        }
    }
    if (const toml::table* t = r.Section("view")) p.viewFovAspect = ReadAspect(r, *t, "[view]");
    if (const toml::table* t = r.Section("gates")) {
        p.cursorUnless = detail::Paths(r, kRules, *t, "cursor_unless");
        p.cursorGate = r.Bool(*t, "cursor").value_or(true);
        p.pausedGate = r.Bool(*t, "paused").value_or(true);
        p.viewTargetGate = r.Bool(*t, "view_target").value_or(true);
    }
    if (const toml::table* t = r.Section("player")) {
        const auto actor = r.String(*t, "actor");
        if (!actor || actor->empty()) r.Fail("[player] actor must be the path to the actor that is the player");
        ue::Path path = detail::ParseWith(r, kRules.path, *actor);
        if (!path.anyRoot && path.root == "pawn")
            r.Fail("[player] actor stands in for the pawn, so it cannot start from pawn: " + *actor);
        p.playerActor = std::move(path);
    }
    if (const toml::table* t = r.Section("reticle")) {
        Reticle ret;
        ReadReticle(r, *t, ret);
        ret.holder = r.String(*t, "holder").value_or(std::string{});
        ret.property = r.String(*t, "property").value_or(std::string{});
        // One class, or a list of them for a game that draws its crosshair in
        // more than one widget.
        ret.widgets = r.Strings(*t, "widget", true);
        ret.names = r.Strings(*t, "name", true);
        ret.within = r.String(*t, "within").value_or(std::string{});
        ret.covers = r.Strings(*t, "covers", true);
        for (const std::string& name : ret.covers)
            if (std::ranges::find(ret.names, name) == ret.names.end()) r.Fail("[reticle] covers must be entries of name: '" + name + "'");
        if (const auto height = r.String(*t, "height")) {
            ret.height = detail::ParseWith(r, kRules.path, *height);
            if (ret.widgets.empty()) r.Fail("[reticle] height goes with widget: " + *height);
            if (ret.height->segments.empty()) r.Fail("[reticle] height must name a number: " + *height);
        }
        if (const auto h = r.String(*t, "hud")) {
            if (h->empty()) r.Fail("[reticle] hud must name the HUD class");
            ret.hud = *h;
        }
        ret.movies = r.Strings(*t, "movie", true);
        ret.im2dTextures = r.Strings(*t, "im2d_textures", true);
        ret.im2dDots = r.Strings(*t, "im2d_dots", true);
        for (const auto& [key, names] : {std::pair{"im2d_textures", &ret.im2dTextures}, std::pair{"im2d_dots", &ret.im2dDots}})
            for (const std::string& name : *names)
                if (name.empty() || name.find_first_of("*/. ") != std::string::npos)
                    r.Fail("[reticle] " + std::string(key) + " must be texture object names, as \"T_hud_siteM16_BC\": '" + name + "'");
        if (!ret.im2dDots.empty() && ret.im2dTextures.empty()) r.Fail("[reticle] im2d_dots goes with im2d_textures");
        ret.script = r.Bool(*t, "script").value_or(false);
        if (const toml::node* lens = r.Node(*t, "lens")) {
            const toml::array* a = lens->as_array();
            const char* shape = "[reticle] lens must be [[x scale, x by u^2, x by v^2], [y scale, y by u^2, y by v^2]]";
            if (!a || a->size() != 2) r.Fail(shape);
            std::array<std::array<double, 3>, 2> l{};
            for (std::size_t axis = 0; axis < 2; ++axis) {
                const toml::array* row = (*a)[axis].as_array();
                if (!row || row->size() != 3) r.Fail(shape);
                for (std::size_t i = 0; i < 3; ++i) {
                    const auto v = (*row)[i].value<double>();
                    if (!v || !std::isfinite(*v)) r.Fail(shape);
                    l[axis][i] = *v;
                }
                // A lens that bends the edge past 1.5 times the centre's scale,
                // or shrinks it below half, is no measurement.
                if (!(l[axis][0] > 0.25 && l[axis][0] < 4) || std::abs(l[axis][1]) > l[axis][0] / 2 ||
                    std::abs(l[axis][2]) > l[axis][0] / 2)
                    r.Fail("[reticle] lens: each axis's scale must be between 0.25 and 4, and each bend at most half of it");
            }
            ret.lens = l;
        }
        ret.fitted = r.Bool(*t, "fitted").value_or(false);
        if (const auto screen = r.String(*t, "screen_position")) {
            const std::size_t dot = screen->find('.');
            if (dot == std::string::npos || dot == 0 || dot + 1 == screen->size() ||
                screen->find('.', dot + 1) != std::string::npos)
                r.Fail("[reticle] screen_position must be \"Class.Property\", the controller class and its Vector2D");
            ret.screenClass = screen->substr(0, dot);
            ret.screenProperty = screen->substr(dot + 1);
        }
        ret.screenOverride = r.String(*t, "override").value_or(std::string{});
        ret.askedBy = r.String(*t, "asked_by").value_or(std::string{});
        if (const auto draw = r.String(*t, "draw")) {
            ret.draw = detail::ParseWith(r, kRules.path, *draw);
            if (ret.draw->segments.empty() || ret.draw->segments.back().step != ue::Path::Segment::Step::Call ||
                !ret.draw->segments.back().out.empty())
                r.Fail("[reticle] draw must end in the event it names, as \"controller.myHUD.PostRender()\"");
        }
        ret.positions = detail::Paths(r, kRules, *t, "positions");
        for (const ue::Path& path : ret.positions)
            if (!EndsInOneProperty(path)) r.Fail("[reticle] position '" + path.text + "' must end in one property name");
        ret.halves = detail::Paths(r, kRules, *t, "halves");
        for (const ue::Path& path : ret.halves)
            if (!EndsInOneProperty(path))
                r.Fail("[reticle] halves '" + path.text + "' must end in one property name, the pair's X");
        if (const toml::node* screen = r.Node(*t, "screen")) {
            const toml::array* a = screen->as_array();
            if (!a || a->size() != 2) r.Fail("[reticle] screen must be [width, height]");
            if ((*a)[0].is_string() || (*a)[1].is_string()) {
                // Two paths, read at each draw: the canvas the positions are in.
                if (!(*a)[0].is_string() || !(*a)[1].is_string())
                    r.Fail("[reticle] screen must be two numbers or two paths, not one of each");
                for (std::size_t i = 0; i < 2; ++i)
                    ret.screenPaths.push_back(detail::ParseWith(r, kRules.path, *(*a)[i].value<std::string>()));
            } else {
                for (std::size_t i = 0; i < 2; ++i) {
                    const auto v = (*a)[i].value<double>();
                    if (!v || !(*v > 0)) r.Fail("[reticle] screen must be two numbers above 0, or two paths");
                    ret.screen[i] = *v;
                }
            }
        }
        const auto propertyPath = [&](const char* key, const char* what) -> std::optional<ue::Path> {
            const auto text = r.String(*t, key);
            if (!text) return std::nullopt;
            ue::Path path = detail::ParseWith(r, kRules.path, *text);
            if (!EndsInOneProperty(path))
                r.Fail(std::string("[reticle] ") + key + " '" + path.text + "' must end in one " + what + " name");
            return path;
        };
        ret.eased = propertyPath("eased", "Vector2D property");
        ret.easedToward = propertyPath("eased_toward", "Vector2D property");
        if (const toml::node* inset = r.Node(*t, "screen_inset")) {
            const toml::array* a = inset->as_array();
            if (!a || a->size() != 2 || !(*a)[0].is_string() || !(*a)[1].is_string())
                r.Fail("[reticle] screen_inset must be two paths, how far the screen's left and top edges lie before 0");
            for (std::size_t i = 0; i < 2; ++i)
                ret.screenInset.push_back(detail::ParseWith(r, kRules.path, *(*a)[i].value<std::string>()));
        }
        ret.object = propertyPath("object", "property");
        ret.gfxMovie = propertyPath("gfx_movie", "property");
        ret.gfxClip = propertyPath("gfx_clip", "property");
        ret.gfxClipIndex = propertyPath("gfx_clip_index", "property");
        if (const toml::node* scale = r.Node(*t, "gfx_scale")) {
            const toml::array* a = scale->as_array();
            if (!a || a->size() != 2 || !(*a)[0].is_string() || !(*a)[1].is_string())
                r.Fail("[reticle] gfx_scale must be two paths, the stage's units per window pixel across and down");
            for (std::size_t i = 0; i < 2; ++i)
                ret.gfxScale.push_back(detail::ParseWith(r, kRules.path, *(*a)[i].value<std::string>()));
        }
        ret.with = r.Strings(*t, "with");
        for (const std::string& clip : ret.with)
            if (clip.empty() ||
                clip.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_") != std::string::npos)
                r.Fail("[reticle] with must be names of clips on the movie's root, as \"hitMarker\"; '" + clip +
                       "' is not one");
        if (const auto markers = r.String(*t, "markers")) {
            // "player" is no root of the world: it is the crosshair's movie
            // player, which only script finds.
            ue::Path m = detail::ParseWith<ue::Path>(r, [](const std::string& s) { return ue::ParsePath(s); }, *markers);
            if (m.root != "player") m = detail::ParseWith(r, kRules.path, *markers);
            else
                for (const ue::Path::Segment& seg : m.segments)
                    if (seg.step != ue::Path::Segment::Step::Property || seg.names.size() != 1)
                        r.Fail("[reticle] markers '" + m.text + "' from \"player\" must be plain properties");
            if (m.anyRoot || m.segments.empty() || m.segments.back().step != ue::Path::Segment::Step::Property ||
                m.segments.back().names.size() != 1 || m.segments.back().index >= 0)
                r.Fail("[reticle] markers '" + m.text + "' must end in the one array property that holds the markers");
            ret.markers = std::move(m);
        }
        if (const toml::node* fields = r.Node(*t, "marker_fields")) {
            const toml::array* a = fields->as_array();
            if (!a || a->size() != 3) r.Fail("[reticle] marker_fields must be three property names: the clip's path, "
                                             "where the game put it on the stage, and what it marks");
            for (std::size_t i = 0; i < 3; ++i) {
                const auto name = (*a)[i].value<std::string>();
                if (!name || name->empty() || name->find_first_of(". ()[]{}<>") != std::string::npos)
                    r.Fail("[reticle] marker_fields must be three property names of each marker object");
                ret.markerFields[i] = *name;
            }
        }
        ret.invoke = r.String(*t, "invoke").value_or(std::string{});
        bool invokeXy = false;
        if (const toml::node* xy = r.Node(*t, "invoke_xy")) {
            const toml::array* a = xy->as_array();
            if (!a || a->size() != 2) r.Fail("[reticle] invoke_xy must be [x, y], the two arguments that place the crosshair");
            for (std::size_t i = 0; i < 2; ++i) {
                const auto v = (*a)[i].value<std::int64_t>();
                if (!v || *v < 0 || *v > 15) r.Fail("[reticle] invoke_xy must be two argument numbers from 0 to 15");
                ret.invokeXy[i] = static_cast<unsigned>(*v);
            }
            if (ret.invokeXy[0] == ret.invokeXy[1]) r.Fail("[reticle] invoke_xy must name two different arguments");
            invokeXy = true;
        }
        if (!ret.invoke.empty() != invokeXy) r.Fail("[reticle] invoke and invoke_xy go together");
        if (const auto native = r.String(*t, "native")) {
            if (native->empty()) r.Fail("[reticle] native must be the string the game's native function names");
            ret.native = *native;
        }
        const auto chain = [&r](const std::string& text, const char* key, const char* example) {
            std::vector<std::string> names;
            std::size_t from = 0;
            for (;;) {
                const std::size_t dot = text.find('.', from);
                const std::string name = text.substr(from, dot == std::string::npos ? std::string::npos : dot - from);
                if (name.empty() || name.find_first_of(" ()[]{}<>*|") != std::string::npos)
                    r.Fail(std::string("[reticle] ") + key + " must be property names joined by dots, as \"" + example +
                           "\", from the object the native function runs on");
                names.push_back(name);
                if (dot == std::string::npos) break;
                from = dot + 1;
            }
            return names;
        };
        if (const auto position = r.String(*t, "native_position"))
            ret.nativePosition = chain(*position, "native_position", "m_Reticule.m_vPosition");
        for (const std::string& marker : r.Strings(*t, "native_markers"))
            ret.nativeMarkers.push_back(chain(marker, "native_markers", "m_SelectionIndicator.m_vPosition"));
        ret.canvas = r.Bool(*t, "canvas").value_or(false);
        if (const auto in = r.String(*t, "drawn_in")) {
            const std::size_t dot = in->find('.');
            if (dot == std::string::npos || dot == 0 || dot + 1 == in->size() || in->find('.', dot + 1) != std::string::npos)
                r.Fail("[reticle] drawn_in must be \"Class.Function\", the script function that draws the crosshair");
            ret.drawnInClass = in->substr(0, dot);
            ret.drawnInFunction = in->substr(dot + 1);
        }
        ret.point = r.String(*t, "point").value_or(std::string{});
        if (ret.point.find_first_of(". ()") != std::string::npos)
            r.Fail("[reticle] point must be one Vector property name of the object drawing the crosshair");
        if (ret.canvas != (!ret.drawnInClass.empty() && !ret.point.empty()) ||
            (!ret.canvas && (!ret.drawnInClass.empty() || !ret.point.empty())))
            r.Fail("[reticle] canvas = true, drawn_in and point go together");
        if (const auto flags = r.Integer(*t, "trace_flags")) {
            if (*flags <= 0 || *flags > 0xFFFFFFFF) r.Fail("[reticle] trace_flags must be a 32-bit mask above 0");
            ret.traceFlags = static_cast<std::uint32_t>(*flags);
        }
        const bool held = !ret.holder.empty() || !ret.property.empty();
        const bool matched = !ret.widgets.empty() || !ret.names.empty() || ret.object;
        const bool screenGiven = ret.screen[0] > 0 || !ret.screenPaths.empty();
        const bool invoked = !ret.invoke.empty();
        const bool natived = !ret.native.empty() || !ret.nativePosition.empty();
        const bool eased = ret.eased || ret.easedToward || !ret.screenInset.empty();
        const bool gfxMode = ret.gfxMovie || ret.gfxClip || ret.gfxClipIndex || !ret.gfxScale.empty();
        const bool screenShape = ret.draw || !ret.positions.empty() || !ret.halves.empty() ||
                                 (screenGiven && !eased && !natived) ||
                                 (ret.traceFlags && !invoked && !ret.canvas && !eased && !gfxMode && !natived);
        const bool asked = !ret.screenClass.empty() || !ret.screenOverride.empty() || !ret.askedBy.empty();
        if ((!ret.with.empty() || ret.markers) && !gfxMode && !ret.script)
            r.Fail("[reticle] with and markers move clips of the crosshair's Scaleform movie, so they go with gfx_movie or "
                   "script = true");
        if (ret.markers.has_value() != !ret.markerFields[0].empty())
            r.Fail("[reticle] markers and marker_fields go together");
        if (ret.markers && ret.markers->root == "player" && !ret.script)
            r.Fail("[reticle] markers from \"player\" read the crosshair's movie player, which only script = true finds; "
                   "with gfx_movie, start them from a root");
        if (ret.markers && ret.markers->root != "player" && ret.script)
            r.Fail("[reticle] markers with script = true start from \"player\", the crosshair's movie player");
        if (gfxMode && (!ret.gfxMovie || !ret.gfxClip || ret.gfxScale.empty()))
            r.Fail("[reticle] gfx_movie, gfx_clip and gfx_scale go together, with gfx_clip_index if the clip is one of "
                   "an array");
        if (held && (ret.holder.empty() || ret.property.empty())) r.Fail("[reticle] holder and property go together");
        if (screenShape && (!ret.draw || (ret.positions.empty() && ret.halves.empty()) || ret.positions.empty() != !screenGiven))
            r.Fail("[reticle] draw goes with positions and screen, or with halves, or both");
        if (eased && (!ret.eased || !ret.easedToward || !screenGiven))
            r.Fail("[reticle] eased goes with eased_toward and screen, and screen_inset if the screen overhangs the "
                   "positions' 0");
        if (natived && (ret.native.empty() || ret.nativePosition.empty() || ret.screen[0] <= 0))
            r.Fail("[reticle] native goes with native_position and screen, two numbers");
        if (!ret.nativeMarkers.empty() && !natived) r.Fail("[reticle] native_markers goes with native");
        if (asked && (ret.screenClass.empty() || ret.askedBy.empty()))
            r.Fail("[reticle] screen_position and asked_by go together, with override if the getter reads one");
        if (ret.canvas && ret.traceFlags) r.Fail("[reticle] canvas traces nothing, so it takes no trace_flags");
        const bool hud = !ret.hud.empty();
        const bool movie = !ret.movies.empty();
        const bool im2d = !ret.im2dTextures.empty();
        const int modes = int(held) + int(matched) + int(screenShape) + int(eased) + int(asked) + int(invoked) +
                          int(natived) + int(ret.canvas) + int(hud) + int(movie) + int(gfxMode) + int(im2d);
        if (modes != 1)
            r.Fail("[reticle] takes exactly one of: holder and property; widget and/or name, or object; draw with positions and "
                   "screen and/or halves, with trace_flags if wanted; eased, eased_toward and screen, with "
                   "screen_inset and trace_flags if wanted; invoke and invoke_xy, with trace_flags if wanted; "
                   "native, native_position and screen, with trace_flags if wanted; "
                   "screen_position and asked_by, with override if wanted; canvas = true; hud; movie; im2d_textures; or "
                   "gfx_movie, gfx_clip and gfx_scale, with gfx_clip_index and trace_flags if wanted");
        if (!matched && !ret.within.empty()) r.Fail("[reticle] within goes with widget or name");
        if (ret.script && ret.widgets.empty() == !ret.object)
            r.Fail("[reticle] script = true goes with widget, the GFxObject classes it moves, or with object, the path to "
                   "the one GFxObject it moves");
        if (ret.object && (!ret.script || !ret.names.empty() || !ret.within.empty()))
            r.Fail("[reticle] object goes with script = true, and with no name or within: it names the one GFxObject itself");
        if (ret.lens && !ret.script) r.Fail("[reticle] lens goes with script = true");
        if (ret.lens && ret.markers)
            r.Fail("[reticle] markers take the stage to be the screen, so they cannot go with a lens");
        if (ret.fitted && !ret.script) r.Fail("[reticle] fitted goes with script = true");
        if (ret.fitted && (ret.lens || ret.markers))
            r.Fail("[reticle] a lens and markers take the stage to be the screen, so neither goes with fitted = true");
        p.reticle = std::move(ret);
    }
    if (const toml::table* t = r.Section("aim_point")) {
        const auto function = r.String(*t, "function"), traced = r.String(*t, "traced");
        if (!function || !function->starts_with("/Script/") || function->find(':') == std::string::npos)
            r.Fail("[aim_point] function must be a function's path, as \"/Script/Module.Class:Function\"");
        if (!traced || traced->empty()) r.Fail("[aim_point] traced must name the bool parameter that has the function trace");
        if (p.reticle || !p.crosshair.starts_with("backend:"))
            r.Fail("[aim_point] is for a game that puts its crosshair on the shot itself, with [game] crosshair = \"backend: ...\" and no [reticle]");
        p.aimPoint = AimPoint{*function, *traced};
    }
    if (const toml::table* t = r.Section("ads")) {
        if (const auto stop = r.Number(*t, "forward_stop_m")) {
            if (!(*stop > 0 && *stop <= 1)) r.Fail("[ads] forward_stop_m must be a distance in metres above 0, at most 1");
            p.adsForwardStopM = *stop;
        }
    }
    if (const toml::table* t = r.Section("collision")) {
        ReadCollision(r, *t, p.collision);
        const std::int64_t channel = r.Integer(*t, "channel").value_or(std::int64_t{p.collision.channel});
        if (channel < 0 || channel > 31) r.Fail("[collision] channel must be 0 to 31");
        p.collision.channel = static_cast<int>(channel);
        p.collision.complex = r.Bool(*t, "complex").value_or(p.collision.complex);
        if (const auto flags = r.Integer(*t, "trace_flags")) {
            if (*flags <= 0 || *flags > 0xFFFFFFFF) r.Fail("[collision] trace_flags must be a 32-bit mask above 0");
            p.collision.traceFlags = static_cast<std::uint32_t>(*flags);
        }
        if (const auto filter = r.Integer(*t, "trace_filter")) {
            if (*filter <= 0 || *filter > 0xFFFFFFFF) r.Fail("[collision] trace_filter must be a 32-bit mask above 0");
            p.collision.traceFilter = static_cast<std::uint32_t>(*filter);
        }
        if (const auto function = r.String(*t, "line_function")) {
            const std::size_t colon = function->find(':');
            if (colon == std::string::npos || colon == 0 || colon + 1 == function->size())
                r.Fail("[collision] line_function must be a function's path, \"/Script/Package.Class:Function\": " + *function);
            Collision::GameLine line;
            line.function = *function;
            const auto on = r.String(*t, "line_on");
            if (!on || on->empty()) r.Fail("[collision] line_function goes with line_on, the path to what it is called on");
            line.on = detail::ParseWith(r, kRules.path, *on);
            const std::vector<std::string> params = r.Strings(*t, "line_params");
            if (params.size() != 4)
                r.Fail("[collision] line_params names the line check's start, end, hit point and hit normal, in that order");
            line.setTrue = r.Strings(*t, "line_true");
            std::vector<std::string> names = params;
            names.insert(names.end(), line.setTrue.begin(), line.setTrue.end());
            for (std::size_t i = 0; i < names.size(); ++i) {
                if (names[i].empty()) r.Fail("[collision] line_params and line_true name parameters; one is empty");
                for (std::size_t j = 0; j < i; ++j)
                    if (names[j] == names[i]) r.Fail("[collision] line_params and line_true name " + names[i] + " twice");
            }
            line.start = params[0], line.end = params[1], line.hit = params[2], line.normal = params[3];
            if (t->contains("channel") || t->contains("complex"))
                r.Fail("[collision] channel and complex are the engine's traces'; line_function is the game's own");
            p.collision.line = std::move(line);
        } else if (t->contains("line_on") || t->contains("line_params") || t->contains("line_true")) {
            r.Fail("[collision] line_on, line_params and line_true go with line_function");
        }
    }
    const toml::table* headSection = r.Section("head");
    if (const toml::table* t = headSection) {
        Head h;
        h.mesh = detail::ParseWith(r, kRules.path, r.String(*t, "mesh").value_or("pawn.Mesh"));
        for (const std::string& piece : r.Strings(*t, "pieces", true)) {
            ue::Path path = detail::ParseWith(r, kRules.path, piece);
            if (path.anyRoot || path.segments.empty())
                r.Fail("[head] pieces must be paths to components, as \"pawn.Hair\"");
            h.pieces.push_back(std::move(path));
        }
        h.bone = r.String(*t, "bone").value_or(h.bone);
        h.neck = r.String(*t, "neck").value_or(h.neck);
        if (const auto from = r.String(*t, "lean_from")) {
            if (from->empty()) r.Fail("[head] lean_from must name a bone");
            h.leanFrom = *from;
        }
        h.neckShare = r.Number(*t, "neck_share").value_or(h.neckShare);
        h.multiplier = r.Number(*t, "multiplier").value_or(h.multiplier);
        h.camera = r.Bool(*t, "camera").value_or(h.camera);
        h.skelControl = r.Bool(*t, "skel_control").value_or(h.skelControl);
        if (const auto online = r.String(*t, "online")) {
            h.online = detail::ParseWith(r, kRules.path, *online);
            if (h.online->segments.empty() || h.online->segments.back().step != ue::Path::Segment::Step::Call ||
                h.online->segments.back().out.empty())
                r.Fail("[head] online must end in the function and the parameter the turn goes in, as Server_Look(NewLook)");
        }
        h.onlineHz = r.Number(*t, "online_hz").value_or(h.onlineHz);
        if (const auto carries = r.String(*t, "view_carries")) {
            h.viewCarries = detail::ParseWith(r, kRules.path, *carries);
            if (h.viewCarries->segments.empty() || h.viewCarries->segments.back().step != ue::Path::Segment::Step::Property)
                r.Fail("[head] view_carries must end in a Rotator property, as pawn.FreeLookCache");
        }
        if (!(h.onlineHz >= 1 && h.onlineHz <= 60)) r.Fail("[head] online_hz must be 1 to 60");
        if (h.bone.empty()) r.Fail("[head] bone must name a bone");
        if (!(h.neckShare >= 0 && h.neckShare <= 1)) r.Fail("[head] neck_share must be 0 to 1");
        if (!(h.multiplier > 0)) r.Fail("[head] multiplier must be above 0");
        if (r.Bool(*t, "enabled").value_or(true)) p.head = std::move(h);
    }
    if (const toml::table* t = r.Section("hud_projection")) {
        const auto named = [&](const char* key, const char* what) {
            const auto text = r.String(*t, key);
            if (!text || text->empty()) r.Fail(std::string("[hud_projection] ") + key + " must name " + what);
            return *text;
        };
        HudProjection h;
        h.camera = detail::ParseWith(r, kRules.path, named("camera", "the path to the camera"));
        h.viewProjection = named("view_projection", "the camera's world-to-clip Matrix property");
        h.projection = named("projection", "the camera's projection Matrix property");
        h.update = named("update", "the camera's script function whose native method builds the matrix");
        p.hudProjection = std::move(h);
    }
    const toml::table* weapon = r.Section("weapon");
    const auto viewFov = weapon ? r.String(*weapon, "view_fov_collection") : std::nullopt;
    if (viewFov) {
        const auto parameter = r.String(*weapon, "view_fov_parameter");
        if (!parameter || parameter->empty())
            r.Fail("[weapon] view_fov_collection needs view_fov_parameter, the collection's scalar that holds the weapon's FOV");
        if (weapon->size() != 2) r.Fail("[weapon] view_fov_collection and view_fov_parameter stand alone");
        p.weaponViewFov = WeaponViewFov{detail::ParseWith(r, kRules.path, *viewFov), *parameter};
    } else if (const toml::table* t = weapon) {
        Weapon w;
        for (const std::string& c : r.Strings(*t, "parts", true)) {
            ue::Path path = detail::ParseWith(r, kRules.path, c);
            if (path.anyRoot || path.segments.empty())
                r.Fail("[weapon] parts must be paths to components, as \"pawn.ArmsMesh\"");
            for (const ue::Path::Segment& seg : path.segments)
                if (seg.step == ue::Path::Segment::Step::Call)
                    r.Fail("[weapon] parts must read components, not call functions: " + c);
            w.parts.push_back(std::move(path));
        }
        if (w.parts.empty()) r.Fail("[weapon] parts must name the weapon's top-level components");
        const auto fov = r.String(*t, "fov");
        const auto parameter = r.String(*t, "fov_parameter");
        if (fov.has_value() == parameter.has_value())
            r.Fail("[weapon] must have exactly one of fov, the path to the weapon's horizontal FOV in degrees, or "
                   "fov_parameter, the scalar parameter of its material that holds it");
        if (fov) w.fov = detail::ParseWith(r, kRules.path, *fov);
        if (parameter && parameter->empty()) r.Fail("[weapon] fov_parameter must name a scalar parameter");
        if (parameter) w.fovParameter = *parameter;
        if (const auto collection = r.String(*t, "fov_collection")) {
            if (!parameter) r.Fail("[weapon] fov_collection is the collection fov_parameter is a scalar of");
            if (collection->empty() || collection->front() != '/' || collection->find('.') == std::string::npos)
                r.Fail("[weapon] fov_collection must be the collection's asset path, as \"/Game/Materials/MPC_Name.MPC_Name\"");
            w.fovCollection = *collection;
        }
        const auto narrows = r.Bool(*t, "narrows_with_zoom");
        if (!narrows) r.Fail("[weapon] narrows_with_zoom must say whether the weapon's FOV narrows with the view's");
        w.narrowsWithZoom = *narrows;
        if (const auto scale = r.String(*t, "fov_scale")) {
            if (!fov) r.Fail("[weapon] fov_scale multiplies the FOV fov names");
            w.fovScale = detail::ParseWith(r, kRules.path, *scale);
        }
        w.fovAspect = ReadAspect(r, *t, "[weapon]");
        if (w.fovAspect > 0 && (!fov || w.narrowsWithZoom))
            r.Fail("[weapon] fov_aspect goes with a fov path read as the game draws with it: narrows_with_zoom = false");
        if (const auto bone = r.String(*t, "view_bone")) {
            if (bone->empty()) r.Fail("[weapon] view_bone must name a bone");
            w.viewBone = *bone;
        }
        if (const auto bone = r.String(*t, "turn_bone")) {
            if (bone->empty()) r.Fail("[weapon] turn_bone must name a bone");
            w.turnBone = *bone;
        }
        p.weapon = std::move(w);
    }
    if (const toml::table* t = r.Section("first_person")) {
        FirstPerson f;
        f.body = detail::ParseWith(r, kRules.path, r.String(*t, "body").value_or("pawn.Mesh"));
        f.bone = r.String(*t, "bone").value_or(f.bone);
        if (f.bone.empty()) r.Fail("[first_person] bone must name a bone");
        if (r.Node(*t, "eye_offset_m")) f.eyeOffsetM = uht::profile::ReadEyeOffsetM(r, *t);
        f.fov = r.Number(*t, "fov").value_or(f.fov);
        if (!(f.fov >= 0 && f.fov < 180)) r.Fail("[first_person] fov must be above 0 and below 180, or left out to keep the game's");
        f.nearClipM = r.Number(*t, "near_clip_m").value_or(f.nearClipM);
        if (!(f.nearClipM > 0)) r.Fail("[first_person] near_clip_m must be above 0");
        f.startOn = r.Bool(*t, "start_on").value_or(f.startOn);
        f.aimByCameraView = r.Bool(*t, "aim_by_camera_view").value_or(f.aimByCameraView);
        if (const auto facing = r.String(*t, "facing")) {
            if (*facing == "control") f.facing = FirstPerson::Facing::Control;
            else if (*facing == "camera") f.facing = FirstPerson::Facing::Camera;
            else r.Fail("[first_person] facing must be \"control\" or \"camera\": " + *facing);
        }
        if (const auto yaw = r.Number(*t, "turn_body_yaw")) {
            if (!(*yaw >= -180 && *yaw <= 180)) r.Fail("[first_person] turn_body_yaw must be from -180 to 180 degrees");
            f.turnBodyYaw = *yaw;
        }
        f.turnBodyExcept = r.Strings(*t, "turn_body_except", true);
        for (const std::string& bone : f.turnBodyExcept)
            if (bone.empty()) r.Fail("[first_person] turn_body_except must name bones");
        if (!f.turnBodyExcept.empty() && !f.turnBodyYaw)
            r.Fail("[first_person] turn_body_except needs turn_body_yaw");
        if (const auto follow = r.String(*t, "follow_camera")) {
            if (*follow == "trailing") f.followCamera = FirstPerson::FollowCamera::Trailing;
            else if (*follow == "turning") f.followCamera = FirstPerson::FollowCamera::Turning;
            else r.Fail("[first_person] follow_camera must be \"trailing\" or \"turning\": " + *follow);
        }
        for (const std::string& c : r.Strings(*t, "hide_components", true)) {
            ue::Path path = detail::ParseWith(r, kRules.path, c);
            if (path.anyRoot || path.segments.empty())
                r.Fail("[first_person] hide_components must be paths to components, as \"pawn.Mesh\"");
            for (const ue::Path::Segment& seg : path.segments)
                if (seg.step == ue::Path::Segment::Step::Call)
                    r.Fail("[first_person] hide_components must read components, not call functions: " + c);
            f.hideComponents.push_back(std::move(path));
        }
        if (const auto spare = r.String(*t, "spare_bone")) {
            if (spare->empty()) r.Fail("[first_person] spare_bone must name a bone");
            if (!f.hideComponents.empty()) r.Fail("[first_person] spare_bone is for a body with no hide_components");
            f.spareBone = *spare;
        }
        f.keepOffWalls = r.Bool(*t, "keep_off_walls").value_or(false);
        f.faceViewBefore = r.String(*t, "face_view_before").value_or("");
        for (const std::string& w : r.Strings(*t, "face_view", true)) {
            // "pawn.A.B = aim_x": a path, then a number or aim_x / aim_y.
            const std::size_t eq = w.find(" = ");
            if (eq == std::string::npos)
                r.Fail("[first_person] face_view entries are \"<path> = <number, aim_x or aim_y>\": " + w);
            FirstPerson::FaceViewWrite one;
            one.path = detail::ParseWith(r, kRules.path, w.substr(0, eq));
            if (one.path.anyRoot || one.path.root != "pawn" || one.path.segments.empty())
                r.Fail("[first_person] face_view paths start at pawn: " + w);
            for (const ue::Path::Segment& seg : one.path.segments)
                if (seg.step != ue::Path::Segment::Step::Property || seg.names.size() != 1)
                    r.Fail("[first_person] face_view paths name properties, one at each step: " + w);
            const std::string value = w.substr(eq + 3);
            if (value == "aim_x") {
                one.value = FirstPerson::FaceViewWrite::Value::AimX;
            } else if (value == "aim_y") {
                one.value = FirstPerson::FaceViewWrite::Value::AimY;
            } else {
                char* end = nullptr;
                one.number = std::strtod(value.c_str(), &end);
                if (value.empty() || end != value.c_str() + value.size() || !std::isfinite(one.number))
                    r.Fail("[first_person] face_view values are a number, aim_x or aim_y: " + w);
            }
            f.faceView.push_back(std::move(one));
        }
        if (f.faceView.empty() != f.faceViewBefore.empty())
            r.Fail("[first_person] face_view and face_view_before go together");
        for (const std::string& u : r.Strings(*t, "face_view_unless", true))
            f.faceViewUnless.push_back(detail::ParseWith(r, kRules.path, u));
        if (!f.faceViewUnless.empty() && f.faceView.empty()) r.Fail("[first_person] face_view_unless needs face_view");
        for (const std::string& w : r.Strings(*t, "hold", true)) {
            // "pawn.A.B = 1": a path, then a number (0 or 1 for a bool).
            const std::size_t eq = w.find(" = ");
            if (eq == std::string::npos) r.Fail("[first_person] hold entries are \"<path> = <number>\": " + w);
            FirstPerson::HoldWrite one;
            one.path = detail::ParseWith(r, kRules.path, w.substr(0, eq));
            if (one.path.anyRoot || one.path.root != "pawn" || one.path.segments.empty())
                r.Fail("[first_person] hold paths start at pawn: " + w);
            for (const ue::Path::Segment& seg : one.path.segments)
                if (seg.step != ue::Path::Segment::Step::Property || seg.names.size() != 1 || seg.index >= 0 ||
                    !seg.type.empty() || seg.names[0].find('*') != std::string::npos)
                    r.Fail("[first_person] hold paths name properties, one at each step: " + w);
            const std::string value = w.substr(eq + 3);
            char* end = nullptr;
            one.value = std::strtod(value.c_str(), &end);
            if (value.empty() || end != value.c_str() + value.size() || !std::isfinite(one.value))
                r.Fail("[first_person] hold values are a number, 0 or 1 for a bool: " + w);
            f.hold.push_back(std::move(one));
        }
        for (const std::string& w : r.Strings(*t, "third_person_while", true)) {
            ue::Path path = detail::ParseWith(r, kRules.path, w);
            // An object of the class that merely exists says nothing about the character.
            if (path.segments.empty())
                r.Fail("[first_person] third_person_while paths name what is read, as \"pawn.bSqueezing\" or \"<Class>.Hero\": " + w);
            f.thirdPersonWhile.push_back(std::move(path));
        }
        f.thirdPersonUntil = r.Strings(*t, "third_person_until", true);
        if (!f.thirdPersonUntil.empty() && f.thirdPersonWhile.empty())
            r.Fail("[first_person] third_person_until needs third_person_while");
        for (const std::string& reason : f.thirdPersonUntil)
            if (std::none_of(p.gates.begin(), p.gates.end(), [&](const Gate& g) { return g.reason == reason && !g.cutscene; }))
                r.Fail("[first_person] third_person_until names the reason of a [[gate]] that is not a cutscene's, and none has: " + reason);
        p.firstPerson = std::move(f);
        // First person draws at its own FOV, not the one the game laid the framed thing out for.
        for (const auto& follow : p.follows)
            if (follow.framed) r.Fail("[[follow]] framed and [first_person] cannot be used together");
    }
    if (p.firstPerson && p.firstPerson->keepOffWalls && !p.collision.enabled)
        r.Fail("[first_person] keep_off_walls sweeps with [collision]'s sphere, which the profile turns off");
    if (p.head && !p.head->leanFrom.empty() && !p.firstPerson)
        r.Fail("[head] lean_from leans the body with the first-person view, so it goes with [first_person]");
    // Read here rather than with the shared hotkeys: only a backend that has
    // first person takes the key.
    if (const toml::table* t = r.Section("hotkeys")) {
        if (const auto key = r.String(*t, "first_person")) {
            if (!p.firstPerson) r.Fail("[hotkeys] first_person needs a [first_person] section");
            p.firstPerson->key = *key;
        }
    }
    // Paths to an object, read each frame: properties only, no calls.
    const auto objectPath = [&](const char* section, const char* key, const toml::table& t) {
        const auto text = r.String(t, key);
        if (!text || text->empty()) r.Fail(std::string("[[") + section + "]] " + key + " must be a path");
        ue::Path path = detail::ParseWith(r, kRules.path, *text);
        if (path.segments.empty()) r.Fail(std::string("[[") + section + "]] " + key + " must name a property, not only a root: " + *text);
        for (const ue::Path::Segment& seg : path.segments)
            if (seg.step != ue::Path::Segment::Step::Property)
                r.Fail(std::string("[[") + section + "]] " + key + " must read properties, not call functions or find by class: " + *text);
        return path;
    };
    for (const toml::table* t : r.List("eye_parameter")) {
        EyeParameter e;
        e.material = objectPath("eye_parameter", "material", *t);
        e.parameter = r.String(*t, "parameter").value_or(std::string{});
        bool plain = !e.parameter.empty();
        for (const char c : e.parameter) plain = plain && c > ' ' && c < 0x7f && c != '.' && c != '(' && c != ')';
        if (!plain) r.Fail("[[eye_parameter]] parameter must be the material's vector parameter name, in plain ASCII");
        p.eyeParameters.push_back(std::move(e));
    }
    for (const toml::table* t : r.List("eye_anchor")) {
        EyeAnchor e{objectPath("eye_anchor", "component", *t), std::nullopt};
        if (r.Node(*t, "present_while")) e.presentWhile = objectPath("eye_anchor", "present_while", *t);
        p.eyeAnchors.push_back(std::move(e));
    }
    for (const toml::table* t : r.List("hide_while_turned")) {
        const auto mesh = r.String(*t, "mesh");
        if (!mesh || mesh->empty()) r.Fail("[[hide_while_turned]] mesh must be the path to a skeletal mesh component");
        HideWhileTurned h;
        h.mesh = detail::ParseWith(r, kRules.path, *mesh);
        for (const ue::Path::Segment& seg : h.mesh.segments)
            if (seg.step == ue::Path::Segment::Step::Call)
                r.Fail("[[hide_while_turned]] mesh must read a component, not call a function: " + *mesh);
        h.bones = r.Strings(*t, "bones", true);
        h.attached = r.Strings(*t, "attached", true);
        if (h.bones.empty() && h.attached.empty()) r.Fail("[[hide_while_turned]] must name bones, attached, or both");
        for (const std::string& b : h.bones)
            if (b.empty()) r.Fail("[[hide_while_turned]] bones must not hold an empty name");
        for (const std::string& a : h.attached)
            if (a.empty()) r.Fail("[[hide_while_turned]] attached must not hold an empty pattern");
        const auto beyond = r.Number(*t, "beyond_deg");
        if (!beyond) r.Fail("[[hide_while_turned]] needs beyond_deg, the head turn past which the parts hide");
        h.beyondDeg = *beyond;
        // The parts come back 2 degrees under it (hide_while_turned::kShowMarginDeg).
        if (!(h.beyondDeg >= 2 && h.beyondDeg < 90)) r.Fail("[[hide_while_turned]] beyond_deg must be at least 2 and under 90");
        p.hideWhileTurned.push_back(std::move(h));
    }
    for (const toml::table* t : r.List("module")) {
        const std::string name = r.String(*t, "name").value_or(std::string{});
        bool known = false;
        for (const char* m : kModules) known = known || name == m;
        if (!known) r.Fail("[[module]] name '" + name + "' is not a module of the Unreal backend");
        p.modules.push_back(name);
    }
    // The steering turns and aims the first-person view, and is nothing without it.
    int steerings = 0;
    bool turnsBody = false;
    for (const std::string& name : p.modules) {
        if (name == kSpeedBlur) continue;
        if (!p.firstPerson) r.Fail("[[module]] " + name + " steers by the [first_person] view, and the profile has none");
        if (++steerings > 1) r.Fail("[[module]] " + name + ": one steering module a profile, the view has one way to turn");
        const bool camera = p.firstPerson->facing == FirstPerson::Facing::Camera;
        // The GTA Trilogy's holds the game's own camera on the view, and faces as it does wherever it does not.
        if (name == "unreal.gta_trilogy.steering") {
            turnsBody = true;
            if (!camera) r.Fail("[[module]] " + name + " holds the game's camera on the view, so it goes with facing = \"camera\"");
            if (!p.firstPerson->followCamera)
                r.Fail("[[module]] " + name + " needs [first_person] follow_camera, the way the game's camera follows the character");
        } else if (camera) {
            r.Fail("[[module]] " + name + " turns the [first_person] view itself, so facing = \"camera\" cannot go with it");
        }
    }
    if (p.firstPerson && p.firstPerson->turnBodyYaw && steerings && !turnsBody)
        r.Fail("[first_person] turn_body_yaw cannot go with [[module]] " + p.modules.front() +
               ", which turns the body its own way");
    if (p.firstPerson && !p.firstPerson->turnBodyExcept.empty() && !p.modules.empty())
        r.Fail("[first_person] turn_body_except cannot go with a [[module]]: only the body turn made on the bones reads it");
    if (p.firstPerson && p.firstPerson->followCamera && !turnsBody)
        r.Fail("[first_person] follow_camera goes with [[module]] unreal.gta_trilogy.steering, which holds that camera");
    // The body turn runs after the lean and would turn the lean with the body,
    // away from where the eye is told it went.
    if (p.head && !p.head->leanFrom.empty() && p.firstPerson && p.firstPerson->turnBodyYaw && p.modules.empty())
        r.Fail("[head] lean_from cannot go with [first_person] turn_body_yaw, which turns the leaned body after the lean");
    if (const toml::table* t = r.Section("stereo")) {
        p.stereo.screenM = r.Number(*t, "screen_m").value_or(p.stereo.screenM);
        if (!(p.stereo.screenM > 0) || !std::isfinite(p.stereo.screenM)) r.Fail("[stereo] screen_m must be a distance in metres above 0");
        p.stereo.off = r.String(*t, "off").value_or(std::string{});
        if (t->contains("off") && p.stereo.off.find_first_not_of(" \t") == std::string::npos) r.Fail("[stereo] off must say why 3D is not drawn in this game");
        p.stereo.flatWhile = detail::Paths(r, kRules, *t, "flat_while");
        p.stereo.flatUntilPlay = r.Strings(*t, "flat_until_play");
        if (t->contains("flat_until_play") && p.stereo.flatUntilPlay.empty()) r.Fail("[stereo] flat_until_play must name the class of the main menu's controller");
        p.stereo.eyeByEye = r.Bool(*t, "eye_by_eye").value_or(false);
        p.stereo.engineLens = r.Bool(*t, "engine_lens").value_or(false);
        p.stereo.clientViewport = r.Bool(*t, "client_viewport").value_or(false);
        p.stereo.without = detail::Paths(r, kRules, *t, "without");
        p.stereo.engineLimits = r.Strings(*t, "engine_limits", false);
        for (const std::string& limit : p.stereo.engineLimits)
            if (!std::regex_match(limit, std::regex(R"([A-Za-z][\w.]* \d+(\.\d+)?)")))
                r.Fail("[stereo] engine_limits: '" + limit + "' is not the name of an engine setting, a space and a number");
    }
    if (const toml::table* t = r.Section("vr")) {
        p.vr.scale = r.Number(*t, "scale").value_or(p.vr.scale);
        if (!(p.vr.scale > 0) || !std::isfinite(p.vr.scale)) r.Fail("[vr] scale must be a number above 0");
        p.vr.off = r.String(*t, "off").value_or(std::string{});
        if (t->contains("off") && p.vr.off.find_first_not_of(" \t") == std::string::npos) r.Fail("[vr] off must say why nobody can stand inside this game");
        p.vr.marksBeforeDraw = r.Bool(*t, "marks_before_draw").value_or(false);
        p.vr.marksLate = r.Strings(*t, "marks_late", false);
        p.vr.marksBy = r.Strings(*t, "marks_by", false);
        for (const std::string& path : p.vr.marksBy)
            if (!std::regex_match(path, std::regex(R"(/Script/\w+\.\w+)"))) r.Fail("[vr] marks_by: '" + path + "' is not the path of a native class, /Script/Module.Class");
        p.vr.cullsBeforeDraw = r.Bool(*t, "culls_before_draw").value_or(false);
        p.vr.aimRingDeg = r.Number(*t, "aim_ring_deg").value_or(0);
        if (t->contains("aim_ring_deg") && !(p.vr.aimRingDeg >= 1 && p.vr.aimRingDeg <= 20)) r.Fail("[vr] aim_ring_deg must be from 1 to 20");
        p.vr.aimMark = r.Bool(*t, "aim_mark").value_or(false);
        if (p.vr.aimMark && (p.reticle || p.crosshair.rfind("backend:", 0) == 0)) r.Fail("[vr] aim_mark is for a game with no crosshair: the mark already takes this one's place");
        p.vr.hands = detail::Paths(r, kRules, *t, "hands");
        p.vr.handsScale = r.Number(*t, "hands_scale").value_or(1);
        if (p.vr.hands.empty() != !t->contains("hands_scale")) r.Fail("[vr] hands and hands_scale go together");
        if (!(p.vr.handsScale >= 0.1 && p.vr.handsScale <= 10)) r.Fail("[vr] hands_scale must be from 0.1 to 10");
        for (const ue::Path& hand : p.vr.hands) {
            bool moved = p.weapon && std::ranges::count(p.weapon->parts, hand.text, &ue::Path::text);
            moved = moved || std::ranges::count(p.eyeAnchors, hand.text, [](const EyeAnchor& e) { return e.component.text; });
            moved = moved || std::ranges::count(p.follows, hand.text, [](const Follow& f) { return f.component.text; });
            if (moved) r.Fail("[vr] hands: " + hand.text + " is moved by [[follow]], [[eye_anchor]] or [weapon] already");
        }
        ReadGlass(r, kRules, *t, p.vr);
        if (const auto scope = r.String(*t, "own_scope")) {
            if (scope->empty() || scope->find_first_of("*/. ") != std::string::npos) r.Fail("[vr] own_scope must be the name of a post process material: '" + *scope + "'");
            p.vr.ownScope = *scope;
        }
        p.vr.flatWhile = detail::Paths(r, kRules, *t, "flat_while");
        if (t->contains("flat_while") && p.vr.flatWhile.empty()) r.Fail("[vr] flat_while must list a path");
        if (!p.vr.flatWhile.empty() && !(p.vr.off.empty() && p.stereo.off.empty())) r.Fail("[vr] flat_while cannot go with off, in [vr] or [stereo], which keeps the player out of the game all the time");
        if (!p.vr.glass.empty() && p.stereo.eyeByEye) r.Fail("[vr] glass cannot be drawn with [stereo] eye_by_eye");
        if (t->contains("crosshair")) {
            p.vr.crosshair = r.Strings(*t, "crosshair", true);
            if (!p.reticle && p.crosshair.rfind("backend:", 0) != 0) r.Fail("[vr] crosshair needs a [reticle], or a [game] crosshair that is the backend's: nothing would show the aim");
            for (const std::string& name : *p.vr.crosshair)
                if (p.reticle && !std::ranges::count(p.reticle->widgets, name) && !std::ranges::count(p.reticle->names, name))
                    r.Fail("[vr] crosshair must be of what [reticle] widget and name list: '" + name + "'");
        }
    }
    if (const toml::table* t = r.Section("held")) {
        const auto path = [&](const char* key) {
            const auto text = r.String(*t, key);
            if (!text || text->empty()) r.Fail(std::string("[held] ") + key + " must be the path to an object");
            return detail::ParseWith(r, kRules.path, *text);
        };
        Held h{path("object"), r.Strings(*t, "meshes", false), t->contains("while") ? std::optional(path("while")) : std::nullopt, path("body"), r.Strings(*t, "arms", false), r.Number(*t, "share").value_or(0)};
        for (const auto* names : {&h.meshes, &h.arms})
            if (names->empty() || std::ranges::count(*names, std::string{})) r.Fail("[held] meshes and arms must each list a name");
        if (!(h.share > 0 && h.share <= 1)) r.Fail("[held] share must be above 0 and at most 1");
        p.held = std::move(h);
    }
    if (const toml::table* t = r.Section("absent")) {
        for (const auto& [key, node] : *t) {
            const std::string name(key.str());
            bool known = false;
            for (const char* f : kAbsent) known = known || name == f;
            if (!known) r.Fail("[absent] " + name + " is not a feature [absent] can name");
            const std::string why = r.String(*t, name.c_str()).value_or(std::string{});
            if (why.empty()) r.Fail("[absent] " + name + " must say what the game does not have");
            const bool has = (name == "crosshair" && p.reticle) || (name == "ads" && p.ads) ||
                             (name == "light-follow" && std::any_of(p.follows.begin(), p.follows.end(), [](const Follow& f) { return f.light; })) || (name == "head" && headSection) ||
                             (name == "first-person" && p.firstPerson);
            if (has) r.Fail("[absent] " + name + " says the game has none, and the profile sets it up");
            p.absent[name] = why;
        }
    }
    for (const Follow& f : p.follows)
        if (f.aimsInGlass && p.vr.glass.empty()) r.Fail("[[follow]] aims_in_glass goes with [vr] glass");
    r.Finish();
    return p;
}

Profile Load(const std::wstring& dir, const std::wstring& exeName) {
    if (std::optional<Profile> p = Find<Profile>(dir, exeName, Parse)) return std::move(*p);
    Profile p;
    p.source = EngineDefaultsSource(dir, exeName);
    return p;
}

void RefuseUe3Only(const Profile& p) {
    if (std::ranges::find(p.modules, kSpeedBlur) != p.modules.end())
        throw std::runtime_error("profile " + p.source + ": [[module]] " + kSpeedBlur + " is code for a UE3 game");
    if (p.collision.traceFlags || p.collision.traceFilter)
        throw std::runtime_error("profile " + p.source +
                                 ": [collision] trace_flags and trace_filter are UE3's; UE4 and UE5 take channel");
    if (p.reticle && p.reticle->draw)
        throw std::runtime_error("profile " + p.source +
                                 ": [reticle] draw, positions and screen are UE3's; UE4 and UE5 name the widget");
    if (p.reticle && !p.reticle->invoke.empty())
        throw std::runtime_error("profile " + p.source + ": [reticle] invoke is UE3's; UE4 and UE5 name the widget");
    if (p.reticle && !p.reticle->native.empty())
        throw std::runtime_error("profile " + p.source + ": [reticle] native is UE3's; UE4 and UE5 name the widget");
    if (p.reticle && p.reticle->eased)
        throw std::runtime_error("profile " + p.source +
                                 ": [reticle] eased, eased_toward and screen are UE3's; UE4 and UE5 name the widget");
    if (p.reticle && p.reticle->canvas)
        throw std::runtime_error("profile " + p.source + ": [reticle] canvas is UE3's; UE4 and UE5 name the widget");
    if (p.reticle && p.reticle->gfxMovie)
        throw std::runtime_error("profile " + p.source +
                                 ": [reticle] gfx_movie, gfx_clip and gfx_scale are UE3's; UE4 and UE5 name the widget");
    if (p.reticle && p.reticle->script)
        throw std::runtime_error("profile " + p.source + ": [reticle] script is UE3's; UE4 and UE5 name the widget");
    if (p.head && p.head->skelControl)
        throw std::runtime_error("profile " + p.source +
                                 ": [head] skel_control is UE3's; UE4 and UE5 turn the head bone themselves");
    if (p.hudProjection)
        throw std::runtime_error("profile " + p.source + ": [hud_projection] is UE3's");
    if (std::ranges::any_of(p.follows, &Follow::aimsInGlass))
        throw std::runtime_error("profile " + p.source + ": [[follow]] aims_in_glass is UE3's");
    if (p.viewFovAspect > 0)
        throw std::runtime_error("profile " + p.source + ": [view] fov_aspect is UE3's");
    if (p.firstPerson && !p.firstPerson->faceView.empty())
        throw std::runtime_error("profile " + p.source + ": [first_person] face_view is UE3's");
    const auto check = [&](const ue::Path& path) {
        if (!path.anyRoot && path.root == "world_info")
            throw std::runtime_error("profile " + p.source + ": path '" + path.text +
                                     "' starts from world_info, which only Unreal Engine 3 has");
    };
    for (const Gate& gate : p.gates) {
        check(gate.path);
        for (const ue::Path& path : gate.unless) check(path);
        for (const ue::Path& path : gate.unlessAny) check(path);
    }
    for (const ue::Path& path : p.cursorUnless) check(path);
    for (const ue::Path& path : p.stereo.flatWhile) check(path);
    for (const ue::Path& path : p.stereo.without) check(path);
    for (const ue::Path& path : p.vr.glass) check(path);
    for (const ue::Path& path : p.vr.flatWhile) check(path);
    if (p.playerActor) check(*p.playerActor);
    if (p.collision.line) check(p.collision.line->on);
    if (p.reticle && p.reticle->height) check(*p.reticle->height);
    for (const Follow& f : p.follows) check(f.component);
    if (p.ads)
        for (const ue::Path& path : p.ads->aiming) check(path);
    if (p.zoom.base) check(*p.zoom.base);
    for (const ue::Path& path : p.vr.hands) check(path);
    if (p.held) check(p.held->object), check(p.held->body);
    if (p.held && p.held->action) check(*p.held->action);
    if (p.head) check(p.head->mesh);
    if (p.head)
        for (const ue::Path& path : p.head->pieces) check(path);
    if (p.head && p.head->online) check(*p.head->online);
    if (p.firstPerson) {
        check(p.firstPerson->body);
        for (const ue::Path& path : p.firstPerson->hideComponents) check(path);
        for (const ue::Path& path : p.firstPerson->thirdPersonWhile) check(path);
    }
    if (p.weaponViewFov) check(p.weaponViewFov->collection);
    if (p.weapon) {
        weapon::CheckUe4(*p.weapon, p.source);
        check(p.weapon->parts.front());
        if (p.weapon->fov) check(*p.weapon->fov);
    }
}

}  // namespace uht::profile
