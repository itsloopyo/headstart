// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <cameraunlock/rendering/hud_frame.h>

#include "image.h"
#include "mtf_math.h"

// What the reticle needs found in the game and worked out each frame, with
// no hook in it.
namespace uht::mtf::reticle {

namespace rendering = ::cameraunlock::rendering;

// The engine's call that builds a sprite's transform from its position. The
// HUD writes a crosshair sprite's position, z last, and then makes two calls
// on it, the second this one: with the sprite in esi, a byte flag in it
// cleared and its z stored, it calls one function on the sprite and then the
// transform on it
// (Resident Evil 5's cockpit, re5dx9.exe, read 2026-11-06: the flag at +0x80,
// z at +0x58). Only a call whose transform reads its position (FindPosition)
// up to that z counts. Throws when the image holds no such code or holds it
// naming two different calls.
std::uintptr_t FindTransform(const image::Image& img);

// Where a sprite keeps its parent, read off the start of `transform`: it
// builds the parent's transform first and puts its own on the parent's
// matrix, so a sprite under a moved one moves with it: it loads the parent
// off the sprite in esi and, when there is one, calls the transform on it
// (re5dx9.exe's sprite transform, read 2026-11-15: the parent at +0x144).
// Throws when the first kParentSpan bytes hold no such call.
inline constexpr std::uintptr_t kParentSpan = 0x40;
std::uint32_t FindParentAt(const image::Image& img, std::uintptr_t transform);

// Where a sprite keeps its position, read off `transform`: the first three
// floats it loads off the sprite (movss xmm, [this+d]) are the x, y and z it
// builds the transform from, at d, d + 4 and d + 8 (re5dx9.exe's sprite
// transform 0xCD8160, read 2026-11-24: +0x50, +0x54, +0x58, loaded right
// after the parent's transform is built). Throws when the first
// kPositionSpan bytes hold no such three loads.
inline constexpr std::uintptr_t kPositionSpan = 0x80;
struct Position {
    std::uint32_t x = 0, y = 0;
};
Position FindPosition(const image::Image& img, std::uintptr_t transform);

// Where an MtString (a sprite's name) keeps its length and its text, read off
// the engine's MtString constructor: it allocates the string, stores 1 (its
// count of references), stores the length, then copies the text byte by byte
// from the string's start plus <text>, a pointer moved on by <text> and a
// byte loaded and stored through it,
// within kStringCtorInsns after the 1 (re5dx9.exe, the 1 stored at 0x425E02,
// read 2026-11-25: length +4, text +8). Throws when no code has that shape, or
// two places disagree.
inline constexpr int kStringCtorInsns = 8;
struct StringLayout {
    std::uint32_t length = 0, text = 0;
};
StringLayout FindStringLayout(const image::Image& img);

// The cockpit HUD's crosshair update, a thiscall on the cockpit with no
// arguments, and where in the cockpit it keeps what it lays the crosshair out
// from. A mode byte picks the anchor every crosshair sprite is placed from:
// the canvas's centre (640, 360), or the laser's end or the aim's end (mode 3,
// 50 m out) projected through the first viewport's view and projection, which
// the camera update built with the head pose on, then eased towards at a rate
// the cockpit holds and kept at +anchorX, +anchorY. Found by the easing: a
// compare of the mode byte off the cockpit in edi with 3 that picks one of
// two rates beside each other, then a load of anchorX, with anchorX + 4 loaded
// within kCockpitReadSpan after it
// (re5dx9.exe 0x9F2280, read 2026-11-15: mode +0x375, anchor +0x378 and
// +0x37C). The update is the function that code is in, at most kCockpitSpan
// bytes before it. The modes that project are those the update's switch on
// the mode byte sends where it sends mode 3: the mode loaded (mov r8, [r +
// <mode>]) within kModeLoadSpan before `cmp r, <last>; ...; jmp [r*4 +
// <table>]` (re5dx9.exe 0x9F22F6: modes 1 and 3 to one case, 0 and 2 to the
// centre's). Throws when the image holds no such easing or holds it in two
// functions, or the update holds no such switch or two.
inline constexpr std::uintptr_t kCockpitSpan = 0x800, kCockpitReadSpan = 0x40, kModeLoadSpan = 0x60;
struct Cockpit {
    std::uintptr_t update = 0;
    std::uint32_t mode = 0, anchorX = 0, anchorY = 0;
    // Bit m set: mode m places the crosshair from the projected anchor.
    std::uint8_t projecting = 0;
    bool Projects(std::uint8_t m) const { return m < 8 && ((projecting >> m) & 1) != 0; }
};
Cockpit FindCockpit(const image::Image& img);

// The shot's trace as the shooter's object keeps it: the point it is cast
// from, and the points the game keeps on its ray in the kTraceSpan bytes after
// that. Resident Evil 5's uPlayer (re5dx9.exe's trace code, read 2026-11-07):
// the camera's eye at +0x2830, the hit on the level at +0x2840, the ray's end
// 50 m out at +0x2850, the hit on the level or a character at +0x2860 and the
// unturned ray's end 50 m out at +0x2870; with nothing hit, both hits are the
// ray's far end 10 km out. Found from the clean aim on a frame where the
// trace is this aim's: a point within kFromCm of `eye`, with at least two
// points after it within kOnAimDegrees of the aim and at least kNearestCm
// ahead. The candidate with the most such points wins, and of those the last
// (the game writes the eye just before the ray); nothing when none has two.
inline constexpr double kOnAimDegrees = 1.5, kNearestCm = 20.0, kFromCm = 10.0;
inline constexpr std::uint32_t kTraceSpan = 0x80;
struct Trace {
    struct Point {
        std::uint32_t at = 0;
        // How far out it was first read, how many reads since have been
        // further than kVariesCm from that, and whether that is kVariedReads.
        double first = -1;
        int differed = 0;
        bool varied = false;
    };
    std::uint32_t from = 0;
    std::vector<Point> ray;
};
std::optional<Trace> FindTrace(std::uintptr_t object, std::uint32_t span, const V3& eye, const V3& target);

// Adds the points of `found`, the same trace found again, that `known` does
// not have yet, keeping what was learnt of the others; how many it added.
std::size_t Merge(Trace& known, const Trace& found);

// Whether the point at `at` lies on the clean aim from `eye` through `target`
// (into `point`): within kOnAimDegrees of it and from kNearestCm to
// kFarthestCm ahead of the eye. Past that it is a float that only happens to
// line up: Resident Evil 6's uLaserSight holds two such, a few km and 1e15 km
// out, while its laser is off (BH6.exe, read 2026-11-06).
inline constexpr double kFarthestCm = 100000.0;
bool OnAim(std::uintptr_t at, const V3& eye, const V3& target, V3& point);

// How far the shot travels before it lands, read from `trace` as it is now:
// the nearest of its ray's points to where it was cast. The trace may lag the
// camera it is checked against, so a point counts while the trace is cast
// from within kDriftCm of `eye` and the point lies within kDriftDegrees of the
// aim (from `eye` through `target`) seen from where it was cast.
//
// A ray keeps ends that are always the same way out (Resident Evil 5's, 50 m)
// beside the hits. A point read on kVariedReads frames more than kVariesCm
// from where it was first read is a hit; once one is known, only hits count,
// so a shot that lands past an end is not taken to stop at it. Until then
// every point of the ray must count this frame, so a frame with a hit half
// written does not put the shot at an end. Nothing when no point that may
// be the hit counts.
inline constexpr double kDriftCm = 100.0, kDriftDegrees = 10.0, kVariesCm = 50.0;
inline constexpr int kVariedReads = 3;
std::optional<double> HitDistance(std::uintptr_t object, Trace& trace, const V3& eye, const V3& target);

// Where `point` falls in the picture drawn from `eye`, `target` and `up`,
// `fovY` degrees high and `aspect` times as wide; nothing when it is not ahead
// of the view.
std::optional<rendering::NdcPoint> ProjectNdc(const V3& point, const V3& eye, const V3& target, const V3& up, double fovY, double aspect);

// The move from the HUD's centre, where the crosshair rests, to where `ndc` in
// the drawn picture lands, in the HUD's units (hud_frame.h), x right and y
// down. `hud` is a space of its own measured from its top-left corner, y down.
struct Move {
    double x = 0, y = 0;
};
Move HudMove(const rendering::NdcPoint& ndc, const rendering::DrawnPicture& drawn, const rendering::HudSpace& hud);

// Resident Evil 5's cockpit lays its crosshair sprites out on a 1280x720
// canvas from its centre (640, 360): the anchor it puts there in the modes
// that do not project, and the 1280 and 720 its projection of the aim scales
// by (re5dx9.exe 0x9F230C, 0x9F2564, 0x9F2574).
inline constexpr double kSpriteWidth = 1280, kSpriteHeight = 720;

// How the cockpit's canvas is laid over the screen, as the cockpit's own
// projection of the aim onto it reads it (re5dx9.exe 0x9F24C4 to 0x9F2651,
// read 2026-12-01 off an image of the running game). With the screen W by H
// and a = (W / H) / (16 / 9), it turns a pixel (px, py) of the screen into
// canvas units by a byte the object at a static pointer keeps:
//   set:   x = 1280 * (a * px / W - (a - 1) / 2), y = 720 * py / H
//          the canvas fitted by height, its width centred (fit_height);
//   clear: x = 1280 * px / W, y = 720 * (py / H / a - (1 / a - 1) / 2)
//          the canvas fitted by width, its height centred (fit_width).
// At 16:9 both are the canvas stretched over the screen. Both hold only while
// the cockpit's dword at +split is 0: while it is set the cockpit lays its
// canvas over a split screen's panel, by SplitFit's map. Found from the
// cockpit's crosshair update: a load of the static pointer and a compare of
// the byte at +flag in it with 0 (mov r, [settings]; cmp byte [r + flag], 0),
// then within kFitJumpSpan, past only moves and float arithmetic, the je
// taken while it is clear, whose target compares the cockpit's dword at
// +split with 0 (cmp dword [r + split], 0) and within kFitJumpSpan loads 16/9
// (movss xmm, [16/9]: the width fit's (16/9) / (W / H)), and between the je
// and its target a multiply by 9/16 (mulss xmm, [0.5625]: the height fit's
// (W / H) * 9 / 16) (re5dx9.exe: settings 0x123457C, flag +0x3064, split
// +0xE0). Throws when the update holds no such compare, or two.
inline constexpr std::uintptr_t kFitJumpSpan = 0x40;
struct CanvasFit {
    std::uintptr_t settings = 0;
    std::uint32_t flag = 0, split = 0;
};
CanvasFit FindCanvasFit(const image::Image& img, std::uintptr_t update);

// How the cockpit lays its canvas over a split screen's panel, while its
// dword at +split is set (Resident Evil 5's split screen co-op, re5dx9.exe
// 0x9F23D7 to 0x9F2651, read 2026-12-09 off an image of the running game).
// Each local player has a cockpit of its own, whose player is the uPlayer it
// keeps at +player: the update loads it first (0x9F2291) and reads that
// player's trace off it (0x9F235E). It projects the aim through its player's
// viewport, the one the camera system keeps for that player (0x9F23BC), to a
// pixel (px, py) of the viewport, measured from the viewport's own top left
// (0x9F2477 to 0x9F24B1), and turns it into canvas units against the whole
// back buffer, W by H, read off the object at a static pointer
// (0x9F24C4 to 0x9F24D4):
//   x = 1280 * (K * px / W - (K - 1) / 2), y = 720 * py / H.
// K is 1 while CanvasFit's byte is clear (0x9F261B). While it is set, K is
// (W / H) * 9 / 16 when a call on the camera system answers true, which it
// does while one byte of it is set and the next is clear (0x763170), and
// otherwise one of two constants, by whether a byte of the cockpit is clear
// (0x9F251B to 0x9F252D: 1.009375 clear, 0.990625 set).
// Found from the compare of the cockpit's split dword that is followed by
// je, a call, test al, al, jne, cmp byte [cockpit + side], al, jne and the two
// constants' loads (0x9F2505); the call's code (cmp byte [ecx + on], 0, je,
// cmp byte [ecx + off], 0, jne, mov al, 1, ret); the static pointer loaded
// into eax and the two dwords a 4 apart read off it within kScreenReadInsns
// after; and the first load off the register the update copies ecx into
// within kCockpitPlayerSpan of its start. The cockpit's register is one a
// call keeps (ebx, esi, edi or ebp), as the call comes between the compares
// that read off it, and each register a read is made off holds its value from
// the load or copy to the read. Throws when one is not found, or any is found
// twice. Only a split screen's crosshair needs it: a miss leaves the rest of
// the crosshair as it is.
inline constexpr std::uintptr_t kCockpitPlayerSpan = 0x30;
inline constexpr int kScreenReadInsns = 6;
struct SplitFit {
    std::uintptr_t screen = 0;
    std::uint32_t screenW = 0, screenH = 0;
    std::uint32_t layoutOn = 0, layoutOff = 0;
    std::uint32_t side = 0;
    double sideClear = 0, sideSet = 0;
    std::uint32_t player = 0;
};
SplitFit FindSplitFit(const image::Image& img, std::uintptr_t update, std::uint32_t split);

// The K of SplitFit's mapping: from CanvasFit's byte, the camera system's two
// layout bytes, the cockpit's side byte and the back buffer's size.
double SplitScale(const SplitFit& fit, bool fitHeight, bool layoutOn, bool layoutOff, bool side, double screenW, double screenH);

// A split screen panel's crosshair move in canvas units (x right, y down,
// from where the clean aim rests) for a point at `ndc` in the panel's
// picture, and where the cockpit puts the clean aim, the panel's centre: from
// SplitFit's mapping with `k`, a `panelW` by `panelH` viewport on a `screenW`
// by `screenH` back buffer. The constant terms leave the move; the rest keeps
// them.
struct SplitCanvas {
    double perNdcX = 0, perNdcY = 0, restX = 0, restY = 0;
    Move At(const rendering::NdcPoint& ndc) const { return {perNdcX * ndc.x, -perNdcY * ndc.y}; }
};
SplitCanvas SplitMap(double k, double screenW, double screenH, double panelW, double panelH);

// The cockpit's canvas, fitted by height when the byte CanvasFit names is set
// and by width when it is clear.
inline rendering::HudSpace SpriteSpace(bool fitHeight) {
    return {kSpriteWidth, kSpriteHeight, 0, 0, false, fitHeight ? rendering::HudScaleMode::FitHeight : rendering::HudScaleMode::FitWidth};
}

// How the cockpit's canvas is placed this frame: on the screen by
// SpriteSpace, over a split screen's panel by SplitFit's map, or not known,
// with why (`why`, empty otherwise). On a `screenW` by `screenH` window, with
// the drawn picture `pictureShape` wide over high, the settings byte read or
// not, the dword at +split of the cockpit CrosshairBuilds lays the sprite out by
// (nothing when it chose none or the read failed) and whether SplitFit was found. While the split dword is set the
// panel's map is used whatever the picture's shape, as each panel is a part
// of the screen; it is not known when SplitFit was not found. Otherwise the
// cockpit's projection divides the viewport's pixels by the screen's, so it
// holds only while the picture fills the screen, and off 16:9 only once a
// cockpit to lay it out by was chosen. The reasons hold no sizes, so a window dragged
// through many sizes is one reason.
enum class SpriteFit { kUnknown, kScreen, kSplit };
struct SpritePlan {
    SpriteFit fit = SpriteFit::kUnknown;
    std::string why;
};
SpritePlan PlanSprites(double pictureShape, double screenW, double screenH, bool settingsRead, std::optional<std::uint32_t> split, bool splitMap);

// Which of the views `seats` a crosshair sprite is moved by, built by the
// cockpit whose player is `owner` (0 when not known): the one drawn view
// while there is only one (the first while none is), else the drawn view of
// `owner`; nothing when more than one is drawn and none is `owner`'s, as
// whose crosshair it is is then not known.
struct SeatSeen {
    bool drawn = false;
    std::uintptr_t player = 0;
};
std::optional<std::size_t> SpritePlayer(const std::vector<SeatSeen>& seats, std::uintptr_t owner);

// A move from the canvas's centre made a move from where the cockpit left the
// sprite, when the cockpit anchored it at (anchorX, anchorY) from its own
// eased projection of the aim: the anchor less where the clean aim rests,
// the canvas's centre, or in a split screen's panel the panel's centre.
Move Uneased(Move move, double anchorX, double anchorY, const std::optional<SplitCanvas>& split);

// A map of what was seen at `at` making room for `key`: when it holds
// `most` and not `key`, those seen more than `freshMs` before `now` are let
// go, and while it still holds `most`, the one seen longest ago.
template <typename Map>
void MakeRoom(Map& map, typename Map::key_type key, std::size_t most, unsigned long long now, unsigned long long freshMs) {
    if (map.size() < most || map.count(key)) return;
    for (auto it = map.begin(); it != map.end();)
        it = now - it->second.at > freshMs ? map.erase(it) : std::next(it);
    if (map.size() >= most)
        map.erase(std::min_element(map.begin(), map.end(), [](const auto& a, const auto& b) { return a.second.at < b.second.at; }));
}

// What the cockpit a crosshair sprite's build is laid out by holds
// (CrosshairBuilds; 0 when none), read with checked reads, as it may be freed
// by the time a build outside its update is told it: nothing where a read
// failed.
struct BuilderRead {
    std::uintptr_t cockpit = 0;
    std::optional<std::uint8_t> mode;
    std::optional<float> anchorX, anchorY;
};
// The sprite's move with that cockpit's eased anchor taken out (Uneased)
// while its mode projects, as it is from the build inside the update and the
// build outside it alike; the move as it is in the other modes. Nothing when
// whether it projects or where it anchored is not known: no cockpit built the
// sprite, or a read failed.
std::optional<Move> BuiltMove(Move move, const Cockpit& c, const BuilderRead& b, const std::optional<SplitCanvas>& rest);

// The cockpits whose crosshair update ran, and when. Resident Evil 5 runs one
// per local player: one in single player, two in split screen (rig probe,
// 2026-12-09). At most `most` are kept, by MakeRoom.
class CockpitsRun {
public:
    explicit CockpitsRun(std::size_t most) : most_(most) {}
    void Ran(std::uintptr_t cockpit, unsigned long long now);
    // How many cockpits ran within `windowMs` of `now`, and the one when
    // exactly one did (0 otherwise). A cockpit that has not run within the
    // window is never given, as a load may have freed it, and the backend sees
    // no load.
    struct Recent {
        std::size_t count = 0;
        std::uintptr_t only = 0;
    };
    Recent Within(unsigned long long now, unsigned long long windowMs) const;

private:
    struct Run {
        unsigned long long at = 0;
    };
    std::size_t most_;
    std::unordered_map<std::uintptr_t, Run> ran_;
};

// The cockpit that builds each crosshair sprite. Resident Evil 5 builds each
// sprite's matrix twice a frame, once inside its cockpit's update and once
// after it, outside any (logged in the running game in single player,
// 2026-12-09; in split screen the build outside, with no cockpit, was left
// where the game drew it until it was told its cockpit this way); the build
// outside is told its cockpit from the one inside. At most `most` sprites are
// kept: once full, those not built within the fresh window are let go, and
// while it is still full, the longest unbuilt.
class SpriteBuilders {
public:
    explicit SpriteBuilders(std::size_t most) : most_(most) {}
    // The cockpit building `sprite` now: `cockpit` while one's update runs
    // (0 when none does), else the one that built it within `freshMs` before
    // `now`; 0 when none did.
    std::uintptr_t Of(std::uintptr_t sprite, std::uintptr_t cockpit, unsigned long long now, unsigned long long freshMs);

private:
    struct Built {
        std::uintptr_t cockpit = 0;
        unsigned long long at = 0;
    };
    std::size_t most_;
    std::unordered_map<std::uintptr_t, Built> built_;
};

// What one build of a crosshair sprite is laid out and anchored by: the
// cockpit that built it lately (SpriteBuilders), else, with fewer than two
// views drawn, the one cockpit run lately (CockpitsRun::Within), as one
// player's cockpit is then not in doubt; none in a split screen with no
// builder, and why (`why`, empty when one was chosen). That cockpit's split
// dword and mode and anchor are read with checked reads.
struct BuildRead {
    std::optional<std::uint32_t> split;
    BuilderRead anchor;
    std::string why;
};
class CrosshairBuilds {
public:
    // A builder, and a cockpit's run, count for `freshMs`; at most
    // `most` of each are kept.
    CrosshairBuilds(std::size_t most, unsigned long long freshMs) : builders_(most), run_(most), freshMs_(freshMs) {}
    // From the cockpit's crosshair update, as it starts.
    void Ran(std::uintptr_t cockpit, unsigned long long now) { run_.Ran(cockpit, now); }
    // One build of `sprite`, inside the update of cockpit `running` (0 outside
    // any), with the views `seats`; read at CanvasFit's `splitAt` and `c`'s
    // mode and anchor.
    BuildRead Read(std::uintptr_t sprite, std::uintptr_t running, unsigned long long now, const std::vector<SeatSeen>& seats,
                   std::uint32_t splitAt, const Cockpit& c);

private:
    SpriteBuilders builders_;
    CockpitsRun run_;
    unsigned long long freshMs_;
};

// One crosshair sprite's read of the field that says it shows: when it was
// built, what it read, and the player whose cockpit built it (0 not known).
struct ShownRead {
    unsigned long long at = 0;
    bool on = false;
    std::uintptr_t owner = 0;
};
// Whether any of `reads` built within `freshMs` of `now` read true; nothing
// when none was. With `player` (not 0), only that player's and those whose
// player is not known count.
std::optional<bool> ShownAmong(const std::vector<ShownRead>& reads, unsigned long long now, unsigned long long freshMs, std::uintptr_t player);

// Resident Evil 6's scope parts sit at a depth that makes a unit a pixel of
// the 720-high canvas, seen only in a 1280x720 window: how that canvas is laid
// over a screen of another shape is not known. It is placed on, as 1280x720
// stretched over the screen, only while it, the picture and the screen are
// one shape (hud_shape.h); why not, or empty.
inline constexpr double kPartsWidth = 1280, kPartsHeight = 720;
std::string PartsUnsettled(double pictureShape, double screenW, double screenH);
// Where a split screen's panel is, for PartsSpace: the canvas's 1280x720 over
// the whole panel. The game's own map says so: the shot goes where its
// crosshair's (x, y) falls through the player's own view and projection
// (BH6.exe 0xCCCCAA to 0xCCCCF6, calling 0x4FD6B0), whose aspect is the
// panel's, and the scope's parts are laid out from the same (x, y) times 640
// and 360 (0x9EFB57, 0x9EFB81) in every screen mode. Read 2026-12-06, not yet
// seen in the game.
inline rendering::DrawnPicture PanelPicture() { return rendering::FullPicture(kPartsWidth, kPartsHeight); }
inline rendering::HudSpace PartsSpace() { return {kPartsWidth, kPartsHeight, 0, 0, false, rendering::HudScaleMode::Stretch}; }

// A HUD unit that lays its crosshair out as parts ([reticle] parts; Resident
// Evil 6's uIdScope, BH6.exe read 2026-11-06): an array of objects of one
// class, one after another, the unit holding a pointer to the first. Where in
// the unit (its first `span` bytes) that pointer is: the first dword pointing
// at an object whose vtable is one of `vtables`; nothing when none does.
std::optional<std::uint32_t> FindParts(std::uintptr_t unit, std::uint32_t span, const std::set<std::uint32_t>& vtables);

// How many parts the array at `first` holds: objects `size` bytes apart while
// each has one of `vtables`, at most kMostParts.
inline constexpr int kMostParts = 64;
int CountParts(std::uintptr_t first, std::uint32_t size, const std::set<std::uint32_t>& vtables);

// The engine's call that builds the matrix of each part of a parts unit from
// its position, angle and scale (a thiscall on the unit, no arguments). It
// walks the parts and, for each one shown (the byte at `isDisp`, cIdParts's
// mIsDisp), switches on the low three bits of the byte after it, which say
// what of the part changed: a part not shown is skipped, and the byte after
// it, masked to three bits, picks a case from a jump table.
// The call is the function that code is in (state::FunctionStart, at most
// 0x100 bytes before it) (Resident Evil 6, BH6.exe, read
// 2026-11-06: the HUD's units set their parts' positions, then make this
// call; the draw takes the matrices). Throws when the image holds no such
// code, or holds it in two calls.
std::uintptr_t FindPartsBuild(const image::Image& img, std::uint32_t isDisp);

// A part's position at `x`, `y` (canvas pixels from the centre, y up:
// Resident Evil 6's scope parts sit at a depth that makes a unit a pixel of
// the 720-high canvas) with `move` (y down) put on it; nothing when that is
// not a finite float.
std::optional<std::pair<float, float>> Moved(float x, float y, const Move& move);

}  // namespace uht::mtf::reticle
