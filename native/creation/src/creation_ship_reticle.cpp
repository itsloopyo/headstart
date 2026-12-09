// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "creation_ship_reticle.h"

#include <Windows.h>

#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

#include <cameraunlock/logging/file_log.h>

#include "aim_projection.h"
#include "creation_detour.h"
#include "creation_discovery.h"
#include "creation_ship.h"
#include "creation_view.h"
#include <cameraunlock/memory/process_memory.h>
#include <cameraunlock/memory/x64_analysis.h>

namespace uht::creation::ship_reticle {
namespace {

namespace log = cameraunlock::logging;

const cameraunlock::memory::ProcessMemory g_mem;

// Where Scaleform's GFx::Value keeps its type and its payload, as the game's
// own GetVariable callers read them back (code::FindRootVariables; +0x18 and
// +0x20 on 1.16.244.0, as starfield-headtracking src/ui/stock_reticle.cpp
// GfxNumber lays it out).
std::size_t g_typeAt = 0, g_numberAt = 0;
// Room for the value: its members before the type, and a payload of up to 16
// bytes after the number's start.
constexpr std::size_t kValueBytes = 0x40;

// A GFx::Value for the game to fill or read, zeroed but for its type.
struct Value {
    alignas(16) std::uint8_t bytes[kValueBytes] = {};
    explicit Value(std::uint32_t type) { std::memcpy(bytes + g_typeAt, &type, sizeof(type)); }
    std::uint32_t Type() const {
        std::uint32_t type;
        std::memcpy(&type, bytes + g_typeAt, sizeof(type));
        return type;
    }
    double Number() const {
        double number;
        std::memcpy(&number, bytes + g_numberAt, sizeof(number));
        return number;
    }
    void SetNumber(double number) { std::memcpy(bytes + g_numberAt, &number, sizeof(number)); }
    std::uint8_t Flag() const { return bytes[g_numberAt]; }
    void SetFlag(bool flag) { bytes[g_numberAt] = flag ? 1 : 0; }
};
// The value types the backend writes and reads: a number, a Boolean, and the
// bit a managed value holding a reference carries.
constexpr std::uint32_t kNumber = 5;
// A Boolean's flag is the payload's first byte (starfield-headtracking
// notes of 2026-10-03, "aim marker moved to the HUD").
constexpr std::uint32_t kBoolean = 2;
constexpr std::uint32_t kManaged = 0x40;

struct Rect {
    float left, top, right, bottom;
};

// An aim behind the view has no place on screen: the circle is put this many
// frame widths outside it.
constexpr double kOffscreenWidths = 2.0;
// The ship HUD's update runs every frame it is open; a movie whose menu has
// not updated for this long is taken to be gone with it.
constexpr ULONGLONG kOpenMs = 250;
// How far into the menu and the movie their members are looked for.
constexpr std::size_t kMenuSpan = 0x400;
constexpr std::size_t kMovieSpan = 0x100;

using UpdateFn = void (*)(void*, void*, void*, void*);
using CaptureFn = std::uint64_t (*)(void*, bool);
using RectFn = Rect* (*)(void*, Rect*);
using GetFn = bool (*)(void*, Value*, const char*);
using SetFn = bool (*)(void*, const char*, const Value*, std::uint32_t);
using ReleaseFn = void (*)(Value*);

// One clip moved: the ship's aim circle or the crosshair on foot.
struct Mover {
    const char* name = "";      // for the log
    bool ship = false;          // aims along the ship's shots, not the player camera's
    bool overlay = false;       // covers the view, so is never sent off it
    profile::ShipReticle cfg;
    std::string x, y;
    std::vector<std::string> scaleX, scaleY;
    std::vector<std::string> besideX, besideY;
    std::vector<std::string> keptX, keptY;
    std::string clipScaleX, clipScaleY;  // the clip's own, which its kept children's places are in
    std::string visible, alpha;  // the clip's, for the free look marker
    bool held = false;           // the clip is held up as the marker; the capture's thread only
    std::uintptr_t menuVtable = 0;
    std::uintptr_t update = 0;  // the menu's per-frame virtual
    std::atomic<std::size_t> movieAt{0};
    std::atomic<std::uintptr_t> movie{0};
    std::atomic<ULONGLONG> updatedAt{0};
    std::atomic<bool> broken{false}, loggedFirst{false};
    // The reason last logged for a frame the clip was left alone, cleared by a frame it moved:
    // a reason is said when it comes, not every second while it lasts, and a new one at most
    // once a second. Every reason is a string literal.
    std::atomic<const char*> failLogged{nullptr};
    std::atomic<ULONGLONG> failLoggedAt{0};
};
constexpr int kMovers = 3;
constexpr std::size_t kBesideMax = 4;
Mover g_movers[kMovers];
std::atomic<int> g_count{0};
// The original of each hooked update, one per distinct address: two menus
// that inherit one update share one detour.
UpdateFn g_updates[kMovers] = {};
std::uintptr_t g_updateAt[kMovers] = {};

std::uintptr_t g_movieVtable = 0, g_rootVtable = 0;
CaptureFn g_capture = nullptr;
RectFn g_rect = nullptr;
GetFn g_get = nullptr;
SetFn g_set = nullptr;
ReleaseFn g_release = nullptr;
std::atomic<std::size_t> g_rootAt{0};
bool g_captureHooked = false;

// The one member of `obj`, within `span`, pointing at an object whose vtable
// is `vtable`; 0 for none or several.
std::size_t MemberOf(std::uintptr_t obj, std::uintptr_t vtable, std::size_t span) {
    std::size_t found = 0;
    int count = 0;
    for (std::size_t at = 8; at < span; at += 8) {
        const std::uintptr_t p = g_mem.Ptr(obj + at);
        if (cameraunlock::memory::PlausiblePtr(p) && g_mem.Ptr(p) == vtable) {
            found = at;
            ++count;
        }
    }
    return count == 1 ? found : 0;
}

// Called only from the movie's own capture, so the movie and its root are
// alive; a path the movie does not hold reads and writes false.
bool GetNumber(void* root, const char* path, double& out) {
    Value v(0);
    const bool found = g_get(root, &v, path);
    if (v.Type() & kManaged) {
        g_release(&v);
        return false;
    }
    if (!found || v.Type() != kNumber || !std::isfinite(v.Number())) return false;
    out = v.Number();
    return true;
}

bool SetNumber(void* root, const char* path, double number) {
    Value v(kNumber);
    v.SetNumber(number);
    return g_set(root, path, &v, 0);
}

bool GetBool(void* root, const char* path, bool& out) {
    Value v(0);
    const bool found = g_get(root, &v, path);
    if (v.Type() & kManaged) {
        g_release(&v);
        return false;
    }
    if (!found || v.Type() != kBoolean) return false;
    out = v.Flag() != 0;
    return true;
}

bool SetBool(void* root, const char* path, bool flag) {
    Value v(kBoolean);
    v.SetFlag(flag);
    return g_set(root, path, &v, 0);
}

bool VisibleRect(void* movie, Rect& out) {
    g_rect(movie, &out);
    return out.right > out.left && out.bottom > out.top;
}

// The clip's place, the places of the clips beside it, and the offset that
// puts it where the clean aim lands on the view, in the clip's parent's units.
struct Place {
    void* root = nullptr;
    double x = 0, y = 0, dx = 0, dy = 0;
    double bx[kBesideMax] = {}, by[kBesideMax] = {};
    double kx[kBesideMax] = {}, ky[kBesideMax] = {};
    double csx = 1, csy = 1;  // the clip's own scale
};

// Where the clean aim lands on the drawn view; false when this frame has no
// clean aim to show (the clip stays where the game puts it).
bool Aim(const Mover& m, bool& onView, double& nx, double& ny) {
    const view::Shot shot = view::LastShot();
    if (!shot.valid) return false;
    if (m.ship) {
        // The head turn the shots are taken back by is the frame's the newest
        // conversion was paired with; the frustum is the drawn frame's.
        ship::Pair frame;
        if (!ship::CircleAim(frame)) return false;
        onView = AimOnView(frame.clean, frame.view, shot.orientation, shot.right, shot.top, nx, ny);
        return true;
    }
    // On foot the shot leaves along the player camera's clean forward. Only
    // its direction is shown: no hit distance is read, so a lean leaves the
    // crosshair off the hit by lean / distance (10 cm at 5 m: 1.1 degrees).
    onView = AimOnView(shot.clean, shot.view, shot.orientation, shot.right, shot.top, nx, ny);
    return true;
}

// The movie's root, or why there is none.
const char* RootOf(const Mover& m, void* movie, void*& out) {
    std::size_t rootAt = g_rootAt.load();
    if (!rootAt) {
        rootAt = MemberOf(reinterpret_cast<std::uintptr_t>(movie), g_rootVtable, kMovieSpan);
        if (!rootAt) return "the movie holds no one root of its class";
        g_rootAt.store(rootAt);
        log::Line("%s: the movie keeps its root at +0x%llX", m.name, static_cast<unsigned long long>(rootAt));
    }
    const std::uintptr_t root = g_mem.Ptr(reinterpret_cast<std::uintptr_t>(movie) + rootAt);
    if (!cameraunlock::memory::PlausiblePtr(root) || g_mem.Ptr(root) != g_rootVtable) return "the movie's root is not of its class";
    out = reinterpret_cast<void*>(root);
    return nullptr;
}

// `still` is set for a frame on which the clip keeps the game's place: no
// clean aim to show, or the head not turned.
const char* Prepare(const Mover& m, void* movie, Place& p, bool& still) {
    still = false;
    bool onView = false;
    double nx = 0, ny = 0;
    // An overlay sent off the view would take a scope's mask and reticle with it.
    if (!Aim(m, onView, nx, ny) || (onView && std::abs(nx) < 1e-6 && std::abs(ny) < 1e-6) || (!onView && m.overlay)) {
        still = true;
        return nullptr;
    }
    if (const char* why = RootOf(m, movie, p.root)) return why;
    if (!GetNumber(p.root, m.x.c_str(), p.x) || !GetNumber(p.root, m.y.c_str(), p.y)) return "the clip's place does not read";
    for (std::size_t i = 0; i < m.besideX.size(); ++i)
        if (!GetNumber(p.root, m.besideX[i].c_str(), p.bx[i]) || !GetNumber(p.root, m.besideY[i].c_str(), p.by[i]))
            return "a clip beside it does not read";
    for (std::size_t i = 0; i < m.keptX.size(); ++i)
        if (!GetNumber(p.root, m.keptX[i].c_str(), p.kx[i]) || !GetNumber(p.root, m.keptY[i].c_str(), p.ky[i]))
            return "a clip kept in place does not read";
    if (!m.keptX.empty() && (!GetNumber(p.root, m.clipScaleX.c_str(), p.csx) || !GetNumber(p.root, m.clipScaleY.c_str(), p.csy) ||
                             p.csx == 0 || p.csy == 0))
        return "the clip's own scale does not read";
    double sx = 1, sy = 1;
    for (std::size_t i = 0; i < m.scaleX.size(); ++i) {
        double a = 0, b = 0;
        if (!GetNumber(p.root, m.scaleX[i].c_str(), a) || !GetNumber(p.root, m.scaleY[i].c_str(), b) || a == 0 || b == 0)
            return "a scale above the clip does not read";
        sx *= a;
        sy *= b;
    }
    Rect rect{};
    if (!VisibleRect(movie, rect)) return "the movie's visible frame does not read";
    ship::CircleOffset(onView, nx, ny, rect.right - rect.left, rect.bottom - rect.top, sx, sy, kOffscreenWidths, p.dx, p.dy);
    if (!std::isfinite(p.dx) || !std::isfinite(p.dy)) return "the offset is not a number";
    return nullptr;
}

void Fail(Mover& m, const char* why) {
    if (m.failLogged.load() == why || !Due(m.failLoggedAt, kRepeatLogMs)) return;
    m.failLogged.store(why);
    log::Line("%s: the clip stays where the game puts it this frame: %s", m.name, why);
}

// Writes every clip at its place plus `k` times the offset; false if one did
// not write (all are still tried).
bool Write(const Mover& m, const Place& p, double k) {
    bool ok = SetNumber(p.root, m.x.c_str(), p.x + k * p.dx);
    ok = SetNumber(p.root, m.y.c_str(), p.y + k * p.dy) && ok;
    for (std::size_t i = 0; i < m.besideX.size(); ++i) {
        ok = SetNumber(p.root, m.besideX[i].c_str(), p.bx[i] + k * p.dx) && ok;
        ok = SetNumber(p.root, m.besideY[i].c_str(), p.by[i] + k * p.dy) && ok;
    }
    // A child kept in place moves back by the clip's offset, in the clip's own units.
    for (std::size_t i = 0; i < m.keptX.size(); ++i) {
        ok = SetNumber(p.root, m.keptX[i].c_str(), p.kx[i] - k * p.dx / p.csx) && ok;
        ok = SetNumber(p.root, m.keptY[i].c_str(), p.ky[i] - k * p.dy / p.csy) && ok;
    }
    return ok;
}

// The free look marker is the game's own crosshair, already on the clean aim.
// The HUD hides it while the sights are up, and again each time its data
// changes (every shot), so while the marker is wanted it is shown before each
// capture at the marker's opacity, and handed back once it is not
// (starfield-headtracking src/ui/stock_reticle.cpp HoldAimMarker).
void HoldMarker(Mover& m, void* movie) {
    const bool aiming = view::Aiming();
    const float opacity = aiming ? view::MarkerOpacity() : 0.0f;
    if (opacity <= 0.0f && !m.held) return;
    void* root = nullptr;
    if (const char* why = RootOf(m, movie, root)) return Fail(m, why);
    if (opacity > 0.0f) {
        bool shown = false;
        const bool read = GetBool(root, m.visible.c_str(), shown);
        if (!SetBool(root, m.visible.c_str(), true) || !SetNumber(root, m.alpha.c_str(), opacity))
            return Fail(m, "the crosshair could not be held up as the free look marker");
        if (!m.held)
            log::Line("%s: the crosshair is held up as the free look marker at %.2f while the sights are up (the HUD had it %s)", m.name,
                      opacity, !read ? "unreadable" : shown ? "shown" : "hidden");
        m.held = true;
        return;
    }
    // With the sights still up the HUD wants it hidden and does not say so
    // again until its data changes; with them down it has shown it already.
    if (!SetNumber(root, m.alpha.c_str(), 1.0) || (aiming && !SetBool(root, m.visible.c_str(), false)))
        return Fail(m, "the crosshair could not be handed back to the HUD");
    m.held = false;
    log::Line("%s: the crosshair is handed back to the HUD", m.name);
}

std::uint64_t CaptureDetour(void* movie, bool changed) {
    const auto at = reinterpret_cast<std::uintptr_t>(movie);
    Mover* m = nullptr;
    for (int i = 0, n = g_count.load(); at && i < n; ++i)
        if (g_movers[i].movie.load() == at) m = &g_movers[i];
    if (!m || m->broken.load()) return g_capture(movie, changed);
    const ULONGLONG now = GetTickCount64(), updated = m->updatedAt.load();
    if (updated > now || now - updated > kOpenMs) {
        // The menu closed: its movie may be freed and another put in its place.
        // This movie is still alive, being captured, and the HUD may open again on it.
        if (m->held) {
            void* root = nullptr;
            const char* why = RootOf(*m, movie, root);
            if (!why && !SetNumber(root, m->alpha.c_str(), 1.0)) why = "the crosshair's opacity does not write";
            if (why) log::Line("%s: the crosshair could not be handed back as the menu closed: %s", m->name, why);
            else log::Line("%s: the crosshair is handed back to the HUD as the menu closed", m->name);
        }
        m->movie.store(0);
        m->held = false;
        return g_capture(movie, changed);
    }
    if (m->cfg.marker) HoldMarker(*m, movie);
    Place p;
    bool still = false;
    if (const char* why = Prepare(*m, movie, p, still)) {
        Fail(*m, why);
        return g_capture(movie, changed);
    }
    if (still) return g_capture(movie, changed);
    if (!Write(*m, p, 1)) {
        Fail(*m, "the clip's place does not write");
        if (!Write(*m, p, 0)) {
            m->broken.store(true);
            log::Line("%s: the clip's place could not be put back; it is left to the game from now on", m->name);
        }
        return g_capture(movie, changed);
    }
    const std::uint64_t r = g_capture(movie, changed);
    if (!Write(*m, p, 0)) {
        // A clip left offset would feed the offset into the movie's own
        // script next frame and grow it; nothing is moved again.
        m->broken.store(true);
        log::Line("%s: the clip's place could not be put back after the capture; it is left to the game from now on", m->name);
    }
    m->failLogged.store(nullptr);
    if (!m->loggedFirst.exchange(true))
        log::Line("%s: the clip drawn at %.1f %.1f, %.1f %.1f from the game's place", m->name, p.x + p.dx, p.y + p.dy, p.dx, p.dy);
    return r;
}

// After a menu's own update: the movie it holds is the one to move while it
// keeps updating.
void Updated(std::uintptr_t updateAt, void* menu) {
    const auto at = reinterpret_cast<std::uintptr_t>(menu);
    if (!at) return;
    const std::uintptr_t vtable = g_mem.Ptr(at);
    for (int i = 0, n = g_count.load(); i < n; ++i) {
        Mover& m = g_movers[i];
        if (m.update != updateAt || vtable != m.menuVtable) continue;
        std::size_t movieAt = m.movieAt.load();
        if (!movieAt) {
            movieAt = MemberOf(at, g_movieVtable, kMenuSpan);
            if (!movieAt) {
                Fail(m, "the menu holds no one movie of its class");
                continue;
            }
            m.movieAt.store(movieAt);
            log::Line("%s: %s keeps its movie at +0x%llX", m.name, m.cfg.menu.c_str(), static_cast<unsigned long long>(movieAt));
        }
        m.movie.store(g_mem.Ptr(at + movieAt));
        m.updatedAt.store(GetTickCount64());
    }
}

template <int N>
void UpdateDetour(void* menu, void* a, void* b, void* c) {
    g_updates[N](menu, a, b, c);
    Updated(g_updateAt[N], menu);
}
using DetourFn = void (*)(void*, void*, void*, void*);
constexpr DetourFn kDetours[kMovers] = {&UpdateDetour<0>, &UpdateDetour<1>, &UpdateDetour<2>};

std::uintptr_t VtableOf(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const std::string& cxxName) {
    const std::string mangled = cameraunlock::memory::x64::MangledClass(cxxName);  // ".?AV" + name + "@@"
    const auto rtti = FindRtti(mem, map, mangled.substr(4, mangled.size() - 6));
    if (!rtti) throw std::runtime_error("no RTTI with a primary vtable for " + cxxName);
    return rtti->vtable;
}

std::uintptr_t Slot(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, std::uintptr_t vtable, int slot, const std::string& what) {
    const std::uintptr_t fn = mem.Ptr(vtable + static_cast<std::size_t>(slot) * 8);
    if (!map.InCode(fn)) throw std::runtime_error(what + " slot " + std::to_string(slot) + " is not code");
    return fn;
}

}  // namespace

void Install(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const profile::ShipReticle& cfg, const code::ScaleformSlots& slots, std::uintptr_t release,
             bool ship, bool overlay, const char* name) {
    const int index = g_count.load();
    if (index >= kMovers) throw std::runtime_error("no room for another Scaleform clip");
    if (cfg.beside.size() > kBesideMax) throw std::runtime_error("more than 4 clips beside " + cfg.clip);
    if (cfg.kept.size() > kBesideMax) throw std::runtime_error("more than 4 clips kept in place under " + cfg.clip);
    const std::uintptr_t movieVtable = VtableOf(mem, map, cfg.movieClass);
    const std::uintptr_t rootVtable = VtableOf(mem, map, cfg.rootClass);
    if (index > 0 && (movieVtable != g_movieVtable || rootVtable != g_rootVtable))
        throw std::runtime_error("the clips are of different Scaleform movies");
    const auto rect = reinterpret_cast<RectFn>(Slot(mem, map, movieVtable, slots.rect, cfg.movieClass + "'s visible frame"));
    const auto get = reinterpret_cast<GetFn>(Slot(mem, map, rootVtable, slots.get, cfg.rootClass + "'s GetVariable"));
    const auto set = reinterpret_cast<SetFn>(Slot(mem, map, rootVtable, slots.set, cfg.rootClass + "'s SetVariable"));
    if (!map.InCode(release)) throw std::runtime_error("the value release is not code");
    if (slots.valueType < 0 || slots.valueType % 4 != 0 || slots.valueNumber < slots.valueType + 4 || slots.valueNumber % 8 != 0 ||
        static_cast<std::size_t>(slots.valueNumber) + 16 > kValueBytes)
        throw std::runtime_error("a GFx::Value with its type at +" + std::to_string(slots.valueType) + " and its number at +" +
                                 std::to_string(slots.valueNumber) + " does not fit the backend's value");
    const std::uintptr_t menuVtable = VtableOf(mem, map, cfg.menu);
    const std::uintptr_t update = Slot(mem, map, menuVtable, slots.update, cfg.menu + "'s update");
    const std::uintptr_t capture = Slot(mem, map, movieVtable, slots.capture, cfg.movieClass + "'s capture");
    if (index > 0 && reinterpret_cast<std::uintptr_t>(g_get) != reinterpret_cast<std::uintptr_t>(get))
        throw std::runtime_error("the clips' movies read their variables through different code");

    // Every member is set afresh: an install that threw at a hook leaves its
    // slot uncounted, and the next install takes the same slot. The atomics are
    // only touched by the detours for counted movers, so they are still clear.
    Mover& m = g_movers[index];
    m.name = name;
    m.ship = ship;
    m.overlay = overlay;
    m.cfg = cfg;
    m.x = cfg.clip + ".x";
    m.y = cfg.clip + ".y";
    m.visible = cfg.clip + ".visible";
    m.alpha = cfg.clip + ".alpha";
    m.held = false;
    m.scaleX.clear();
    m.scaleY.clear();
    m.besideX.clear();
    m.besideY.clear();
    m.keptX.clear();
    m.keptY.clear();
    for (const std::string& s : cfg.kept) {
        m.keptX.push_back(s + ".x");
        m.keptY.push_back(s + ".y");
    }
    m.clipScaleX = cfg.clip + ".scaleX";
    m.clipScaleY = cfg.clip + ".scaleY";
    for (const std::string& s : cfg.scaledBy) {
        m.scaleX.push_back(s + ".scaleX");
        m.scaleY.push_back(s + ".scaleY");
    }
    for (const std::string& s : cfg.beside) {
        m.besideX.push_back(s + ".x");
        m.besideY.push_back(s + ".y");
    }
    m.menuVtable = menuVtable;
    m.update = update;
    if (index == 0) {
        g_movieVtable = movieVtable;
        g_rootVtable = rootVtable;
        g_rect = rect;
        g_get = get;
        g_set = set;
        g_release = reinterpret_cast<ReleaseFn>(release);
        g_typeAt = static_cast<std::size_t>(slots.valueType);
        g_numberAt = static_cast<std::size_t>(slots.valueNumber);
    }
    // The capture first: alone it moves nothing, as no movie is known.
    if (!g_captureHooked) {
        Hook(capture, reinterpret_cast<void*>(&CaptureDetour), &g_capture, "the movie's capture");
        g_captureHooked = true;
    }
    bool shared = false;
    for (int i = 0; i < index; ++i) shared = shared || g_movers[i].update == update;
    if (!shared) {
        g_updateAt[index] = update;
        Hook(update, reinterpret_cast<void*>(kDetours[index]), &g_updates[index], m.name);
    }
    // Counted last: the detours read only the movers counted.
    g_count.store(index + 1);
    log::Line("%s: %s's update at RVA 0x%llX%s and the movie's capture at RVA 0x%llX keep %s on the clean aim", m.name,
              cfg.menu.c_str(), static_cast<unsigned long long>(update - map.base), shared ? " (shared)" : "",
              static_cast<unsigned long long>(capture - map.base), cfg.clip.c_str());
}

}  // namespace uht::creation::ship_reticle
