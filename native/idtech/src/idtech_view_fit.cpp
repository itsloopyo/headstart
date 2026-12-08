// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "idtech_view_fit.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace uht::idtech {
namespace {

constexpr double kHalfDegRad = 3.14159265358979323846 / 360.0;
// Any coordinate past this is not a place in a level; it is a read of
// something that is not an eye.
constexpr float kFarthest = 1e7f;

float F(const std::uint8_t* b, std::size_t at) {
    float v;
    std::memcpy(&v, b + at, 4);
    return v;
}

bool Axis(const std::uint8_t* b, std::size_t at) {
    float m[9];
    std::memcpy(m, b + at, sizeof m);
    for (float v : m)
        if (!std::isfinite(v)) return false;
    const auto dot = [&](int i, int j) { return m[i * 3] * m[j * 3] + m[i * 3 + 1] * m[j * 3 + 1] + m[i * 3 + 2] * m[j * 3 + 2]; };
    constexpr float kTolerance = 0.01f;
    for (int i = 0; i < 3; ++i)
        if (std::fabs(dot(i, i) - 1.0f) > kTolerance) return false;
    if (std::fabs(dot(0, 1)) > kTolerance || std::fabs(dot(0, 2)) > kTolerance || std::fabs(dot(1, 2)) > kTolerance) return false;
    // Forward x left = up: right-handed, which an id view axis always is and
    // a mirrored basis (a reflection matrix) is not.
    const float cx = m[1] * m[5] - m[2] * m[4];
    const float cy = m[2] * m[3] - m[0] * m[5];
    const float cz = m[0] * m[4] - m[1] * m[3];
    return cx * m[6] + cy * m[7] + cz * m[8] > 0.9f;
}

bool Eye(const std::uint8_t* b, std::size_t at) {
    bool zero = true;
    for (int i = 0; i < 3; ++i) {
        const float v = F(b, at + i * 4);
        if (!std::isfinite(v) || std::fabs(v) > kFarthest) return false;
        zero = zero && v == 0.0f;
    }
    // A view still at the origin has not been placed yet (a load screen's).
    return !zero;
}

bool Zero(const std::uint8_t* b, std::size_t at) {
    static constexpr std::uint8_t kZero[12] = {};
    return std::memcmp(b + at, kZero, 12) == 0;
}

// Two angles a view could be drawn with: each a real field of view, the pair
// in the proportion of a screen from portrait to the widest monitor.
bool Fovs(const std::uint8_t* b, std::size_t at) {
    const float x = F(b, at), y = F(b, at + 4);
    if (!(x >= 1.0f && x <= 179.0f && y >= 1.0f && y <= 179.0f)) return false;
    const double ratio = std::tan(x * kHalfDegRad) / std::tan(y * kHalfDegRad);
    return ratio >= 0.5 && ratio <= 4.0;
}

}  // namespace

std::string ViewLayout::Describe() const {
    char buf[64];
    std::string out;
    std::snprintf(buf, sizeof buf, "fov_x +0x%x, fov_y +0x%x, eye", fovX, fovX + 4);
    out = buf;
    for (std::int32_t o : origins) {
        std::snprintf(buf, sizeof buf, " +0x%x", o);
        out += buf;
    }
    std::snprintf(buf, sizeof buf, ", axis +0x%x", axis);
    return out + buf;
}

std::vector<ViewLayout> FitAll(const cameraunlock::memory::Memory& mem, std::uintptr_t view) {
    std::uint8_t b[kFitBytes];
    std::size_t n = sizeof b;
    // A view near the end of a mapping reads shorter.
    while (n >= 0x40 && !mem.Read(view, b, n)) n /= 2;
    std::vector<ViewLayout> out;
    if (n < 0x40) return out;
    for (std::size_t a = 12 + 8; a + 36 <= n; a += 4) {
        if (!Axis(b, a)) continue;
        // Doom 3 BFG's weapon eye sits between the eye and the axis and its
        // game never sets it, so it reads zero and the eye is the vec3 before,
        // straight after the angles. A view at the origin with anything else
        // before it (BRINK's menus) is not placed yet.
        std::size_t eye = a - 12;
        if (!Eye(b, eye)) {
            if (!Zero(b, eye) || eye < 12 + 8 || !Eye(b, eye - 12) || !Fovs(b, eye - 12 - 8)) continue;
            eye -= 12;
        }
        ViewLayout l;
        l.axis = static_cast<std::int32_t>(a);
        // Another copy of the eye close before it is BFG's eye before its
        // weapon eye; one further off is another view that stands there too.
        for (std::size_t o = eye >= kEyeCopies ? eye - kEyeCopies : 0; o + 12 <= eye; o += 4)
            if (std::memcmp(b + o, b + eye, 12) == 0) l.origins.push_back(static_cast<std::int32_t>(o));
        l.origins.push_back(static_cast<std::int32_t>(eye));
        const std::size_t first = static_cast<std::size_t>(l.origins.front());
        if (first < 8) continue;
        // The nearest pair, unless it is square and the unbroken run of angles
        // it starts holds a pair wider than it is tall: Indiana Jones keeps
        // other angles, all 90, between its pair (+0x64, 90 x 58.7) and the
        // eye. A gap ends the run, so a square view (a menu's 90 x 90 in
        // BRINK) does not take the angles of another view before it.
        std::optional<std::size_t> pair, square;
        for (std::size_t f = first - 8;; f -= 4) {
            if (Fovs(b, f)) {
                const bool even = F(b, f) == F(b, f + 4);
                if (!square && !even) {
                    pair = f;
                    break;
                }
                if (!square) {
                    square = f;
                } else if (F(b, f) > F(b, f + 4)) {
                    pair = f;
                    break;
                }
            } else if (square) {
                break;
            }
            if (f < 4) break;
        }
        if (const std::optional<std::size_t> f = pair ? pair : square) {
            l.fovX = static_cast<std::int32_t>(*f);
            // A second eye and axis after the same angles (BRINK keeps one at
            // +0x58 and +0x64) is not a view of its own; the first is the one
            // drawn (brink.exe RenderScene reads +0x28 and +0x34).
            if (out.empty() || out.back().fovX != l.fovX) out.push_back(std::move(l));
            a += 36 - 4;
        }
    }
    return out;
}

bool ViewFitter::Key::Of(const Candidate& c) const { return arg == c.arg && axis == c.layout.axis; }

bool ViewFitter::Has(const std::vector<Key>& keys, const Candidate& c) {
    return std::any_of(keys.begin(), keys.end(), [&](const Key& k) { return k.Of(c); });
}

// The same pose in another argument, neither a working copy, and not yet
// marked enough to say they do not fill one another.
bool ViewFitter::Paired(const Candidate& c) const {
    if (Has(copies_, c) || c.marks >= kMarks) return false;
    return std::any_of(candidates_.begin(), candidates_.end(), [&](const Candidate& d) {
        return d.arg != c.arg && !Has(copies_, d) && d.marks < kMarks && d.atCall == c.atCall;
    });
}

// One of several views still left as what a working copy is filled from.
bool ViewFitter::Tied(const Candidate& c) const {
    return std::any_of(copyOf_.begin(), copyOf_.end(), [&](const Copy& k) { return k.sources.size() > 1 && Has(k.sources, c); });
}

void ViewFitter::MarkOne(std::span<const std::uintptr_t> pointers) {
    Candidate* c = nullptr;
    for (Candidate& k : candidates_)
        if ((Tied(k) || Paired(k)) && (!c || k.marks < c->marks)) c = &k;
    if (!c) return;
    ++c->marks;
    Mark m;
    m.key = {c->arg, c->layout.axis};
    m.at = pointers[c->arg] + static_cast<std::uintptr_t>(c->layout.origins.back());
    std::memcpy(&m.was, c->atCall.data(), 4);
    m.now = m.was ^ 1u;
    // A view the game cannot have written is no working copy, and its marks
    // still count.
    if (swap_(m.at, m.was, m.now)) mark_ = m;
}

bool ViewFitter::Offer(const cameraunlock::memory::Memory& mem, std::span<const std::uintptr_t> pointers) {
    if (chosen_ >= 0) return true;
    for (Candidate& c : candidates_) c.present = false;
    for (std::size_t i = 0; i < names_.size() && i < pointers.size(); ++i) {
        if (!pointers[i]) continue;
        for (ViewLayout& l : FitAll(mem, pointers[i])) {
            Candidate* c = nullptr;
            for (Candidate& k : candidates_)
                if (k.arg == i && k.layout.axis == l.axis) c = &k;
            if (!c) c = &candidates_.emplace_back(Candidate{i, l});
            // The same axis read with other angles or eyes starts its count again.
            if (!(c->layout == l)) *c = Candidate{i, l};
            c->present = true;
            ++c->streak;
            c->eyeAt = pointers[i] + static_cast<std::uintptr_t>(c->layout.origins.back());
            mem.Read(c->eyeAt, c->atCall.data(), 12);
            mem.Read(pointers[i] + static_cast<std::uintptr_t>(c->layout.axis), c->atCall.data() + 12, 36);
            // The eye and the forward row: a different view.
            std::uint64_t h = 1469598103934665603ull;
            for (std::size_t k = 0; k < 24; ++k) h = (h ^ c->atCall[k]) * 1099511628211ull;
            if (c->seen.size() < 4) c->seen.insert(h);
        }
    }
    // A layout that no longer fits starts again from nothing.
    std::erase_if(candidates_, [](const Candidate& c) { return !c.present; });
    MarkOne(pointers);
    return false;
}

void ViewFitter::Returned(const cameraunlock::memory::Memory& mem, std::span<const std::uintptr_t> pointers) {
    if (chosen_ >= 0) return;
    const std::optional<Mark> mark = mark_;
    mark_.reset();
    // What each view held as the call started, the mark included.
    const auto start = [&mark](const Candidate& c) {
        Pose p = c.atCall;
        if (mark && mark->key.Of(c)) std::memcpy(p.data(), &mark->now, 4);
        return p;
    };
    std::vector<std::pair<const Candidate*, Pose>> after;
    for (const Candidate& c : candidates_) {
        if (c.arg >= pointers.size() || !pointers[c.arg]) continue;
        // Another view over the marked word would read the mark as a change.
        if (mark && !mark->key.Of(c) && mark->at + 4 > c.eyeAt && mark->at < c.eyeAt + 12) continue;
        Pose now{};
        if (mem.Read(c.eyeAt, now.data(), 12) &&
            mem.Read(pointers[c.arg] + static_cast<std::uintptr_t>(c.layout.axis), now.data() + 12, 36))
            after.emplace_back(&c, now);
    }
    if (mark) swap_(mark->at, mark->now, mark->was);
    for (const auto& [c, now] : after) {
        // Unchanged: the call either filled it with what it held or did not
        // fill it at all, which tells nothing.
        if (now == start(*c)) continue;
        std::vector<Key> sources;
        for (const Candidate& s : candidates_)
            if (s.arg != c->arg && start(s) == now) sources.push_back({s.arg, s.layout.axis});
        // A view another thread wrote during the call matches nothing.
        if (sources.empty()) continue;
        if (!Has(copies_, *c)) {
            copies_.push_back({c->arg, c->layout.axis});
            copyOf_.push_back({copies_.back(), std::move(sources)});
            continue;
        }
        for (Copy& copy : copyOf_) {
            if (!copy.self.Of(*c)) continue;
            std::vector<Key> left;
            for (const Key& k : copy.sources)
                if (std::find(sources.begin(), sources.end(), k) != sources.end()) left.push_back(k);
            // Filled from none of the views it was before: the camera has
            // changed, and what fills it now is what counts.
            copy.sources = left.empty() ? std::move(sources) : std::move(left);
            break;
        }
    }
    Decide();
}

void ViewFitter::Decide() {
    const auto counts = [this](const Candidate& c) { return c.streak >= kStreak && !Has(copies_, c); };
    std::vector<Key> sources;
    for (const Copy& copy : copyOf_)
        for (const Key& k : copy.sources)
            if (std::find(sources.begin(), sources.end(), k) == sources.end())
                sources.push_back(k);
    const Candidate* pick = nullptr;
    if (!copyOf_.empty()) {
        // A working copy: the view is its source, once one alone is left.
        if (sources.size() != 1) return;
        for (const Candidate& c : candidates_)
            if (sources.front().Of(c) && counts(c)) pick = &c;
        if (!pick) return;
    } else {
        // No copy: each argument's first layout.
        std::vector<const Candidate*> held, moved;
        for (std::size_t i = 0; i < names_.size(); ++i) {
            const Candidate* first = nullptr;
            for (const Candidate& c : candidates_)
                if (c.arg == i && (!first || c.layout.axis < first->layout.axis)) first = &c;
            if (!first || first->streak < kStreak) continue;
            held.push_back(first);
            if (first->seen.size() >= 2) moved.push_back(first);
        }
        // The same pose in two arguments may be a working copy and its
        // source, until marking shows it is not.
        if (std::any_of(candidates_.begin(), candidates_.end(), [this](const Candidate& c) { return Paired(c); })) return;
        if (held.size() == 1) pick = held.front();
        else if (moved.size() == 1) pick = moved.front();
        // Several arguments holding the same moving view (Indiana Jones
        // passes Render the view in rcx and two structs that carry copies of
        // it): the first argument's, the one Render copies its working view from.
        else if (moved.size() > 1 && std::all_of(moved.begin(), moved.end(), [&](const Candidate* c) {
                     return c->atCall == moved.front()->atCall;
                 }))
            pick = moved.front();
        else return;
    }
    chosen_ = static_cast<int>(pick->arg);
    layout_ = pick->layout;
}

std::vector<std::string> ViewFitter::Describe() const {
    std::vector<std::string> out;
    for (const Candidate& c : candidates_) {
        std::string s = names_.at(c.arg) + ": " + c.layout.Describe() + ", held " + std::to_string(c.streak) + " calls";
        if (c.seen.size() >= 2) s += ", moved";
        if (c.marks) s += ", marked " + std::to_string(c.marks) + " times";
        if (Has(copies_, c)) s += ", changed by the call (a working copy)";
        if (std::any_of(copyOf_.begin(), copyOf_.end(), [&](const Copy& k) { return Has(k.sources, c); }))
            s += ", what a working copy is filled from";
        out.push_back(std::move(s));
    }
    return out;
}

}  // namespace uht::idtech
