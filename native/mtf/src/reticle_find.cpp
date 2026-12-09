// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "reticle_find.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
#include <set>
#include <stdexcept>
#include <vector>

#include "hud_shape.h"
#include "insn.h"
#include "mem.h"
#include "state.h"

namespace uht::mtf::reticle {
// The finders read the shapes of 32-bit code; only Project serves a 64-bit game.
#ifndef _WIN64
namespace {

using mem::ReadU32;

// How far ahead of the eye along the aim `p` is, and how many degrees off it.
bool Along(const V3& p, const V3& eye, const V3& target, double& ahead, double& degrees) {
    const V3 aim = Normal(target - eye);
    if (Length(aim) == 0) return false;
    const V3 v = p - eye;
    ahead = Dot(v, aim);
    const double len = Length(v);
    if (len == 0) return false;
    degrees = std::acos(std::fmax(-1.0, std::fmin(1.0, ahead / len))) * kDegPerRad;
    return true;
}

// The modes the switch on the mode byte at +`mode` in [from, to) sends where
// it sends mode 3, as bits (see FindCockpit).
std::uint8_t ProjectingModes(const image::Image& img, std::uintptr_t from, std::uintptr_t to, std::uint32_t mode) {
    constexpr int kProjected = 3;
    std::optional<std::uint8_t> found;
    // jmp dword ptr [r*4 + table]: FF /4 with a SIB of scale 4, no base, index r.
    for (std::uintptr_t at : image::Find(image::Range{from, to}, {0xFF, 0x24})) {
        std::uint32_t sib = 0, table = 0;
        if (!img.U32(at + 2, sib) || (sib & 0xC7) != 0x85 || !img.U32(at + 3, table)) continue;
        const int index = static_cast<int>((sib >> 3) & 7);
        if (index == insn::kEsp) continue;
        // cmp r, <last> (83 /7 ib) before it, and the mode's byte loaded (8A /r, disp32) before that. The load is
        // not tied to the cmp's register: RE5 widens it through another (mov al, [edi+375h]; movzx ecx, al).
        const std::uintptr_t back = at > from + kModeLoadSpan ? at - kModeLoadSpan : from;
        std::optional<std::uint32_t> last;
        for (std::uintptr_t c : image::Find(image::Range{back, at}, {0x83, 0xF8 | index, -1})) {
            std::uint32_t w = 0;
            if (img.U32(c, w)) last = (w >> 16) & 0xFF;
        }
        std::vector<int> load{0x8A, -1};
        for (int i = 0; i < 4; ++i) load.push_back(static_cast<int>((mode >> (8 * i)) & 0xFF));
        bool loaded = false;
        for (std::uintptr_t l : image::Find(image::Range{back, at}, load)) {
            std::uint32_t w = 0;
            loaded = loaded || (img.U32(l, w) && ((w >> 8) & 0xC0) == 0x80 && ((w >> 8) & 7) != 4);
        }
        if (!last || *last < kProjected || *last >= 8 || !loaded) continue;
        std::vector<std::uint32_t> cases(*last + 1);
        bool code = true;
        for (std::uint32_t m = 0; m <= *last; ++m) code = code && img.U32(table + 4 * m, cases[m]) && img.InCode(cases[m]);
        if (!code) continue;
        std::uint8_t bits = 0;
        for (std::uint32_t m = 0; m <= *last; ++m)
            if (cases[m] == cases[kProjected]) bits = static_cast<std::uint8_t>(bits | (1u << m));
        if (found && *found != bits) throw std::runtime_error("the cockpit's crosshair update at " + img.Name(from) + " switches on its mode twice");
        found = bits;
    }
    if (!found) throw std::runtime_error("the cockpit's crosshair update at " + img.Name(from) + " holds no switch on its mode");
    return *found;
}

}  // namespace

std::uintptr_t FindTransform(const image::Image& img) {
    // A byte flag cleared and a float stored off the sprite in esi, then two calls on it.
    const std::vector<int> shape{0x8B, 0xCE, 0xC6, 0x86, -1, -1, -1, -1, 0x00, 0xF3, 0x0F, 0x11, -1, -1,
                                 0xE8, -1,   -1,   -1,   -1, 0x8B, 0xCE, 0xE8, -1,   -1,   -1,   -1};
    std::uintptr_t found = 0;
    for (const image::Range& r : img.Code())
        for (std::uintptr_t at : image::Find(r, shape)) {
            std::uint32_t head = 0, rel = 0;
            if (!img.U32(at + 12, head) || (head & 0xC7) != 0x46) continue;
            if (!img.U32(at + 22, rel)) continue;
            const std::uintptr_t call = at + 26 + static_cast<std::int32_t>(rel);
            if (!img.InCode(call)) continue;
            // The float stored last is the z the transform reads its position up to.
            Position p;
            try {
                p = FindPosition(img, call);
            } catch (const std::runtime_error&) {
                continue;
            }
            if (((head >> 8) & 0xFF) != p.x + 8) continue;
            if (found && found != call) throw std::runtime_error("two HUD writes call different sprite transforms");
            found = call;
        }
    if (!found) throw std::runtime_error("no HUD code writes a sprite's position and then builds its transform");
    return found;
}

std::uint32_t FindParentAt(const image::Image& img, std::uintptr_t transform) {
    const std::vector<int> shape{0x8B, 0x8E, -1, -1, -1, -1, 0x85, 0xC9, 0x88, 0x86, -1, -1, -1, -1, 0x74, 0x05, 0xE8, -1, -1, -1, -1};
    for (std::uintptr_t at : image::Find(image::Range{transform, transform + kParentSpan}, shape)) {
        std::uint32_t parent = 0, rel = 0;
        if (!img.U32(at + 2, parent) || !img.U32(at + 17, rel)) continue;
        if (at + 21 + static_cast<std::int32_t>(rel) == transform) return parent;
    }
    throw std::runtime_error("the sprite transform at " + img.Name(transform) + " does not build a parent's transform first");
}

Position FindPosition(const image::Image& img, std::uintptr_t transform) {
    std::set<int> self{insn::kEcx};
    std::vector<std::int32_t> loads;
    constexpr unsigned kMovssLoad = 0x0F10;
    for (std::uintptr_t at = transform; at < transform + kPositionSpan && img.InCode(at) && loads.size() < 3;) {
        const insn::Insn in = insn::Decode(at);
        if (in.error) break;
        if (in.op == kMovssLoad && in.Memory() && self.count(in.base) && in.index < 0) loads.push_back(in.disp);
        insn::Follow(in, self);
        at = in.Next();
    }
    if (loads.size() != 3 || loads[1] != loads[0] + 4 || loads[2] != loads[0] + 8 || loads[0] <= 0)
        throw std::runtime_error("the sprite transform at " + img.Name(transform) + " does not load a position of three floats off the sprite first");
    return {static_cast<std::uint32_t>(loads[0]), static_cast<std::uint32_t>(loads[1])};
}

StringLayout FindStringLayout(const image::Image& img) {
    std::optional<StringLayout> found;
    std::uintptr_t foundAt = 0;
    for (const image::Range& r : img.Code())
        // mov dword ptr [r], 1: C7 /0 with mod 0 and no SIB or disp32.
        for (std::uintptr_t at : image::Find(r, {0xC7, -1, 0x01, 0x00, 0x00, 0x00})) {
            std::uint32_t modrm = 0;
            if (!img.U32(at + 1, modrm) || (modrm & 0xF8) != 0 || (modrm & 7) == 4 || (modrm & 7) == 5) continue;
            std::optional<std::uint32_t> length;
            std::uintptr_t p = at + 6;
            for (int n = 0; n < kStringCtorInsns && img.InCode(p) && img.InCode(p + 15); ++n) {
                const insn::Insn in = insn::Decode(p);
                if (in.error || in.Ret()) break;
                p = in.Next();
                if (in.op == 0x89 && in.mod == 1 && in.base >= 0 && in.base != insn::kEsp && in.index < 0 && !length) length = static_cast<std::uint32_t>(in.disp);
                if (in.op != 0x83 || in.mod != 3 || in.reg != 0 || !length || !img.InCode(p + 15)) continue;
                // add r, <text> with a positive imm8, then a byte loaded and stored through r.
                const insn::Insn load = insn::Decode(p);
                if (in.imm >= 0x80 || load.error || load.op != 0x8A || !img.InCode(load.Next() + 15)) break;
                const insn::Insn store = insn::Decode(load.Next());
                if (store.error || store.op != 0x88 || !store.Memory() || store.base != in.rm || store.index >= 0 || store.disp != 0) break;
                const StringLayout l{*length, in.imm};
                if (l.length == 0 || l.text <= l.length) break;
                if (found && (found->length != l.length || found->text != l.text))
                    throw std::runtime_error("two MtString constructors disagree on its layout: at " + img.Name(foundAt) + " and " + img.Name(at));
                if (!found) foundAt = at;
                found = l;
                break;
            }
        }
    if (!found) throw std::runtime_error("no code in the game makes an MtString in the shape looked for");
    return *found;
}

Cockpit FindCockpit(const image::Image& img) {
    const std::vector<int> shape{0x80, 0xBF, -1,   -1,   -1, -1, 0x03, 0xF3, 0x0F, 0x10, 0x87, -1,   -1,   -1,   -1,   0x75, 0x08,
                                 0xF3, 0x0F, 0x10, 0x87, -1, -1, -1,   -1,   0xF3, 0x0F, 0x10, 0xB7, -1,   -1,   -1,   -1};
    std::optional<Cockpit> found;
    for (const image::Range& r : img.Code())
        for (std::uintptr_t at : image::Find(r, shape)) {
            Cockpit c;
            std::uint32_t rate = 0, rate3 = 0;
            if (!img.U32(at + 2, c.mode) || !img.U32(at + 11, rate) || !img.U32(at + 21, rate3) || rate3 != rate + 4 || !img.U32(at + 29, c.anchorX))
                continue;
            c.anchorY = c.anchorX + 4;
            std::vector<int> readY{0xF3, 0x0F, 0x10, 0x97};
            for (int i = 0; i < 4; ++i) readY.push_back(static_cast<int>((c.anchorY >> (8 * i)) & 0xFF));
            if (image::Find(image::Range{at + 33, std::min(at + 33 + kCockpitReadSpan, r.end)}, readY).empty()) continue;
            c.update = state::FunctionStart(img, at, kCockpitSpan);
            if (!c.update)
                throw std::runtime_error("the crosshair's easing at " + img.Name(at) + " is in no function that starts within 0x800 bytes before it");
            if (found && found->update != c.update) throw std::runtime_error("two functions ease a crosshair onto a projected anchor");
            c.projecting = ProjectingModes(img, c.update, at, c.mode);
            found = c;
        }
    if (!found) throw std::runtime_error("no HUD code eases a crosshair onto a projected anchor");
    return *found;
}

std::optional<Trace> FindTrace(std::uintptr_t object, std::uint32_t span, const V3& eye, const V3& target) {
    std::vector<std::uint32_t> from, onAim;
    for (std::uint32_t off = 0; off + 12 <= span; off += 4) {
        V3 p;
        if (!mem::ReadV3(object + off, p)) continue;
        if (Length(p - eye) <= kFromCm) {
            from.push_back(off);
            continue;
        }
        double ahead = 0, degrees = 0;
        if (Along(p, eye, target, ahead, degrees) && ahead >= kNearestCm && degrees <= kOnAimDegrees) onAim.push_back(off);
    }
    std::optional<Trace> best;
    for (std::uint32_t f : from) {
        Trace t{f, {}};
        for (std::uint32_t o : onAim)
            if (o > f && o - f <= kTraceSpan) t.ray.push_back({o});
        if (t.ray.size() >= 2 && (!best || t.ray.size() >= best->ray.size())) best = std::move(t);
    }
    return best;
}

bool OnAim(std::uintptr_t at, const V3& eye, const V3& target, V3& point) {
    double ahead = 0, degrees = 0;
    return mem::ReadV3(at, point) && Along(point, eye, target, ahead, degrees) && ahead >= kNearestCm && ahead <= kFarthestCm &&
           degrees <= kOnAimDegrees;
}

std::size_t Merge(Trace& known, const Trace& found) {
    const std::size_t had = known.ray.size();
    for (const Trace::Point& p : found.ray)
        if (std::none_of(known.ray.begin(), known.ray.end(), [&](const Trace::Point& k) { return k.at == p.at; })) known.ray.push_back({p.at});
    std::sort(known.ray.begin(), known.ray.end(), [](const Trace::Point& a, const Trace::Point& b) { return a.at < b.at; });
    return known.ray.size() - had;
}

std::optional<double> HitDistance(std::uintptr_t object, Trace& trace, const V3& eye, const V3& target) {
    V3 from;
    if (!mem::ReadV3(object + trace.from, from) || Length(from - eye) > kDriftCm) return std::nullopt;
    const V3 aim = target - eye;
    std::optional<double> nearest, nearestVaried;
    bool learnt = false, all = true;
    for (Trace::Point& pt : trace.ray) {
        learnt = learnt || pt.varied;
        V3 p;
        double ahead = 0, degrees = 0;
        if (!mem::ReadV3(object + pt.at, p) || !Along(p, from, from + aim, ahead, degrees) || ahead < kNearestCm || degrees > kDriftDegrees) {
            all = false;
            continue;
        }
        const double distance = Length(p - from);
        if (pt.first < 0) pt.first = distance;
        else if (std::fabs(distance - pt.first) > kVariesCm && ++pt.differed >= kVariedReads) pt.varied = learnt = true;
        if (!nearest || distance < *nearest) nearest = distance;
        if (pt.varied && (!nearestVaried || distance < *nearestVaried)) nearestVaried = distance;
    }
    if (learnt) return nearestVaried;
    return all ? nearest : std::nullopt;
}

#endif

std::optional<rendering::NdcPoint> ProjectNdc(const V3& point, const V3& eye, const V3& target, const V3& up, double fovY, double aspect) {
    if (!(fovY > 0 && fovY < 180) || !(aspect > 0)) return std::nullopt;
    const Axes a = AxesOf(eye, target, up);
    const V3 v = point - eye;
    const double ahead = Dot(v, a.forward);
    // Not only behind: a point all but beside the eye has no place on the canvas.
    if (!(ahead > 1e-3 * Length(v))) return std::nullopt;
    const double tanY = std::tan(fovY / 2 / kDegPerRad), tanX = tanY * aspect;
    const double ndcX = Dot(v, a.right) / ahead / tanX, ndcY = Dot(v, a.up) / ahead / tanY;
    if (!std::isfinite(ndcX) || !std::isfinite(ndcY)) return std::nullopt;
    return rendering::NdcPoint{ndcX, ndcY};
}

Move HudMove(const rendering::NdcPoint& ndc, const rendering::DrawnPicture& drawn, const rendering::HudSpace& hud) {
    const rendering::HudPoint at = rendering::NdcToHud(ndc, drawn, hud);
    return {at.x - (hud.topLeftX + hud.width / 2), at.y - (hud.topLeftY + hud.height / 2)};
}

double SplitScale(const SplitFit& fit, bool fitHeight, bool layoutOn, bool layoutOff, bool side, double screenW, double screenH) {
    if (!fitHeight) return 1;
    if (layoutOn && !layoutOff) return screenW / screenH * 9 / 16;
    return side ? fit.sideSet : fit.sideClear;
}

SplitCanvas SplitMap(double k, double screenW, double screenH, double panelW, double panelH) {
    return {kSpriteWidth / 2 * k * panelW / screenW, kSpriteHeight / 2 * panelH / screenH,
            kSpriteWidth * (k * panelW / 2 / screenW - (k - 1) / 2), kSpriteHeight * panelH / 2 / screenH};
}

SpritePlan PlanSprites(double pictureShape, double screenW, double screenH, bool settingsRead, std::optional<std::uint32_t> split, bool splitMap) {
    const auto unknown = [](const char* why) { return SpritePlan{SpriteFit::kUnknown, why}; };
    if (!(screenW > 0) || !(screenH > 0)) return unknown("the game window's size does not read");
    if (!settingsRead) return unknown("the object whose byte says how the cockpit's canvas is fitted to the screen is not there");
    if (split && *split) {
        if (!splitMap) return unknown("the cockpit lays its canvas over a split screen's panel, and its map of the panel was not found");
        return {SpriteFit::kSplit, {}};
    }
    if (!(pictureShape > 0)) return unknown("the camera's aspect has not been read yet");
    if (!hud::SameShape(pictureShape, screenW / screenH)) return unknown("the picture does not fill the window, and where it sits in it is not known");
    if (!split && !hud::SameShape(screenW / screenH, 16.0 / 9))
        return unknown("which cockpit lays the crosshair out is not known, so how it lays its canvas over a window that is not 16:9 is not known");
    return {SpriteFit::kScreen, {}};
}

std::optional<std::size_t> SpritePlayer(const std::vector<SeatSeen>& seats, std::uintptr_t owner) {
    std::vector<std::size_t> drawn;
    for (std::size_t i = 0; i < seats.size(); ++i)
        if (seats[i].drawn) drawn.push_back(i);
    if (drawn.size() < 2) return drawn.empty() ? 0 : drawn.front();
    for (const std::size_t i : drawn)
        if (owner && seats[i].player == owner) return i;
    return std::nullopt;
}

Move Uneased(Move move, double anchorX, double anchorY, const std::optional<SplitCanvas>& split) {
    move.x -= anchorX - (split ? split->restX : kSpriteWidth / 2);
    move.y -= anchorY - (split ? split->restY : kSpriteHeight / 2);
    return move;
}

std::optional<Move> BuiltMove(Move move, const Cockpit& c, const BuilderRead& b, const std::optional<SplitCanvas>& rest) {
    if (!b.cockpit || !b.mode) return std::nullopt;
    if (!c.Projects(*b.mode)) return move;
    if (!b.anchorX || !b.anchorY) return std::nullopt;
    return Uneased(move, *b.anchorX, *b.anchorY, rest);
}

void CockpitsRun::Ran(std::uintptr_t cockpit, unsigned long long now) {
    MakeRoom(ran_, cockpit, most_, now, 0);
    ran_[cockpit].at = now;
}

CockpitsRun::Recent CockpitsRun::Within(unsigned long long now, unsigned long long windowMs) const {
    Recent r;
    for (const auto& [cockpit, run] : ran_)
        if (now - run.at <= windowMs) {
            ++r.count;
            r.only = cockpit;
        }
    if (r.count != 1) r.only = 0;
    return r;
}

BuildRead CrosshairBuilds::Read(std::uintptr_t sprite, std::uintptr_t running, unsigned long long now, const std::vector<SeatSeen>& seats,
                                std::uint32_t splitAt, const Cockpit& c) {
    BuildRead r;
    r.anchor.cockpit = builders_.Of(sprite, running, now, freshMs_);
    if (!r.anchor.cockpit) {
        const auto drawn = std::count_if(seats.begin(), seats.end(), [](const SeatSeen& s) { return s.drawn; });
        const CockpitsRun::Recent recent = run_.Within(now, freshMs_);
        if (drawn > 1) r.why = "no cockpit built the crosshair lately and more than one player's view is drawn, so whose it is is not known";
        else if (recent.count > 1) r.why = "no cockpit built the crosshair lately and more than one cockpit ran, so which lays it out is not known";
        else if (!recent.count) r.why = "no cockpit built the crosshair or ran lately, so what lays it out is not known";
        else r.anchor.cockpit = recent.only;
    }
    const std::uintptr_t at = r.anchor.cockpit;
    if (!at) return r;
    std::uint32_t v = 0;
    float f = 0;
    if (mem::ReadU32(at + splitAt, v)) r.split = v;
    if (mem::ReadU32(at + c.mode, v)) r.anchor.mode = static_cast<std::uint8_t>(v & 0xFF);
    if (mem::ReadF(at + c.anchorX, f)) r.anchor.anchorX = f;
    if (mem::ReadF(at + c.anchorY, f)) r.anchor.anchorY = f;
    return r;
}

std::uintptr_t SpriteBuilders::Of(std::uintptr_t sprite, std::uintptr_t cockpit, unsigned long long now, unsigned long long freshMs) {
    if (cockpit) {
        MakeRoom(built_, sprite, most_, now, freshMs);
        built_[sprite] = {cockpit, now};
        return cockpit;
    }
    const auto it = built_.find(sprite);
    return it != built_.end() && now - it->second.at <= freshMs ? it->second.cockpit : 0;
}

std::optional<bool> ShownAmong(const std::vector<ShownRead>& reads, unsigned long long now, unsigned long long freshMs, std::uintptr_t player) {
    bool built = false, on = false;
    for (const ShownRead& r : reads) {
        if (now - r.at > freshMs) continue;
        if (player && r.owner && r.owner != player) continue;
        built = true;
        on = on || r.on;
    }
    return built ? std::optional<bool>(on) : std::nullopt;
}

std::string PartsUnsettled(double pictureShape, double screenW, double screenH) {
    return hud::UnknownScalingUnsettled(kPartsWidth, kPartsHeight, pictureShape, screenW, screenH);
}

#ifndef _WIN64

namespace {

// The je the first conditional jump from `from` is, past only moves and float
// arithmetic, which leave the flags of the compare before it: where it is and
// where it goes.
std::optional<std::pair<std::uintptr_t, std::uintptr_t>> JumpWhileEqual(const image::Image& img, std::uintptr_t from) {
    static const std::set<unsigned> kKeepFlags{0x89,   0x8B,   0x8D,   0xA1,   0xA3,   0x0F10, 0x0F11, 0x0F28, 0x0F29, 0x0F2A,
                                               0x0F2C, 0x0F2D, 0x0F57, 0x0F58, 0x0F59, 0x0F5C, 0x0F5E, 0x0F54, 0x0F5D, 0x0F5F};
    for (std::uintptr_t p = from; p < from + kFitJumpSpan && img.InCode(p) && img.InCode(p + 15);) {
        const insn::Insn in = insn::Decode(p);
        if (in.error) return std::nullopt;
        if (in.op == 0x74 || in.op == 0x0F84) return std::make_pair(in.at, in.target);
        if (!kKeepFlags.count(in.op)) return std::nullopt;
        p = in.Next();
    }
    return std::nullopt;
}

// Whether `r` holds an SSE op 0F `op` (F3 prefixed) on a float the image keeps at an address of its own, `value`.
bool OnConstant(const image::Image& img, const image::Range& r, int op, double value) {
    for (std::uintptr_t at : image::Find(r, {0xF3, 0x0F, op, -1})) {
        std::uint32_t modrm = 0, address = 0, bits = 0;
        if (!img.U32(at + 3, modrm) || (modrm & 0xC7) != 0x05 || !img.U32(at + 4, address) || !img.U32(address, bits)) continue;
        float f = 0;
        std::memcpy(&f, &bits, sizeof f);
        if (std::fabs(f - value) <= 1e-6 * value) return true;
    }
    return false;
}

}  // namespace

CanvasFit FindCanvasFit(const image::Image& img, std::uintptr_t update) {
    std::optional<CanvasFit> found;
    // mov r, [settings] (8B /r, mod 00 rm 101), then cmp byte ptr [r + flag], 0 (80 /7, mod 10 rm r).
    for (std::uintptr_t at : image::Find(image::Range{update, update + kCockpitSpan}, {0x8B, -1, -1, -1, -1, -1, 0x80, -1, -1, -1, -1, -1, 0x00})) {
        std::uint32_t load = 0, cmp = 0, settings = 0, flag = 0;
        if (!img.U32(at, load) || !img.U32(at + 6, cmp) || !img.U32(at + 2, settings) || !img.U32(at + 8, flag)) continue;
        const std::uint32_t loadRm = (load >> 8) & 0xFF, cmpRm = (cmp >> 8) & 0xFF;
        const std::uint32_t r = (loadRm >> 3) & 7;
        if ((loadRm & 0xC7) != 0x05 || r == insn::kEsp || cmpRm != (0xB8 | r)) continue;
        const auto je = JumpWhileEqual(img, at + 13);
        if (!je || je->second <= je->first) continue;
        // cmp dword ptr [r + split], 0 (83 /7, mod 10, not esp) where the clear byte leads.
        std::uint32_t head = 0, split = 0, zero = 0;
        if (!img.U32(je->second, head) || !img.U32(je->second + 2, split) || !img.U32(je->second + 3, zero)) continue;
        const std::uint32_t splitRm = (head >> 8) & 0xFF;
        if ((head & 0xFF) != 0x83 || (splitRm & 0xF8) != 0xB8 || (splitRm & 7) == insn::kEsp || (zero >> 24) != 0) continue;
        if (!OnConstant(img, image::Range{je->second, je->second + kFitJumpSpan}, 0x10, 16.0 / 9) ||
            !OnConstant(img, image::Range{je->first, je->second}, 0x59, 9.0 / 16))
            continue;
        if (found) throw std::runtime_error("the cockpit's crosshair update at " + img.Name(update) + " picks how its canvas is fitted twice");
        found = CanvasFit{settings, flag, split};
    }
    if (!found) throw std::runtime_error("the cockpit's crosshair update at " + img.Name(update) + " picks no fit of its canvas to the screen");
    return *found;
}

namespace {

// The instruction after `in`, or one with error set when it is not in the image's code.
insn::Insn After(const image::Image& img, const insn::Insn& in) {
    const std::uintptr_t p = in.Next();
    if (!img.InCode(p) || !img.InCode(p + 15)) return insn::Insn{p, 0, true};
    return insn::Decode(p);
}

bool IsJcc(const insn::Insn& in, unsigned shortOp) { return in.op == shortOp || in.op == (0x0F00 | (shortOp + 0x10)); }

// A float the image keeps at `address`.
std::optional<double> FloatAt(const image::Image& img, std::uintptr_t address) {
    std::uint32_t bits = 0;
    if (!img.U32(address, bits)) return std::nullopt;
    float f = 0;
    std::memcpy(&f, &bits, sizeof f);
    return std::isfinite(f) ? std::optional<double>(f) : std::nullopt;
}

// movss xmm0, [address] (F3 0F 10 05): the float loaded.
std::optional<double> LoadedConstant(const image::Image& img, const insn::Insn& in) {
    if (in.error || in.op != 0x0F10 || in.rep != 0xF3 || !in.Memory() || in.base != -1 || in.index != -1) return std::nullopt;
    return FloatAt(img, static_cast<std::uint32_t>(in.disp));
}

// cmp byte [ecx + d], 0 (80 /7 ib): d.
std::optional<std::uint32_t> EcxByteZero(const insn::Insn& in) {
    if (in.error || in.op != 0x80 || in.reg != 7 || !in.Memory() || in.base != insn::kEcx || in.index != -1 || !in.hasImm || in.imm != 0)
        return std::nullopt;
    return static_cast<std::uint32_t>(in.disp);
}

// The two layout bytes of the call at `fn`: cmp byte [ecx + on], 0; je; cmp
// byte [ecx + off], 0; jne; mov al, 1; ret.
std::optional<std::pair<std::uint32_t, std::uint32_t>> LayoutBytes(const image::Image& img, std::uintptr_t fn) {
    if (!img.InCode(fn) || !img.InCode(fn + 15)) return std::nullopt;
    const insn::Insn a = insn::Decode(fn);
    const auto on = EcxByteZero(a);
    const insn::Insn je = After(img, a);
    if (!on || !IsJcc(je, 0x74)) return std::nullopt;
    const insn::Insn b = After(img, je);
    const auto off = EcxByteZero(b);
    const insn::Insn jne = After(img, b);
    if (!off || !IsJcc(jne, 0x75)) return std::nullopt;
    const insn::Insn one = After(img, jne);
    if (one.error || one.op != 0xB0 || one.imm != 1 || !After(img, one).Ret()) return std::nullopt;
    return std::make_pair(*on, *off);
}

}  // namespace

SplitFit FindSplitFit(const image::Image& img, std::uintptr_t update, std::uint32_t split) {
    SplitFit fit;
    std::optional<SplitFit> found;
    for (std::uintptr_t p = update; p < update + kCockpitSpan && img.InCode(p) && img.InCode(p + 15);) {
        const insn::Insn cmp = insn::Decode(p);
        if (cmp.error) break;
        p = cmp.Next();
        // cmp dword [r + split], 0 (83 /7 ib), the cockpit in r.
        // A call comes between it and the side byte's compare, so the cockpit is in a register a call keeps.
        const bool kept = cmp.base == insn::kEbx || cmp.base == insn::kEsi || cmp.base == insn::kEdi || cmp.base == insn::kEbp;
        if (cmp.op != 0x83 || cmp.reg != 7 || !cmp.Memory() || !kept || cmp.index != -1 || static_cast<std::uint32_t>(cmp.disp) != split ||
            cmp.imm != 0)
            continue;
        const insn::Insn je = After(img, cmp);
        const insn::Insn call = After(img, je);
        const insn::Insn test = After(img, call);
        const insn::Insn jne = After(img, test);
        const insn::Insn side = After(img, jne);
        const insn::Insn jne2 = After(img, side);
        const insn::Insn clear = After(img, jne2);
        const insn::Insn jmp = After(img, clear);
        const insn::Insn set = After(img, jmp);
        if (!IsJcc(je, 0x74) || call.error || call.op != 0xE8 || test.error || test.op != 0x84 || test.mod != 3 || test.reg != insn::kEax ||
            test.rm != insn::kEax || !IsJcc(jne, 0x75))
            continue;
        // cmp byte [cockpit + side], al (38 /r).
        if (side.error || side.op != 0x38 || side.reg != insn::kEax || !side.Memory() || side.base != cmp.base || side.index != -1 || !IsJcc(jne2, 0x75))
            continue;
        const auto k0 = LoadedConstant(img, clear), k1 = LoadedConstant(img, set);
        if (!k0 || !k1 || jmp.error || (jmp.op != 0xEB && jmp.op != 0xE9)) continue;
        const auto layout = LayoutBytes(img, call.target);
        if (!layout) continue;
        if (found) throw std::runtime_error("the cockpit's crosshair update at " + img.Name(update) + " lays its canvas over a split screen twice");
        fit.layoutOn = layout->first;
        fit.layoutOff = layout->second;
        fit.side = static_cast<std::uint32_t>(side.disp);
        fit.sideClear = *k0;
        fit.sideSet = *k1;
        found = fit;
    }
    if (!found) throw std::runtime_error("the cockpit's crosshair update at " + img.Name(update) + " lays its canvas over no split screen");
    fit = *found;
    // mov eax, [screen] (A1), then mov r, [eax + w] and mov r, [eax + w + 4].
    std::optional<std::pair<std::uintptr_t, std::uint32_t>> screen;
    for (std::uintptr_t p = update; p < update + kCockpitSpan && img.InCode(p) && img.InCode(p + 15);) {
        const insn::Insn load = insn::Decode(p);
        if (load.error) break;
        p = load.Next();
        if (load.op != 0xA1) continue;
        std::optional<std::uint32_t> w;
        insn::Insn in = load;
        std::set<int> holding{insn::kEax};
        for (int i = 0; i < kScreenReadInsns && holding.count(insn::kEax); ++i) {
            in = After(img, in);
            if (in.error) break;
            const bool read = in.op == 0x8B && in.Memory() && in.base == insn::kEax && in.index == -1;
            insn::Follow(in, holding);
            if (!read) continue;
            const auto d = static_cast<std::uint32_t>(in.disp);
            if (!w) w = d;
            else if (d == *w + 4) {
                if (screen && (screen->first != load.imm || screen->second != *w))
                    throw std::runtime_error("the cockpit's crosshair update at " + img.Name(update) + " reads two different screen sizes");
                screen = std::make_pair(static_cast<std::uintptr_t>(load.imm), *w);
                break;
            }
        }
    }
    if (!screen) throw std::runtime_error("the cockpit's crosshair update at " + img.Name(update) + " reads no screen size");
    fit.screen = screen->first;
    fit.screenW = screen->second;
    fit.screenH = screen->second + 4;
    // mov r, ecx, then the first mov r2, [r + player] while r still holds it.
    std::set<int> cockpit;
    for (std::uintptr_t p = update; p < update + kCockpitPlayerSpan && img.InCode(p) && img.InCode(p + 15);) {
        const insn::Insn in = insn::Decode(p);
        if (in.error) break;
        p = in.Next();
        if (cockpit.empty()) {
            if (in.op == 0x8B && in.mod == 3 && in.rm == insn::kEcx && in.reg != insn::kEcx) cockpit.insert(in.reg);
            else if (in.op == 0x89 && in.mod == 3 && in.reg == insn::kEcx && in.rm != insn::kEcx) cockpit.insert(in.rm);
            continue;
        }
        if (in.op == 0x8B && in.Memory() && cockpit.count(in.base) && in.base != insn::kEcx && in.index == -1 && in.hasDisp) {
            fit.player = static_cast<std::uint32_t>(in.disp);
            break;
        }
        insn::Follow(in, cockpit);
        cockpit.erase(insn::kEcx);
        if (cockpit.empty()) break;
    }
    if (!fit.player) throw std::runtime_error("the cockpit's crosshair update at " + img.Name(update) + " reads no player off the cockpit");
    return fit;
}

std::optional<std::uint32_t> FindParts(std::uintptr_t unit, std::uint32_t span, const std::set<std::uint32_t>& vtables) {
    for (std::uint32_t off = 0; off + 4 <= span; off += 4) {
        std::uint32_t p = 0, vt = 0;
        if (ReadU32(unit + off, p) && p && ReadU32(p, vt) && vtables.count(vt)) return off;
    }
    return std::nullopt;
}

int CountParts(std::uintptr_t first, std::uint32_t size, const std::set<std::uint32_t>& vtables) {
    int n = 0;
    for (std::uint32_t vt = 0; n < kMostParts && ReadU32(first + n * size, vt) && vtables.count(vt);) ++n;
    return n;
}

std::uintptr_t FindPartsBuild(const image::Image& img, std::uint32_t isDisp) {
    if (isDisp > 0x7E) throw std::runtime_error("cIdParts.mIsDisp is too far in for the parts build's short reads");
    const int d = static_cast<int>(isDisp);
    const std::vector<int> shape{0x80, -1,   d,    0x00, 0x0F, 0x84, -1,   -1,   -1,   -1,   0x0F, 0xB6, -1, d + 1, 0x83, 0xE0, 0x07,
                                 0x83, 0xF8, 0x07, 0x0F, 0x87, -1,   -1,   -1,   -1,   0xFF, 0x24, 0x85};
    constexpr std::uintptr_t kFurthestStart = 0x100;
    std::uintptr_t found = 0;
    for (const image::Range& r : img.Code())
        for (std::uintptr_t at : image::Find(r, shape)) {
            // cmp byte [r+disp8], 0 (modrm mod 01, /7) and movzx eax, byte [r+disp8] (mod 01, reg eax), the same r, not esp.
            std::uint32_t cmp = 0, movzx = 0;
            if (!img.U32(at, cmp) || !img.U32(at + 12, movzx)) continue;
            const std::uint32_t cmpRm = (cmp >> 8) & 0xFF, movRm = movzx & 0xFF;
            if ((cmpRm & 0xF8) != 0x78 || (cmpRm & 7) == 4 || movRm != (0x40 | (cmpRm & 7))) continue;
            const std::uintptr_t start = state::FunctionStart(img, at, kFurthestStart);
            if (!start) continue;
            if (found && found != start) throw std::runtime_error("two calls build parts' matrices from their changed bits");
            found = start;
        }
    if (!found) throw std::runtime_error("no code builds parts' matrices from their changed bits");
    return found;
}

std::optional<std::pair<float, float>> Moved(float x, float y, const Move& move) {
    const double mx = x + move.x, my = y - move.y;
    constexpr double kLargest = 3.4e38;  // under FLT_MAX: a double past it has no float
    if (!std::isfinite(mx) || !std::isfinite(my) || std::fabs(mx) > kLargest || std::fabs(my) > kLargest) return std::nullopt;
    return std::make_pair(static_cast<float>(mx), static_cast<float>(my));
}


#endif
}  // namespace uht::mtf::reticle
