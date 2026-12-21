// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "game.h"

#include <algorithm>
#include <cctype>

#include "discovery.h"

namespace uht::exported {
namespace {

using note::Where;

bool SameName(const std::string& a, const std::string& b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
           });
}

BoundPath BindAt(const Path& p, const Binder& b, const char* what) {
    BoundPath out(p, b);
    if (out.Result() != Kind::Pointer)
        throw std::runtime_error(std::string(what) + " '" + p.text + "' must end at an address or a pointer: three floats there");
    return out;
}

BoundPath BindNumber(const Path& p, const Binder& b, const char* what) {
    BoundPath out(p, b);
    if (out.EndsAtAddress() || !(IsWord(out.Result()) || IsFloat(out.Result())))
        throw std::runtime_error(std::string(what) + " '" + p.text + "' must end in a number; read it with :u32, :f32 and so on");
    return out;
}

BoundPath BindPointer(const Path& p, const Binder& b, const char* what) {
    BoundPath out(p, b);
    if (out.Result() != Kind::Pointer || out.EndsAtAddress())
        throw std::runtime_error(std::string(what) + " '" + p.text + "' must end in a pointer to an object");
    return out;
}

void Describe(Bound& out, const std::string& what, const BoundPath& p) {
    out.notes.push_back(what + " " + p.Of().text);
    for (const std::string& line : p.Describe()) out.notes.push_back("  " + line);
}

// Whether `s` is a member function taking `params` after `this` and returning `returns`.
bool MemberShaped(const Symbol& s, Kind returns, const std::vector<Kind>& params) {
    bool ok = s.sig.member && s.sig.type.kind == returns && s.sig.params.size() == params.size();
    for (std::size_t i = 0; ok && i < params.size(); ++i) ok = s.sig.params[i].kind == params[i];
    return ok;
}

// What `find` gives for the two functions in every module of the game, in order.
std::vector<std::uintptr_t> Reads(const Game& game, const cameraunlock::memory::Memory& mem, const std::string& what, decltype(&code::EasingReads) find,
                                  std::uintptr_t first, std::uintptr_t second) {
    return Analyse(what, [&] {
        std::vector<std::uintptr_t> out;
        for (const std::unique_ptr<code::ModuleCode>& code : game.Code())
            for (const std::uintptr_t at : find(mem, code->Map(), *code, first, second)) out.push_back(at);
        std::sort(out.begin(), out.end());
        return out;
    });
}

// Callers: the direct calls to `fn` from functions that also call each of
// `calling`. Pointers: every pointer to `fn` in its module's constant data,
// never a word that only equals its address where the module loaded.
hooks::Route BindRoute(profile::Patch kind, const Symbol& fn, const std::vector<Symbol>& calling, const Game& game, const cameraunlock::memory::Memory& mem,
                       const std::string& where, Bound& out) {
    hooks::Route route;
    route.kind = kind;
    const code::ModuleCode& code = game.CodeOf(fn.address);
    if (kind == profile::Patch::Callers) {
        for (const code::CallSite& site : code::CallSites(mem, code.Map(), code, fn.address)) {
            bool keep = site.function != 0;
            for (const Symbol& c : calling) keep = keep && code::Calls(mem, code, site.function, c.address);
            if (!keep) continue;
            route.sites.push_back(site);
            out.notes.push_back(std::string("  ") + (site.jump ? "jump" : "call") + " at " + Where(game, site.at) + " in " +
                                Where(game, site.function));
        }
        if (route.sites.empty()) throw std::runtime_error(where + " no direct call to " + fn.undecorated + " is left to redirect");
    } else if (kind == profile::Patch::Pointers) {
        const std::uintptr_t base = code.Map().base;
        const std::uintptr_t target = fn.address - base + code::HeaderBase(mem, base);
        for (const cameraunlock::memory::Range& r : code.Map().readonly)
            for (std::uintptr_t at = (r.begin + kPointerSize - 1) & ~std::uintptr_t{kPointerSize - 1}; at + kPointerSize <= r.end;
                 at += kPointerSize)
                if (mem.Ptr(at) == target && code::PointerWords(mem, code.Map()).At(at)) {
                    route.pointers.push_back(at);
                    out.notes.push_back("  pointer at " + Where(game, at));
                }
        if (route.pointers.empty())
            throw std::runtime_error(where + " no pointer to " + fn.undecorated + " is in the constant data of its module");
    }
    return route;
}

BoundView BindView(const profile::Profile& p, Discovery& d, const Game& game, const cameraunlock::memory::Memory& mem, Bound& out) {
    const profile::View& v = p.view;
    BoundView bv;
    bv.hook = d.Function(v.hook);
    bv.params = CallParams(bv.hook);
    out.notes.push_back("view hook " + v.hook + " = " + bv.hook.undecorated + ", " + Where(game, bv.hook.address));
    std::vector<Symbol> calling;
    for (const std::string& name : v.callersCalling) calling.push_back(d.Function(name));
    bv.route = BindRoute(v.patch, bv.hook, calling, game, mem, "[view]", out);
    const Binder b = d.MakeBinder(bv.params);
    bv.position = BindAt(v.position, b, "[view] position");
    bv.forward = BindAt(v.forward, b, v.backward ? "[view] backward" : "[view] forward");
    bv.up = BindAt(v.up, b, "[view] up");
    Describe(out, "position", bv.position);
    Describe(out, v.backward ? "backward" : "forward", bv.forward);
    Describe(out, "up", bv.up);
    if (v.right) {
        bv.right = BindAt(*v.right, b, "[view] right");
        Describe(out, "right", *bv.right);
    }
    if (v.fov) {
        bv.fov = BindNumber(*v.fov, b, "[view] fov");
        Describe(out, "fov", *bv.fov);
    }
    if (!v.setFov.empty()) try {
        const Symbol get = d.Function(v.getFov), set = d.Function(v.setFov);
        if (!MemberShaped(get, Kind::Float, {}))
            throw std::runtime_error("[view] get_fov " + v.getFov + " (" + get.undecorated + ") is not a member function that takes nothing and returns a float");
        if (!MemberShaped(set, Kind::Void, {Kind::Float}))
            throw std::runtime_error("[view] set_fov " + v.setFov + " (" + set.undecorated + ") is not a member function that takes a float and returns nothing");
        std::vector<std::uintptr_t> eases = Reads(game, mem, "the callers of get_fov", code::EasingReads, get.address, set.address);
        out.notes.push_back("fov set by " + set.undecorated + ", " + Where(game, set.address) + ", read by " + get.undecorated + ", " +
                            Where(game, get.address));
        for (const std::uintptr_t at : eases) out.notes.push_back("  eased from what it reads, back at " + Where(game, at));
        bv.getFov = get, bv.setFov = set, bv.fovEases = std::move(eases);
    } catch (const std::runtime_error& e) {
        // A game's update may drop or change them, and the head pose does not need them.
        out.notes.push_back(std::string("GameFov off: ") + e.what());
    }
    if (!v.weaponMatrix.empty()) try {
        const Symbol matrix = d.Function(v.weaponMatrix), projection = d.Function(v.weaponProjection);
        for (const auto& [key, fn] : {std::pair("weapon_matrix", &matrix), std::pair("weapon_projection", &projection)})
            if (!MemberShaped(*fn, Kind::Pointer, {}))
                throw std::runtime_error(std::string("[view] ") + key + " " + fn->undecorated + " is not a member function that takes nothing and returns a matrix");
        std::vector<std::uintptr_t> reads = Reads(game, mem, "the callers of weapon_matrix", code::CallsBeside, matrix.address, projection.address);
        if (reads.empty()) throw std::runtime_error("no function calls both " + matrix.undecorated + " and " + projection.undecorated);
        out.notes.push_back("weapon matrix " + matrix.undecorated + ", " + Where(game, matrix.address));
        for (const std::uintptr_t at : reads) out.notes.push_back("  read clean, back at " + Where(game, at));
        bv.weaponMatrix = matrix, bv.weaponReads = std::move(reads);
    } catch (const std::runtime_error& e) {
        out.notes.push_back(std::string("weapon matrix off: ") + e.what());
    }
    if (v.camera) {
        bv.camera = BindPointer(*v.camera, b, "[view] camera");
        Describe(out, "only the camera", *bv.camera);
    }
    const Binder copies = d.MakeBinder(bv.params, &bv.hook);
    for (const profile::View::Copy& c : v.copies) {
        if (c.right.has_value() != bv.right.has_value())
            throw std::runtime_error("[[copy]] right needs [view] right, and the other way round");
        // Undiscovered goes up as the [view]'s own would: a copy left out would
        // hand the drawn view to whatever reads the copy, the aim among them.
        BoundView::Copy bc;
        bc.position = BindAt(c.position, copies, "[[copy]] position");
        bc.forward = BindAt(c.forward, copies, "[[copy]] forward");
        bc.up = BindAt(c.up, copies, "[[copy]] up");
        if (c.right) bc.right = BindAt(*c.right, copies, "[[copy]] right");
        Describe(out, "copy position", bc.position);
        Describe(out, "copy forward", bc.forward);
        Describe(out, "copy up", bc.up);
        if (bc.right) Describe(out, "copy right", *bc.right);
        // All or none: a sky drawn from the leaned eye over clouds drawn from
        // the clean one would slide against them.
        try {
            for (const std::string& name : c.trackedDuring) {
                bc.trackedDuring.push_back(d.Function(name));
                out.notes.push_back("copy tracked during " + name + " = " + Where(game, bc.trackedDuring.back().address));
            }
        } catch (const Undiscovered& e) {
            bc.trackedDuring.clear();
            out.notes.push_back(std::string("tracked_during off, every function of it: ") + e.what());
        }
        bv.copies.push_back(std::move(bc));
    }
    return bv;
}

void BindGates(const profile::Profile& p, const Binder& b, Bound& out) {
    for (const profile::Gate& spec : p.gates) {
        BoundGate g{spec,
                    spec.kind == profile::Gate::Kind::Class ? BindPointer(spec.path, b, "[[gate]] path")
                                                            : BindNumber(spec.path, b, "[[gate]] path"),
                    {},
                    {}};
        for (const Path& u : spec.unless) g.unless.push_back(BindNumber(u, b, "[[gate]] unless"));
        for (const Path& u : spec.unlessAny) g.unlessAny.push_back(BindNumber(u, b, "[[gate]] unless_any"));
        Describe(out, "gate (" + spec.reason + ")", g.path);
        out.gates.push_back(std::move(g));
    }
}

BoundCollision BindCollision(const profile::Profile& p, Discovery& d, const Game& game, const std::vector<Type>& hookParams,
                             Bound& out) {
    const profile::Collision& c = p.collision;
    BoundCollision bc;
    bc.call = d.Function(c.call);
    bc.params = CallParams(bc.call);
    bc.radiusCm = c.radiusCm;
    const std::string where = "[collision] " + c.call;
    if (c.args.size() != bc.params.size())
        throw std::runtime_error(where + " takes " + std::to_string(bc.params.size()) + " arguments, `this` included; args gives " +
                                 std::to_string(c.args.size()));
    if (!IsWord(bc.call.sig.type.kind))
        throw std::runtime_error(where + " returns " + bc.call.sig.type.text + "; a hit is a nonzero integer return");
    const Binder b = d.MakeBinder(hookParams);
    int ends = 0;
    for (std::size_t i = 0; i < c.args.size(); ++i) {
        const std::string& a = c.args[i];
        Type& t = bc.params[i];
        BoundArg ba;
        const auto need = [&](bool ok, const char* what) {
            if (!ok) throw std::runtime_error(where + " argument " + std::to_string(i) + " is a " + t.text + ", not " + what + " (" + a + ")");
        };
        if (a == "from" || a == "direction" || a == "null") {
            need(t.kind == Kind::Pointer, "a pointer");
            ba.kind = a == "from" ? BoundArg::Kind::From : a == "direction" ? BoundArg::Kind::Direction : BoundArg::Kind::Null;
            if (a == "from") bc.fromArg = i;
        } else if (a == "game") {
            need(IsWord(t.kind), "a number or a pointer");
            ba.kind = BoundArg::Kind::Game;
            bc.watched = true;
        } else if (a == "range") {
            need(t.kind == Kind::Pointer, "a pointer to a float");
            ba.kind = BoundArg::Kind::Range;
            ++ends;
        } else if (a == "to") {
            need(t.kind == Kind::Pointer, "a pointer to three floats");
            ba.kind = BoundArg::Kind::To;
            bc.toArg = i;
            ++ends;
        } else if (a == "scratch") {
            // x64 hands a class over eight bytes by value as a pointer to a
            // copy; x86 copies it onto the stack, which no call here does.
            if constexpr (kPointerSize == 8) need(t.kind == Kind::Pointer || t.kind == Kind::Value, "a pointer or a class taken by value");
            else need(t.kind == Kind::Pointer, "a pointer (x86 passes a class by value on the stack)");
            ba.kind = BoundArg::Kind::Scratch;
            t = Type{Kind::Pointer, kPointerSize, t.text};
        } else if (!a.empty() && (std::isdigit(static_cast<unsigned char>(a[0])) || a[0] == '-')) {
            need(IsInteger(t.kind), "an integer");
            ba.kind = BoundArg::Kind::Integer;
            std::size_t used = 0;
            ba.value = std::stoll(a, &used, 0);
            if (used != a.size()) throw std::runtime_error(where + " argument " + std::to_string(i) + " '" + a + "' is not an integer");
        } else {
            Path path;
            try {
                path = ParsePath(a);
            } catch (const std::invalid_argument& e) {
                throw std::runtime_error(where + " argument " + std::to_string(i) + " '" + a +
                                         "' is not from, direction, range, to, scratch, null, game, an integer or a path: " + e.what());
            }
            need(t.kind == Kind::Pointer, "a pointer: a path names an object");
            ba.kind = BoundArg::Kind::Path;
            // An address names an object held in place, a base class at
            // +[Name] included; it is passed as it is, with no read.
            ba.path = BoundPath(path, b);
            if (!ba.path->EndsAtAddress() && ba.path->Result() != Kind::Pointer)
                throw std::runtime_error(where + " argument " + std::to_string(i) + " '" + a +
                                         "' must end in a pointer, or at the address of an object held in place");
            Describe(out, "collision argument " + std::to_string(i), *ba.path);
        }
        bc.args.push_back(std::move(ba));
    }
    if (c.onlyWhile) {
        bc.onlyWhile = BindNumber(*c.onlyWhile, b, "[collision] only_while");
        Describe(out, "collision only while", *bc.onlyWhile);
    }
    if (c.nearClip) {
        if (!p.view.fov) throw std::runtime_error("[collision] near_clip sizes the standoff by the view's FOV, and [view] names no fov");
        bc.nearClip = BindNumber(*c.nearClip, b, "[collision] near_clip");
        Describe(out, "collision near clip", *bc.nearClip);
    }
    if (ends != 1)
        throw std::runtime_error(where + ": args must pass exactly one of `range` (the float the call shortens to the hit) or `to` (the "
                                         "end point it moves back to the hit)");
    if (bc.watched) {
        const auto passes = [&](BoundArg::Kind k) {
            return std::any_of(bc.args.begin(), bc.args.end(), [k](const BoundArg& a) { return a.kind == k; });
        };
        if (!passes(BoundArg::Kind::From) || !passes(BoundArg::Kind::To))
            throw std::runtime_error(where + ": a `game` argument is taken from the game's own aim trace, which is told by its start and end "
                                             "point, so args pass `from` and `to`");
        if (bc.params.size() > static_cast<std::size_t>(kPointerSize == 8 ? hooks::kCallArgs : hooks::kArgs))
            throw std::runtime_error(where + " takes " + std::to_string(bc.params.size()) + " arguments, more than a hook stands in for here");
    }
    // x86's callers pass one stack dword per argument.
    for (const Type& t : bc.params)
        if (t.size > kPointerSize)
            throw std::runtime_error(where + " takes a " + t.text + ", which is two stack dwords; a call passes one-dword arguments");
    out.notes.push_back("collision " + c.call + " = " + bc.call.undecorated + ", " + Where(game, bc.call.address));
    return bc;
}

// An exported member function the element is moved with, checked against
// the signature its decoration gives: `params` after `this`, and the return.
Symbol ElementCall(Discovery& d, const std::string& name, const char* key, const std::vector<Kind>& params, Kind returns) {
    Symbol s = d.Function(name);
    if (!MemberShaped(s, returns, params))
        throw std::runtime_error(std::string("[reticle] ") + key + " " + name + " (" + s.undecorated +
                                 ") is not the member function an element is moved with; see profile.h Reticle");
    return s;
}

// A crosshair the aim is behind is skipped, so a hook that draws one returns nothing.
void RequireVoidHook(const Symbol& s, const std::string& name) {
    if (s.sig.type.kind != Kind::Void)
        throw std::runtime_error("[reticle] hook " + name + " returns " + s.sig.type.text +
                                 "; a crosshair the aim is behind is skipped, so the hook must return nothing");
}

void BindGuiReticle(const profile::Reticle& r, Discovery& d, const Game& game, BoundReticle& br, Bound& out) {
    br.hookParams = out.view.params;
    br.gui = BindPointer(*r.gui, d.MakeBinder(br.hookParams), "[reticle] gui");
    Describe(out, "reticle gui", *br.gui);
    br.layout = ElementCall(d, r.layout, "layout", {}, Kind::Pointer);
    br.setX = ElementCall(d, r.setX, "set_x", {Kind::Float}, Kind::Void);
    br.setY = ElementCall(d, r.setY, "set_y", {Kind::Float}, Kind::Void);
    br.getX = ElementCall(d, r.getX, "get_x", {}, Kind::Float);
    br.getY = ElementCall(d, r.getY, "get_y", {}, Kind::Float);
    br.parent = ElementCall(d, r.parent, "parent", {}, Kind::Pointer);
    br.screenToLocal = ElementCall(d, r.screenToLocal, "screen_to_local", {Kind::Pointer, Kind::Pointer}, Kind::Bool);
    for (const Symbol* s : {&br.layout, &br.setX, &br.setY, &br.getX, &br.getY, &br.parent, &br.screenToLocal})
        out.notes.push_back("reticle gui call " + s->undecorated + ", " + Where(game, s->address));
}

void BindElementReticle(const profile::Reticle& r, Discovery& d, const Game& game, const cameraunlock::memory::Memory& mem, BoundReticle& br, Bound& out) {
    for (const std::string& name : r.hooks) {
        BoundReticle::ElementHook h{d.Function(name), {}};
        RequireVoidHook(h.fn, name);
        if (!h.fn.sig.member || !h.fn.sig.params.empty())
            throw std::runtime_error("[reticle] hooks " + name + " must be a member function that takes nothing: the element is moved after it");
        // Only the element class's own vtable: the same function sits in
        // every UI class that does not override it.
        const cameraunlock::memory::ModuleMap& map = game.CodeOf(h.fn.address).Map();
        const std::string what = "[reticle] " + name + " in the vtable of " + r.element;
        const std::uintptr_t vtable = Analyse(what, [&] { return code::ClassVtable(mem, map, r.element); });
        const std::vector<std::uintptr_t> entries = Analyse(what, [&] { return code::VtableEntries(mem, map, vtable); });
        for (std::size_t i = 0; i < entries.size(); ++i)
            if (entries[i] == h.fn.address) h.slots.push_back(vtable + kPointerSize * i);
        if (h.slots.empty()) throw Undiscovered(what + ": none of its " + std::to_string(entries.size()) + " slots holds " + name);
        std::string at;
        for (const std::uintptr_t slot : h.slots) at += (at.empty() ? "" : ", ") + std::to_string((slot - vtable) / kPointerSize);
        out.notes.push_back("reticle " + name + " = " + Where(game, h.fn.address) + ", slot " + at + " of the vtable of " + r.element +
                            " at " + Where(game, vtable));
        br.elementHooks.push_back(std::move(h));
    }
    br.hookParams = {types::kThis};
    br.getPosition = ElementCall(d, r.getPosition, "get_position", {}, Kind::Value);
    br.setPosition = ElementCall(d, r.setPosition, "set_position", {Kind::Pointer}, Kind::Void);
    br.parent = ElementCall(d, r.parent, "parent", {}, Kind::Pointer);
    br.setVisible = ElementCall(d, r.setVisible, "set_visible", {Kind::Bool}, Kind::Void);
    br.isVisible = ElementCall(d, r.isVisible, "is_visible", {}, Kind::Bool);
    std::vector<const Symbol*> calls = {&br.getPosition, &br.setPosition, &br.parent, &br.setVisible, &br.isVisible};
    if (r.screenPosition.empty()) {
        br.getTopLeft = ElementCall(d, r.getTopLeft, "get_top_left", {}, Kind::Value);
        br.toLocal = ElementCall(d, r.toLocal, "to_local", {Kind::Float, Kind::Float, Kind::Pointer, Kind::Pointer}, Kind::Void);
        calls.insert(calls.end(), {&br.getTopLeft, &br.toLocal});
    } else {
        br.screenPosition = ElementCall(d, r.screenPosition, "screen_position", {}, Kind::Value);
        br.size = ElementCall(d, r.size, "size", {}, Kind::Value);
        calls.insert(calls.end(), {&br.screenPosition, &br.size});
    }
    if (!r.child.empty()) {
        br.childCount = ElementCall(d, r.childCount, "child_count", {}, Kind::Int);
        br.child = ElementCall(d, r.child, "child", {Kind::Int}, Kind::Pointer);
        calls.insert(calls.end(), {&br.childCount, &br.child});
    }
    for (const Symbol* s : calls) out.notes.push_back("reticle element call " + s->undecorated + ", " + Where(game, s->address));
}

void BindVertexReticle(const profile::Reticle& r, Discovery& d, const Game& game, const cameraunlock::memory::Memory& mem, BoundReticle& br, Bound& out) {
    br.hook = d.Function(r.hook);
    RequireVoidHook(br.hook, r.hook);
    br.hookParams = CallParams(br.hook);
    br.lock = d.Function(r.lock);
    br.unlock = d.Function(r.unlock);
    if (!MemberShaped(br.lock, Kind::Pointer, {Kind::UInt, Kind::UInt, Kind::Pointer}))
        throw std::runtime_error("[reticle] lock " + r.lock + " must be a member function (u32 count, u32 stride, ptr) returning ptr");
    if (!MemberShaped(br.unlock, Kind::Void, {Kind::UInt, Kind::UInt}))
        throw std::runtime_error("[reticle] unlock " + r.unlock + " must be a member function (u32 count, u32 stride) returning void");
    // Only the hook's own calls: the stream carries every other 2D draw.
    if (br.lock.address == br.unlock.address)
        throw Undiscovered("[reticle] " + r.lock + " and " + r.unlock + " are one function, " + Where(game, br.lock.address));
    const auto sitesIn = [&](const Symbol& fn, const std::string& name) {
        const code::ModuleCode& code = game.CodeOf(br.hook.address);
        std::vector<code::CallSite> sites;
        for (const code::CallSite& site : code::CallSites(mem, code.Map(), code, fn.address))
            if (!site.jump && site.function == br.hook.address) sites.push_back(site);
        if (sites.empty()) throw Undiscovered("[reticle] " + r.hook + " makes no direct call to " + name);
        for (const code::CallSite& site : sites)
            out.notes.push_back("reticle " + name + " = " + Where(game, fn.address) + ", called at " + Where(game, site.at));
        return sites;
    };
    br.lockSites = sitesIn(br.lock, r.lock);
    br.unlockSites = sitesIn(br.unlock, r.unlock);
    // A stream is locked, written and unlocked: as many unlocks as locks,
    // each lock before the next unlock. Anything else is not the stream.
    bool paired = br.lockSites.size() == br.unlockSites.size();
    for (std::size_t i = 0; paired && i < br.lockSites.size(); ++i)
        paired = br.lockSites[i].at < br.unlockSites[i].at && (i + 1 == br.lockSites.size() || br.unlockSites[i].at < br.lockSites[i + 1].at);
    if (!paired)
        throw Undiscovered("[reticle] " + r.hook + " does not call " + r.lock + " and " + r.unlock + " in pairs, a lock before each unlock");
}

void BindPointReticle(const profile::Reticle& r, Discovery& d, BoundReticle& br) {
    br.hook = d.Function(r.hook);
    br.point = d.Function(r.point);
    RequireVoidHook(br.hook, r.hook);
    br.hookParams = CallParams(br.hook);
    br.pointParams = CallParams(br.point);
    for (const int i : {r.x, r.y})
        if (static_cast<std::size_t>(i) >= br.pointParams.size() || br.pointParams[static_cast<std::size_t>(i)].kind != Kind::Float)
            throw std::runtime_error("[reticle] arg" + std::to_string(i) + " of " + r.point + " is not a float");
}

BoundReticle BindReticle(const profile::Reticle& r, Discovery& d, const Game& game, const cameraunlock::memory::Memory& mem, Bound& out) {
    BoundReticle br;
    br.spec = r;
    if (r.gui) BindGuiReticle(r, d, game, br, out);
    else if (!r.element.empty()) BindElementReticle(r, d, game, mem, br, out);
    else if (!r.lock.empty()) BindVertexReticle(r, d, game, mem, br, out);
    else BindPointReticle(r, d, br);
    const Binder b = d.MakeBinder(br.hookParams);
    if (r.distance) {
        br.distance = BindNumber(*r.distance, b, "[reticle] distance");
        Describe(out, "reticle distance", *br.distance);
    }
    br.width = BindNumber(r.width, b, "[reticle] width");
    br.height = BindNumber(r.height, b, "[reticle] height");
    Describe(out, "reticle width", br.width);
    Describe(out, "reticle height", br.height);
    if (!r.lock.empty())
        out.notes.push_back("reticle " + r.hook + " = " + br.hook.undecorated + ", " + Where(game, br.hook.address) +
                            ", the vertices it locks moved at " + r.unlock);
    else if (r.gui)
        out.notes.push_back("reticle: the GUI element " + r.gui->text + " is placed after each [view] hook call");
    else if (r.element.empty())
        out.notes.push_back("reticle " + r.hook + " = " + br.hook.undecorated + ", " + Where(game, br.hook.address) + ", its " + r.point +
                            " points moved, " + Where(game, br.point.address));
    else
        out.notes.push_back("reticle: the " + r.element + " element is moved after each of its hooks");
    return br;
}

// `view` binds a beam on the screen's paths, which are read in the [view] hook.
BoundFollow BindFollow(const profile::Follow& f, Discovery& d, const Game& game, const cameraunlock::memory::Memory& mem, const Binder& view, Bound& out) {
    BoundFollow bf;
    bf.spec = f;
    if (f.screenX) {
        bf.component = BindPointer(*f.component, view, "[[follow]] component");
        const auto floatAt = [&](const Path& p, const char* what) {
            BoundPath b(p, view);
            if (b.Result() != Kind::Pointer || !b.EndsAtAddress())
                throw std::runtime_error(std::string(what) + " '" + p.text + "' must end at the address of the float the game places the beam by");
            Describe(out, what, b);
            return b;
        };
        bf.screenX = floatAt(*f.screenX, "[[follow]] screen_x");
        bf.screenY = floatAt(*f.screenY, "[[follow]] screen_y");
        Describe(out, "[[follow]] component", *bf.component);
        out.notes.push_back("follow: a beam on the screen, placed through " + f.screenX->text + " and " + f.screenY->text);
        return bf;
    }
    bf.hook = d.Function(f.hook);
    bf.params = CallParams(bf.hook);
    bf.route = BindRoute(f.patch, bf.hook, {}, game, mem, "[[follow]]", out);
    const auto pointerArg = [&](const std::vector<Type>& params, int i, const std::string& fn, const char* what) {
        if (i < 0 || static_cast<std::size_t>(i) >= params.size() || params[static_cast<std::size_t>(i)].kind != Kind::Pointer)
            throw std::runtime_error("[[follow]] " + std::string(what) + " arg" + std::to_string(i) + " of " + fn + " is not a pointer");
    };
    pointerArg(bf.params, f.object, f.hook, "component");
    pointerArg(bf.params, f.direction, f.hook, "direction");
    if (!f.positionHook.empty()) {
        bf.positionHook = d.Function(f.positionHook);
        bf.positionParams = CallParams(*bf.positionHook);
        bf.positionRoute = BindRoute(f.patch, *bf.positionHook, {}, game, mem, "[[follow]]", out);
        pointerArg(bf.positionParams, f.object, f.positionHook, "component");
        pointerArg(bf.positionParams, f.position, f.positionHook, "position");
    }
    for (const int a : f.also) pointerArg(bf.params, a, f.hook, "also");
    if (f.positionAt) {
        bf.positionAt = BindAt(*f.positionAt, d.MakeBinder(bf.params), "[[follow]] position_at");
        Describe(out, "follow position", *bf.positionAt);
    } else {
        bf.positionOf = d.Function(f.positionOf);
        if (!bf.positionOf->sig.member || !bf.positionOf->sig.params.empty() || bf.positionOf->sig.type.kind != Kind::Value)
            throw std::runtime_error("[[follow]] position_of " + f.positionOf + " must be a member function that takes nothing and returns a vector");
    }
    out.notes.push_back("follow " + f.hook + " = " + bf.hook.undecorated + ", " + Where(game, bf.hook.address));
    return bf;
}

// `view` is what the paths bind with when [weapon] has no hook of its own:
// they are read in the [view] hook.
BoundWeapon BindWeapon(const profile::Weapon& pw, Discovery& d, const Game& game, const cameraunlock::memory::Memory& mem, const Binder& view, Bound& out) {
    std::optional<Symbol> hook;
    std::vector<Type> params;
    hooks::Route route;
    if (!pw.hook.empty()) {
        hook = d.Function(pw.hook);
        params = CallParams(*hook);
        route = BindRoute(pw.patch, *hook, {}, game, mem, "[weapon]", out);
        out.notes.push_back("weapon hook " + pw.hook + " = " + hook->undecorated + ", " + Where(game, hook->address));
    }
    const Binder wb = hook ? d.MakeBinder(params) : view;
    BoundWeapon w{pw.classes,
                  std::move(hook),
                  std::move(params),
                  std::move(route),
                  BindAt(pw.position, wb, "[weapon] position"),
                  BindAt(pw.forward, wb, "[weapon] forward"),
                  BindAt(pw.up, wb, "[weapon] up"),
                  std::nullopt,
                  BindNumber(pw.fovScale, wb, "[weapon] fov_scale")};
    if (pw.right) w.right = BindAt(*pw.right, wb, "[weapon] right");
    Describe(out, "weapon position", w.position);
    Describe(out, "weapon forward", w.forward);
    Describe(out, "weapon up", w.up);
    if (w.right) Describe(out, "weapon right", *w.right);
    Describe(out, "weapon fov scale", w.fovScale);
    return w;
}

// A feature that needs what this build's code does not give one answer for
// is off, with a note "<what> off: <why>"; any other error still throws.
template <class F>
void UnlessUndiscovered(const char* what, Bound& out, F&& bind) {
    try {
        bind();
    } catch (const Undiscovered& e) {
        out.notes.push_back(std::string(what) + " off: " + e.what());
    }
}

}  // namespace

void Game::Add(const std::string& name, std::uintptr_t base) {
    const cameraunlock::memory::ProcessMemory mem;
    exports_.Add(name, mem, base);
    code_.push_back(std::make_unique<code::ModuleCode>(base));
}

const code::ModuleCode& Game::CodeOf(std::uintptr_t at) const {
    const auto& modules = exports_.Modules();
    for (std::size_t i = 0; i < modules.size(); ++i)
        if (at >= modules[i].base && at < modules[i].end) return *code_[i];
    throw std::runtime_error(note::Hex(at) + " is in no module the backend reads");
}

const code::ModuleCode& Game::Module(const std::string& name) const {
    const auto& modules = exports_.Modules();
    for (std::size_t i = 0; i < modules.size(); ++i)
        if (name.empty() ? i == 0 : SameName(modules[i].name, name)) return *code_[i];
    throw std::runtime_error("module " + name + " is not loaded");
}

std::vector<Type> CallParams(const Symbol& s) {
    std::vector<Type> out;
    if (s.sig.member) out.push_back(types::kThis);
    out.insert(out.end(), s.sig.params.begin(), s.sig.params.end());
    return out;
}

Bound Bind(const profile::Profile& p, const Game& game, const cameraunlock::memory::Memory& mem) {
    Bound out;
    Discovery d(p, game, mem, out.notes);
    out.view = BindView(p, d, game, mem, out);
    const Binder b = d.MakeBinder(out.view.params);
    BindGates(p, b, out);
    if (p.ads)
        for (const Path& a : p.ads->aiming) {
            out.aiming.push_back(BindNumber(a, b, "[ads] aiming"));
            Describe(out, "aiming", out.aiming.back());
        }
    for (const BoundPath& a : out.aiming)
        if (a.Of().root == Path::Root::View && !out.view.fov)
            throw std::runtime_error("[ads] aiming reads " + a.Of().text + ", which needs [view] fov");
    if (p.zoom.base) {
        out.zoomBase = BindNumber(*p.zoom.base, b, "[zoom] base");
        Describe(out, "zoom base", *out.zoomBase);
    }
    if (!p.collision.enabled) out.notes.push_back("collision off ([collision] enabled = false)");
    else UnlessUndiscovered("collision", out, [&] { out.collision = BindCollision(p, d, game, out.view.params, out); });
    for (const profile::Follow& f : p.followHooks)
        UnlessUndiscovered("follow", out, [&] { out.follows.push_back(BindFollow(f, d, game, mem, b, out)); });
    if (p.reticle) UnlessUndiscovered("reticle", out, [&] { out.reticle = BindReticle(*p.reticle, d, game, mem, out); });
    if (p.weapon) UnlessUndiscovered("weapon", out, [&] { out.weapon = BindWeapon(*p.weapon, d, game, mem, b, out); });
    return out;
}

}  // namespace uht::exported
