// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "reticle.h"

#include <Windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <memory>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

#include <cameraunlock/logging/file_log.h>

#include "aim_hold.h"
#include "game_screen.h"
#include "hook.h"
#include "mem.h"
#include "props.h"
#include "reticle_find.h"
#include "state.h"
#include "view.h"

namespace uht::mtf::reticle {
namespace {

namespace log = ::cameraunlock::logging;

using TransformFn = void(__fastcall*)(void* self, void* edx);

// How much of the shooter's object the trace is looked for in.
constexpr std::uint32_t kShooterSpan = 0x4000;
// How long the last distance read is kept for frames whose trace is not this
// aim's, and how long the crosshair may go unbuilt before it is dropped (the
// sights lowered).
constexpr unsigned long long kHoldMs = 250, kUnbuiltMs = 250;
// How often the shooter's known trace is looked for again, so a point of its
// ray that was off the aim when it was found joins it.
constexpr unsigned long long kLookAgainMs = 1000;
// How far out the aim is projected when no distance is read: far enough that
// a first-person eye's offset from the aiming camera moves it under a pixel.
constexpr double kFarCm = 1e6;
constexpr std::uint32_t kLongestName = 64;
// How many sprites, and how many shooters, HUD units and builds of each other
// kind, are remembered before the memory is cleared (a load makes them anew).
constexpr std::size_t kMostSprites = 4096, kMostKept = 64;
// How long a crosshair build that finds its HUD's place unknown puts the
// crosshair out of place (aim_hold.h: tracking goes on, and the crosshair is
// left where the game draws it): past the gaps between frames, so it stays
// out while the crosshair is built and comes back soon after it is not.
constexpr std::uint64_t kUnplacedHoldMs = 250;
// How many parents up a sprite is looked at for a piece.
constexpr int kDeepestParent = 16;

struct State {
    const dti::Registry* reg = nullptr;
    std::string sprites;
    // [reticle] parts: the HUD unit's vtables (its class's and those under
    // it), the parts' vtables and size, and where a part keeps its position.
    std::set<std::uint32_t> partsUnitVtables;
    std::string partsUnitName;
    std::set<std::uint32_t> partVtables;
    std::uint32_t partSize = 0, partPos = 0;
    // Where each HUD unit seen keeps its parts.
    std::unordered_map<std::uintptr_t, std::uint32_t> partsAt;
    // Units already said to hold no parts.
    std::set<std::uintptr_t> saidNoParts;
    const dti::Class* shooter = nullptr;
    std::set<std::uint32_t> spriteVtables;
    std::uint32_t nameAt = 0, parentAt = 0;
    StringLayout string;
    // The sprite's position, which the transform is built from.
    Position position;
    Cockpit cockpit;
    bool easedAnchor = false;
    // [reticle] sprites: the byte that says how the cockpit's canvas is fitted to the screen, and the fit said last.
    CanvasFit fit;
    std::optional<bool> fitSaid;
    // [reticle] sprites: how a cockpit lays its canvas over a split screen's panel; nothing when it was not found.
    std::optional<SplitFit> splitFit;
    // Each cockpit's player, read off it and checked to be a live shooter, and when.
    struct CockpitOwner {
        std::uintptr_t player = 0;
        unsigned long long at = 0;
    };
    std::unordered_map<std::uintptr_t, CockpitOwner> owners;
    CrosshairBuilds builds{kMostKept, kHoldMs};
    bool saidNoOwner = false, saidCockpitPlayer = false, saidUnowned = false;
    // Where this frame's HUD lies on the screen.
    rendering::DrawnPicture drawn;
    rendering::HudSpace space;
    // The cockpit's modes seen while a piece was moved, each said once.
    std::set<std::uint8_t> modesSaid;
    std::set<std::string> saidUnder;
    std::unique_ptr<state::Singletons> singletons;

    std::mutex lock;
    // Each sprite seen: the name object it had and whether that names a piece.
    struct Seen {
        std::uint32_t name = 0;
        bool piece = false;
    };
    std::unordered_map<std::uintptr_t, Seen> seen;
    // One local player's crosshair.
    struct Aim {
        // This frame's move, worked out once for all the pieces.
        std::uint64_t serial = 0;
        std::optional<Move> move;
        // The shooter the trace was read from last.
        std::uintptr_t shooterObject = 0;
        // The last distance read, when, and when a piece was last built.
        std::optional<double> held;
        unsigned long long heldAt = 0, builtAt = 0, lookedAt = 0;
        std::string said;
        // Why the HUD's place is not known (the crosshair's hold), or empty.
        std::string unsettled;
        // In a split screen's panel: the cockpit's map of the panel onto its canvas, and the panel, screen and K said last.
        std::optional<SplitCanvas> split;
        std::optional<std::array<double, 5>> splitSaid;
    };
    std::array<Aim, uht::view::Trackers::kMaxPlayers> aims;
    // The trace in each shooter.
    std::unordered_map<std::uintptr_t, Trace> traces;
    bool saidHeld = false;
    // [players]: the class of the player a parts unit belongs to, and where it
    // points to that player once found (0 before).
    const dti::Class* owner = nullptr;
    std::uint32_t ownerAt = 0;
    // [reticle] hit: where in every shooter the hit is, in place of a trace.
    std::optional<std::uint32_t> hitField;
    std::string noShooter;
    // WatchShown: the sprites' field read as each piece is built, and what
    // each piece read when it was last built.
    std::optional<std::uint32_t> shownAt;
    std::unordered_map<std::uintptr_t, ShownRead> shown;
};
using Aim = State::Aim;
State* g = nullptr;
TransformFn g_transform = nullptr;
TransformFn g_buildParts = nullptr;
TransformFn g_cockpitUpdate = nullptr;
// The cockpit whose crosshair update is running on this thread.
thread_local std::uintptr_t t_cockpit = 0;

using mem::ReadF;
using mem::ReadU32;

// Said once until what is said changes: the move is worked out every frame.
void Say(Aim& a, const char* what) {
    if (a.said == what) return;
    a.said = what;
    const auto player = &a - g->aims.data();
    if (player > 0) log::Line("player %d: reticle: %s", static_cast<int>(player) + 1, what);
    else log::Line("reticle: %s", what);
}

// The text of a sprite's name object, empty when it has none or it cannot be read.
std::string NameText(std::uint32_t name) {
    std::uint32_t length = 0;
    if (!name || !ReadU32(name + g->string.length, length) || length >= kLongestName) return {};
    char text[kLongestName] = {};
    for (std::uint32_t i = 0; i < length; i += 4) {
        std::uint32_t v = 0;
        if (!ReadU32(name + g->string.text + i, v)) return {};
        std::memcpy(text + i, &v, std::min<std::uint32_t>(4, kLongestName - i));
    }
    return std::string(text, length);
}

std::string NameOf(std::uintptr_t s) {
    std::uint32_t name = 0;
    return ReadU32(s + g->nameAt, name) ? NameText(name) : std::string();
}

// Whether the sprite at `s` is a piece of the crosshair: a cSprite named the
// profile's `sprites`, or that and digits.
bool IsPiece(std::uintptr_t s) {
    std::uint32_t vt = 0, name = 0;
    if (!ReadU32(s, vt) || !g->spriteVtables.count(vt) || !ReadU32(s + g->nameAt, name)) return false;
    auto it = g->seen.find(s);
    if (it != g->seen.end() && it->second.name == name) return it->second.piece;
    if (g->seen.size() > kMostSprites) g->seen.clear();
    const std::string n = NameText(name);
    const bool piece = n.size() >= g->sprites.size() && n.compare(0, g->sprites.size(), g->sprites) == 0 &&
                       n.find_first_not_of("0123456789", g->sprites.size()) == std::string::npos;
    g->seen[s] = {name, piece};
    return piece;
}

// The nearest parent of the sprite at `s` that is a piece, or 0: the sprite is
// then built on that piece's moved matrix and moves with it.
std::uintptr_t PieceAbove(std::uintptr_t s) {
    std::uint32_t p = 0;
    for (int i = 0; i < kDeepestParent && ReadU32(s + g->parentAt, p) && p; ++i, s = p)
        if (IsPiece(p)) return p;
    return 0;
}

const char* ClassOf(std::uintptr_t u) {
    const dti::Class* cls = g->reg->OfObject(u);
    return cls ? cls->name.c_str() : "shooter";
}

// How far the shot travels this frame, from the trace of the shooter who aims
// with this camera: the one it was read from last while that one is alive and
// its trace is this aim's. Otherwise, and only when no distance is held, the
// trace is looked for in every live shooter (the other player, played by the
// game or a partner, aims elsewhere), so a frame or two whose trace is not
// this aim's keeps the last distance and does not go looking in the other.
std::optional<double> DistanceFor(Aim& a, const view::Frame& f, const std::vector<std::uintptr_t>& shooters, bool holding, unsigned long long now) {
    if (g->hitField) {
        // The named hit of the shooter aiming with this camera: the one that lies on this aim.
        for (std::uintptr_t u : shooters) {
            V3 hit;
            if (!OnAim(u + *g->hitField, f.cleanEye, f.cleanTarget, hit)) continue;
            if (u != a.shooterObject) {
                a.shooterObject = u;
                log::Line("reticle: the shot's hit is the %s at 0x%08X's, %.0f cm ahead", ClassOf(u), static_cast<unsigned>(u),
                          Length(hit - f.cleanEye));
            }
            return Length(hit - f.cleanEye);
        }
        return std::nullopt;
    }
    const bool live = std::find(shooters.begin(), shooters.end(), a.shooterObject) != shooters.end();
    const auto known = live ? g->traces.find(a.shooterObject) : g->traces.end();
    if (known != g->traces.end()) {
        if (now - a.lookedAt >= kLookAgainMs) {
            a.lookedAt = now;
            const auto t = FindTrace(a.shooterObject, kShooterSpan, f.cleanEye, f.cleanTarget);
            if (t && t->from == known->second.from && Merge(known->second, *t))
                log::Line("reticle: the shot's trace in the %s now has %zu points on its ray", ClassOf(a.shooterObject), known->second.ray.size());
        }
        if (const auto d = HitDistance(a.shooterObject, known->second, f.cleanEye, f.cleanTarget)) return d;
        if (holding) return std::nullopt;
    }
    for (std::uintptr_t u : shooters) {
        auto t = FindTrace(u, kShooterSpan, f.cleanEye, f.cleanTarget);
        if (!t) continue;
        if (g->traces.size() >= kMostKept) g->traces.clear();
        auto [it, fresh] = g->traces.try_emplace(u);
        // The same trace found again keeps what was learnt of its ends.
        if (fresh || it->second.from != t->from) {
            log::Line("reticle: the shot's trace is cast from +0x%X in the %s, %zu points on its ray up to +0x%X", t->from, ClassOf(u), t->ray.size(),
                      t->ray.back().at);
            it->second = std::move(*t);
        } else if (Merge(it->second, *t)) {
            log::Line("reticle: the shot's trace in the %s now has %zu points on its ray", ClassOf(u), it->second.ray.size());
        }
        if (const auto d = HitDistance(u, it->second, f.cleanEye, f.cleanTarget)) {
            a.shooterObject = u;
            return d;
        }
    }
    return std::nullopt;
}

// Where the crosshair moves to this frame, from the canvas's centre: the
// point on the clean aim as far out as the shot travels, as the drawn view
// shows it. The distance read last is held for up to kHoldMs while the
// crosshair is built every frame, so a frame whose trace is not this aim's
// does not drop the crosshair onto the far aim.
std::optional<Move> MoveFor(Aim& a, const view::Frame& f, unsigned long long now) {
    if (!f.posed) return std::nullopt;
    const std::vector<std::uintptr_t> shooters = g->singletons->LiveUnits(*g->shooter);
    if (shooters.empty()) {
        a.held.reset();
        Say(a, g->noShooter.c_str());
        return std::nullopt;
    }
    const bool holding = a.held && now - a.heldAt <= kHoldMs;
    if (const auto d = DistanceFor(a, f, shooters, holding, now)) {
        a.held = d;
        a.heldAt = now;
    } else if (holding) {
        if (!g->saidHeld) {
            g->saidHeld = true;
            log::Line("reticle: no distance was read on a frame, so the crosshair keeps the one read last (for up to %llu ms; said once)", kHoldMs);
        }
    } else {
        a.held.reset();
    }
    // With no distance the crosshair goes where the clean aim points far off:
    // off the shot by the eye's offset over the distance, where the game's own
    // place (the canvas's centre) is off by the whole head turn.
    const bool farAim = !a.held;
    const V3 hit = f.cleanEye + Normal(f.cleanTarget - f.cleanEye) * a.held.value_or(kFarCm);
    const auto ndc = ProjectNdc(hit, f.eye, f.target, f.up, f.fovY, f.aspect);
    if (!ndc) {
        Say(a, "the hit is not ahead of the view, so the crosshair stays where the game puts it");
        return std::nullopt;
    }
    if (std::fabs(ndc->x) > 1 || std::fabs(ndc->y) > 1) {
        const char* off = "the hit is off the screen, so the crosshair stays where the game puts it";
        if (a.said != off)
            log::Line("reticle: the hit falls at (%.2f, %.2f) across the picture, %.0f cm ahead, %.1f deg high at aspect %.3f", ndc->x, ndc->y,
                      Length(hit - f.eye), f.fovY, f.aspect);
        Say(a, off);
        return std::nullopt;
    }
    Say(a, farAim ? "no shooter's trace is on the aim, so the crosshair goes on the aim far off" : "the crosshair follows the shot");
    return a.split ? a.split->At(*ndc) : HudMove(*ndc, g->drawn, g->space);
}

// A split screen's panel: the cockpit at `cockpit` lays its canvas over the
// player's viewport by SplitFit's mapping, read off the game each frame. Why
// it cannot be, or empty.
std::string PlaceSplit(Aim& a, const view::Frame& f, std::uintptr_t cockpit, std::uint32_t settings, bool fitHeight) {
    const SplitFit& fit = *g->splitFit;
    std::uint32_t screenObject = 0, sw = 0, sh = 0;
    if (!ReadU32(fit.screen, screenObject) || !screenObject || !ReadU32(screenObject + fit.screenW, sw) ||
        !ReadU32(screenObject + fit.screenH, sh) || static_cast<std::int32_t>(sw) <= 0 || static_cast<std::int32_t>(sh) <= 0)
        return "in a split screen, the game's screen size does not read";
    if (!(f.panelW > 0) || !(f.panelH > 0)) return "in a split screen, the player's viewport has no size read";
    const double w = static_cast<std::int32_t>(sw), h = static_cast<std::int32_t>(sh);
    if (f.panelW > w + 1 || f.panelH > h + 1) return "in a split screen, the player's viewport is larger than the game's screen";
    std::uint32_t on = 0, off = 0, side = 0;
    if (!ReadU32(settings + fit.layoutOn, on) || !ReadU32(settings + fit.layoutOff, off) || !ReadU32(cockpit + fit.side, side))
        return "in a split screen, the bytes that pick how the cockpit lays its canvas over the panel do not read";
    const double k = SplitScale(fit, fitHeight, (on & 0xFF) != 0, (off & 0xFF) != 0, (side & 0xFF) != 0, w, h);
    const std::array<double, 5> said{f.panelW, f.panelH, w, h, k};
    if (a.splitSaid != said) {
        a.splitSaid = said;
        const auto player = &a - g->aims.data();
        log::Line("%sreticle: in a split screen, the cockpit lays its canvas over a %.0fx%.0f viewport of a %.0fx%.0f screen with its width "
                  "scaled by %.6f",
                  player > 0 ? ("player " + std::to_string(player + 1) + ": ").c_str() : "", f.panelW, f.panelH, w, h, k);
    }
    a.split = SplitMap(k, w, h, f.panelW, f.panelH);
    return {};
}

// Where the crosshair's HUD lies on the screen this frame, into g->drawn and
// g->space (in a split screen's panel, into a.split); why that is not known, or empty. Read on every frame, posed or
// not, so a hold it puts on is let go once it is known again. `build` is what
// the sprite is laid out by (CrosshairBuilds::Read); empty for a HUD of parts.
std::string Place(Aim& a, const view::Frame& f, const BuildRead& build, double& w, double& h) {
    a.split.reset();
    if (!screen::GameWindowSize(w, h)) return "the game window's size does not read";
    if (!g->partsUnitName.empty()) {
        // A split screen's panel is placed on by the game's own map (PanelPicture).
        if (f.panel) {
            g->space = PartsSpace();
            g->drawn = PanelPicture();
            return {};
        }
        if (!PartsUnsettled(f.aspect, w, h).empty())
            return "the HUD, the picture and the window are not one shape, and how the HUD is laid over the window then is not known";
        g->space = PartsSpace();
    } else {
        std::uint32_t settings = 0, flag = 0;
        const bool settingsRead = ReadU32(g->fit.settings, settings) && settings && ReadU32(settings + g->fit.flag, flag);
        const SpritePlan plan = PlanSprites(f.aspect, w, h, settingsRead, build.split, g->splitFit.has_value());
        if (plan.fit == SpriteFit::kUnknown) return plan.why;
        if (plan.fit == SpriteFit::kSplit) return PlaceSplit(a, f, build.anchor.cockpit, settings, (flag & 0xFF) != 0);
        const bool fitHeight = (flag & 0xFF) != 0;
        if (g->fitSaid != fitHeight) {
            g->fitSaid = fitHeight;
            log::Line("reticle: the cockpit's canvas is fitted to the screen by its %s", fitHeight ? "height" : "width");
        }
        g->space = SpriteSpace(fitHeight);
    }
    g->drawn = rendering::FullPicture(w, h);
    return {};
}

// The crosshair is out of place (aim_hold.h) while it is built and where its
// HUD lies is not known. The sizes are said once as a spell of it starts.
void HoldFor(Aim& a, const std::string& why, double w, double h, double aspect) {
    if (!why.empty()) {
        if (why != a.unsettled) {
            const auto player = &a - g->aims.data();
            log::Line("%sreticle: %s (the window %.0fx%.0f, the picture %.3f:1)", player > 0 ? ("player " + std::to_string(player + 1) + ": ").c_str() : "",
                      why.c_str(), w, h, aspect);
        }
        hold::HoldBriefly("crosshair", why, kUnplacedHoldMs);
    }
    a.unsettled = why;
}

// This frame's move of the crosshair in the view `f`, player `player`'s (0 for
// player one), worked out once for all the pieces (under the lock). `build`
// as Place takes it.
std::optional<Move> FrameMove(std::size_t player, const view::Frame& f, const BuildRead& build) {
    Aim& a = g->aims.at(player);
    const unsigned long long now = GetTickCount64();
    if (now - a.builtAt > kUnbuiltMs) {
        // Worked out again without it, even within the same frame.
        a.held.reset();
        a.serial = 0;
    }
    a.builtAt = now;
    if (f.serial != a.serial) {
        a.serial = f.serial;
        double w = 0, h = 0;
        const std::string why = Place(a, f, build, w, h);
        HoldFor(a, why, w, h, f.aspect);
        a.move = why.empty() ? MoveFor(a, f, now) : std::nullopt;
    }
    return a.move;
}

// The live player the parts unit at `u` belongs to, by the one pointer to a
// live player it holds (Resident Evil 6's uIdScope: +0x20C, read by its update
// at BH6.exe 0x9EFB3B; read 2026-12-06). That offset is taken from the first
// unit that holds exactly one, and kept. 0 when it holds none.
std::uintptr_t OwnerOf(std::uintptr_t u) {
    const std::vector<std::uintptr_t> live = g->singletons->LiveUnits(*g->owner);
    const auto isLive = [&](std::uint32_t p) { return p && std::find(live.begin(), live.end(), p) != live.end(); };
    std::uint32_t p = 0;
    if (g->ownerAt) return ReadU32(u + g->ownerAt, p) && isLive(p) ? p : 0;
    const dti::Class* cls = g->reg->OfObject(u);
    std::vector<std::uint32_t> at;
    for (std::uint32_t off = 4; cls && off + 4 <= cls->size; off += 4)
        if (ReadU32(u + off, p) && isLive(p)) at.push_back(off);
    if (at.size() != 1) {
        if (!g->saidNoOwner) {
            g->saidNoOwner = true;
            log::Line("reticle: a %s points to live players in %zu places, not one, so whose it is is not known and it stays where the game puts "
                      "it while more than one player's view is drawn (said once)",
                      g->partsUnitName.c_str(), at.size());
        }
        return 0;
    }
    g->ownerAt = at.front();
    log::Line("reticle: a %s points to its player at +0x%X", g->partsUnitName.c_str(), g->ownerAt);
    return ReadU32(u + g->ownerAt, p) ? p : 0;
}

// The move of the parts unit at `u` this frame: by the one view drawn, or
// while several players' are, by the view of the player the unit belongs to.
std::optional<Move> PartsMove(std::uintptr_t u) {
    const std::vector<view::Frame> frames = view::LastFrames();
    std::vector<std::size_t> drawn;
    for (std::size_t i = 0; i < frames.size(); ++i)
        if (frames[i].drawn) drawn.push_back(i);
    if (drawn.size() < 2 || !g->owner) {
        const std::size_t i = drawn.size() == 1 ? drawn.front() : 0;
        return FrameMove(i, frames[i], {});
    }
    const std::uintptr_t owner = OwnerOf(u);
    for (const std::size_t i : drawn)
        if (owner && frames[i].player == owner) return FrameMove(i, frames[i], {});
    return std::nullopt;
}

// The live shooter the cockpit at `c` draws for: the player it keeps at
// SplitFit's +player, checked against the live shooters once every kHoldMs
// (under the lock). 0 when that is not one.
std::uintptr_t CockpitPlayer(std::uintptr_t c) {
    if (!g->splitFit) return 0;
    const unsigned long long now = GetTickCount64();
    MakeRoom(g->owners, c, kMostKept, now, kHoldMs);
    State::CockpitOwner& o = g->owners[c];
    std::uint32_t p = 0;
    if (!ReadU32(c + g->splitFit->player, p)) p = 0;
    if (o.player == p && p && now - o.at <= kHoldMs) return p;
    const std::vector<std::uintptr_t> live = p ? g->singletons->LiveUnits(*g->shooter) : std::vector<std::uintptr_t>{};
    o.player = std::find(live.begin(), live.end(), p) != live.end() ? p : 0;
    o.at = now;
    if (!o.player && !g->saidCockpitPlayer) {
        g->saidCockpitPlayer = true;
        log::Line("reticle: a cockpit's +0x%X holds no live %s, so whose crosshair it builds is not known (said once)", g->splitFit->player,
                  g->shooter->name.c_str());
    }
    return o.player;
}

// The player whose view this crosshair sprite is moved by, from the cockpit
// building it while more than one player's view is drawn; nothing when that
// is not known (under the lock).
std::optional<std::size_t> FramePlayer(const std::vector<view::Frame>& frames, std::uintptr_t owner) {
    std::vector<SeatSeen> seats;
    for (const view::Frame& f : frames) seats.push_back({f.drawn, f.player});
    const std::optional<std::size_t> player = SpritePlayer(seats, owner);
    if (!player && !g->saidUnowned) {
        g->saidUnowned = true;
        log::Line("reticle: a crosshair sprite was built with more than one player's view drawn and no cockpit of theirs building it, so the "
                  "crosshair is left where the game draws it while it is (said once)");
    }
    return player;
}

void __fastcall Transform(void* self, void* edx) {
    const auto s = reinterpret_cast<std::uintptr_t>(self);
    std::optional<Move> move;
    std::optional<SplitCanvas> rest;
    {
        std::lock_guard<std::mutex> lock(g->lock);
        if (IsPiece(s)) {
            const unsigned long long now = GetTickCount64();
            const std::vector<view::Frame> frames = view::LastFrames();
            const std::size_t drawnViews = static_cast<std::size_t>(std::count_if(frames.begin(), frames.end(), [](const view::Frame& f) { return f.drawn; }));
            const BuildRead build = g->builds.Read(s, t_cockpit, now, drawnViews, g->fit.split, g->cockpit);
            const std::uintptr_t owner = build.anchor.cockpit ? CockpitPlayer(build.anchor.cockpit) : 0;
            std::uint32_t v = 0;
            if (g->shownAt && ReadU32(s + *g->shownAt, v)) {
                MakeRoom(g->shown, s, kMostKept, now, kUnbuiltMs);
                g->shown[s] = {now, (v & 0xFF) != 0, owner};
            }
            if (const std::uintptr_t above = PieceAbove(s)) {
                const std::string name = NameOf(s);
                if (g->saidUnder.size() < kMostKept && g->saidUnder.insert(name).second)
                    log::Line("reticle: crosshair sprite '%s' is built on '%s''s matrix, so it is left to move with that one (said once a sprite)",
                              name.c_str(), NameOf(above).c_str());
            } else if (const std::optional<std::size_t> player = FramePlayer(frames, owner)) {
                move = FrameMove(*player, frames.at(*player), build);
                rest = g->aims.at(*player).split;
            } else {
                hold::HoldBriefly("crosshair", "whose view the crosshair is drawn in is not known", kUnplacedHoldMs);
            }
            // The cockpit placed the sprite from its own projection of the aim through the head-posed view, eased:
            // that is taken back out, so the sprite is moved from the canvas's centre as in the other modes.
            if (move && g->easedAnchor) {
                const BuilderRead& b = build.anchor;
                move = BuiltMove(*move, g->cockpit, b, rest);
                if (!move)
                    hold::HoldBriefly("crosshair",
                                      b.cockpit ? "the cockpit that built the crosshair does not read, so where it anchored it is not known"
                                                : "no cockpit built the crosshair lately, so where it anchored it is not known",
                                      kUnplacedHoldMs);
                if (b.mode && g->modesSaid.insert(*b.mode).second)
                    log::Line("reticle: the cockpit lays its crosshair out in mode %u, %s (said once a mode)", *b.mode,
                              g->cockpit.Projects(*b.mode) ? "from its own eased projection of the aim, which the move takes back out"
                                                           : "from the canvas's centre");
            }
        }
    }
    float x = 0, y = 0;
    if (!move || !ReadF(s + g->position.x, x) || !ReadF(s + g->position.y, y)) {
        g_transform(self, edx);
        return;
    }
    auto* px = reinterpret_cast<float*>(s + g->position.x);
    auto* py = reinterpret_cast<float*>(s + g->position.y);
    const float mx = static_cast<float>(x + move->x), my = static_cast<float>(y + move->y);
    *px = mx;
    *py = my;
    g_transform(self, edx);
    // The HUD's own position back, unless the build wrote one of its own.
    if (*px == mx) *px = x;
    if (*py == my) *py = y;
}

// The parts of the HUD unit at `u`: the first, and how many (0 when it holds none yet).
int PartsOf(std::uintptr_t u, std::uintptr_t& first) {
    std::uint32_t p = 0, vt = 0;
    const auto at = g->partsAt.find(u);
    if (at == g->partsAt.end() || !ReadU32(u + at->second, p) || !ReadU32(p, vt) || !g->partVtables.count(vt)) {
        const dti::Class* cls = g->reg->OfObject(u);
        const auto off = cls ? FindParts(u, cls->size, g->partVtables) : std::nullopt;
        if (g->partsAt.size() > kMostKept) g->partsAt.clear();
        // Looked for again on its next build: its parts may not be made yet.
        if (!off || !ReadU32(u + *off, p)) {
            g->partsAt.erase(u);
            if (g->saidNoParts.size() > kMostKept) g->saidNoParts.clear();
            if (g->saidNoParts.insert(u).second)
                log::Line("reticle: the %s at 0x%08X holds no cIdParts yet, so its crosshair stays where the game puts it", g->partsUnitName.c_str(),
                          static_cast<unsigned>(u));
            return 0;
        }
        g->partsAt[u] = *off;
        log::Line("reticle: a %s keeps its parts at +0x%X", g->partsUnitName.c_str(), *off);
    }
    first = p;
    return CountParts(p, g->partSize, g->partVtables);
}

// The engine building a HUD unit's part matrices: for the crosshair's unit,
// each part's position moved by where the shot's hit falls while the matrices
// are built from it, and the HUD's position back after.
void __fastcall BuildParts(void* self, void* edx) {
    const auto u = reinterpret_cast<std::uintptr_t>(self);
    struct Put {
        float* p;
        float x, y, mx, my;
    };
    Put puts[kMostParts];
    int n = 0;
    {
        std::lock_guard<std::mutex> lock(g->lock);
        std::uint32_t vt = 0;
        if (ReadU32(u, vt) && g->partsUnitVtables.count(vt)) {
            if (const std::optional<Move> move = PartsMove(u)) {
                std::uintptr_t first = 0;
                const int parts = PartsOf(u, first);
                for (int i = 0; i < parts; ++i) {
                    const std::uintptr_t pos = first + i * g->partSize + g->partPos;
                    float x = 0, y = 0;
                    if (!ReadF(pos, x) || !ReadF(pos + 4, y)) continue;
                    const auto moved = Moved(x, y, *move);
                    if (!moved) continue;
                    auto* p = reinterpret_cast<float*>(pos);
                    p[0] = moved->first;
                    p[1] = moved->second;
                    puts[n++] = {p, x, y, moved->first, moved->second};
                }
            }
        }
    }
    g_buildParts(self, edx);
    // The HUD's own position back, unless the build wrote one of its own.
    for (int i = 0; i < n; ++i) {
        if (puts[i].p[0] == puts[i].mx) puts[i].p[0] = puts[i].x;
        if (puts[i].p[1] == puts[i].my) puts[i].p[1] = puts[i].y;
    }
}

// The cockpit's crosshair update, run with the cockpit known to the sprite transform.
void __fastcall CockpitUpdate(void* self, void* edx) {
    const std::uintptr_t outer = t_cockpit;
    t_cockpit = reinterpret_cast<std::uintptr_t>(self);
    {
        std::lock_guard<std::mutex> lock(g->lock);
        g->builds.Ran(t_cockpit, GetTickCount64());
    }
    g_cockpitUpdate(self, edx);
    t_cockpit = outer;
}

// The parts the HUD unit `section.parts` lays its crosshair out with, moved
// while the engine builds their matrices.
void InstallParts(const image::Image& img, const dti::Registry& reg, const profile::Reticle& section) {
    const dti::Class* unit = reg.Named(section.parts);
    if (!unit) throw std::runtime_error("[reticle] parts: the game has no class " + section.parts);
    if (!g->singletons->IsUnit(*unit)) throw std::runtime_error("[reticle] parts: " + section.parts + " is not a unit");
    g->partsUnitName = section.parts;
    g->partsUnitVtables = reg.VtablesUnder(*unit);
    if (g->partsUnitVtables.empty()) throw std::runtime_error("[reticle] parts: " + section.parts + " has no vtable");
    const dti::Class* part = reg.Named("cIdParts");
    if (!part) throw std::runtime_error("[reticle] parts needs cIdParts in the registry");
    const auto pos = props::Find(img, reg, *part, "mPos");
    const auto disp = props::Find(img, reg, *part, "mIsDisp");
    if (!pos || !disp) throw std::runtime_error("[reticle] parts needs cIdParts.mPos and cIdParts.mIsDisp");
    // Fields the object holds: one read through an accessor registers +0x0, its vtable.
    if (pos->offset == 0 || disp->offset == 0)
        throw std::runtime_error("[reticle] parts: cIdParts.mPos or mIsDisp is read through an accessor, not held");
    g->partPos = pos->offset;
    // The parts lie one after another a cIdParts apart, so only classes that size are parts.
    for (const auto& [dti, c] : reg.All())
        if (reg.DerivesFrom(dti, part->dti) && c.size == part->size)
            for (std::uintptr_t vt : c.vtables) g->partVtables.insert(static_cast<std::uint32_t>(vt));
    if (g->partVtables.empty()) throw std::runtime_error("cIdParts has no vtable");
    g->partSize = part->size;
    if (g->partSize < g->partPos + 8) throw std::runtime_error("cIdParts's size in the registry is too small to hold its position");
    const std::uintptr_t build = FindPartsBuild(img, disp->offset);
    Hook(img, build, reinterpret_cast<void*>(&BuildParts), reinterpret_cast<void**>(&g_buildParts), "the parts' matrix build");
    log::Line("reticle: the crosshair is the cIdParts (0x%X bytes, position at +0x%X, type 0x%X) of each %s, moved at the parts' matrix "
              "build %s; the shot's distance from the %s",
              g->partSize, g->partPos, pos->code, section.parts.c_str(), img.Name(build).c_str(), section.shooter.c_str());
}

}  // namespace

void Install(const image::Image& img, const dti::Registry& reg, const profile::Reticle& section, const std::string& owner) {
    g = new State();
    g->reg = &reg;
    g->sprites = section.sprites;
    g->shooter = reg.Named(section.shooter);
    if (!g->shooter) throw std::runtime_error("[reticle] shooter: the game has no class " + section.shooter);
    g->singletons = std::make_unique<state::Singletons>(img, reg);
    if (!g->singletons->IsUnit(*g->shooter)) throw std::runtime_error("[reticle] shooter: " + section.shooter + " is not a unit");
    g->noShooter = "no " + g->shooter->name + " is alive, so the crosshair stays where the game puts it";
    if (!section.hit.empty()) {
        const auto field = props::Find(img, reg, *g->shooter, section.hit);
        if (!field) throw std::runtime_error("[reticle] hit: " + section.shooter + " registers no field " + section.hit);
        // A vector held in the object; a field read through an accessor registers offset 0.
        if (field->type != props::Type::Vector3 || field->offset == 0)
            throw std::runtime_error("[reticle] hit: " + section.shooter + "." + section.hit + " is not a vector the object holds");
        g->hitField = field->offset;
        log::Line("reticle: the shot's hit is the %s's %s, at +0x%X", section.shooter.c_str(), section.hit.c_str(), field->offset);
    }
    if (!section.parts.empty()) {
        if (!owner.empty()) {
            g->owner = reg.Named(owner);
            if (!g->owner) throw std::runtime_error("[players]: the game has no class " + owner);
        }
        InstallParts(img, reg, section);
        return;
    }
    const dti::Class* sprite = reg.Named("cSprite");
    if (!sprite) throw std::runtime_error("[reticle] needs cSprite in the registry");
    const auto name = props::Find(img, reg, *sprite, "mName");
    if (!name) throw std::runtime_error("[reticle] needs cSprite.mName");
    g->nameAt = name->offset;
    g->string = FindStringLayout(img);
    g->spriteVtables = reg.VtablesUnder(*sprite);
    if (g->spriteVtables.empty()) throw std::runtime_error("cSprite has no vtable");
    const std::uintptr_t transform = FindTransform(img);
    g->parentAt = FindParentAt(img, transform);
    g->position = FindPosition(img, transform);
    g->cockpit = FindCockpit(img);
    g->fit = FindCanvasFit(img, g->cockpit.update);
    // Only a split screen's crosshair needs it, so a miss holds only that one.
    try {
        g->splitFit = FindSplitFit(img, g->cockpit.update, g->fit.split);
    } catch (const std::runtime_error& e) {
        log::Line("reticle: %s, so a split screen's crosshair is left where the game draws it", e.what());
    }
    g->easedAnchor = section.easedAnchor;
    // Hooked whether or not its anchor is taken out: it is where the cockpit, and its split dword, are seen. Before the
    // transform, so a sprite's first builds find the cockpit that ran.
    Hook(img, g->cockpit.update, reinterpret_cast<void*>(&CockpitUpdate), reinterpret_cast<void**>(&g_cockpitUpdate), "the cockpit's crosshair update");
    Hook(img, transform, reinterpret_cast<void*>(&Transform), reinterpret_cast<void**>(&g_transform), "the sprite transform");
    log::Line("reticle: the crosshair is the cSprites named %s, moved at the sprite transform %s; the shot's trace in the %s (cSprite.mName +0x%X, "
              "parent +0x%X, position +0x%X, +0x%X; the name's length +0x%X and text +0x%X)",
              section.sprites.c_str(), img.Name(transform).c_str(), section.shooter.c_str(), g->nameAt, g->parentAt, g->position.x, g->position.y,
              g->string.length, g->string.text);
    log::Line("reticle: the cockpit's canvas is fitted to the screen as the byte at +0x%X of the object at %s says, while the cockpit's "
              "dword at +0x%X is 0",
              g->fit.flag, img.Name(g->fit.settings).c_str(), g->fit.split);
    if (const auto& sf = g->splitFit)
        log::Line("reticle: in a split screen, where that dword is not 0, the cockpit of the player at its +0x%X lays its canvas over that "
                  "player's viewport against the screen size at +0x%X, +0x%X of the object at %s, its width scaled by the screen's shape over "
                  "16:9 while that object's bytes +0x%X and +0x%X are set and clear, else by %.6f or %.6f as the cockpit's byte +0x%X is "
                  "clear or set",
                  sf->player, sf->screenW, sf->screenH, img.Name(sf->screen).c_str(), sf->layoutOn, sf->layoutOff, sf->sideClear, sf->sideSet,
                  sf->side);
    if (!section.easedAnchor) return;
    std::string modes;
    for (std::uint8_t m = 0; m < 8; ++m)
        if (g->cockpit.Projects(m)) modes += (modes.empty() ? "" : ", ") + std::to_string(m);
    log::Line("reticle: the cockpit's crosshair update %s lays it out from the anchor at +0x%X, +0x%X in modes %s (mode at +0x%X)",
              img.Name(g->cockpit.update).c_str(), g->cockpit.anchorX, g->cockpit.anchorY, modes.c_str(), g->cockpit.mode);
}

void WatchShown(const image::Image& img, const dti::Registry& reg, const std::string& field) {
    if (!g || g->sprites.empty()) throw std::runtime_error("an [ads] path on the crosshair needs a [reticle] with sprites");
    const dti::Class* sprite = reg.Named("cSprite");
    const auto f = sprite ? props::Find(img, reg, *sprite, field) : std::nullopt;
    if (!f) throw std::runtime_error("[ads]: cSprite registers no field " + field);
    // A flag the object holds; a field read through an accessor registers offset 0.
    if (f->type != props::Type::Bool || f->offset == 0) throw std::runtime_error("[ads]: cSprite." + field + " is not a flag the sprite holds");
    std::lock_guard<std::mutex> lock(g->lock);
    g->shownAt = f->offset;
    log::Line("reticle: the crosshair's sprites' %s (+0x%X) says when the sights are up", field.c_str(), f->offset);
}

std::optional<bool> Shown(std::uintptr_t player) {
    if (!g) return std::nullopt;
    std::lock_guard<std::mutex> lock(g->lock);
    std::vector<ShownRead> reads;
    for (const auto& [sprite, r] : g->shown) reads.push_back(r);
    return ShownAmong(reads, GetTickCount64(), kUnbuiltMs, player);
}

}  // namespace uht::mtf::reticle
