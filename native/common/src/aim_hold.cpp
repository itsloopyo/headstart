// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "aim_hold.h"

#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <vector>

#include <cameraunlock/logging/file_log.h>

#include "feature_log.h"

namespace uht::hold {
namespace {

namespace log = ::cameraunlock::logging;

struct Part {
    std::string name;
    bool ready = true;
    std::string why;
    // GetTickCount64 when a brief hold lets go by itself; 0 for a hold that waits for Ready.
    std::uint64_t until = 0;
    // Waiting: GetTickCount64 of the last call, 0 for a part that does not wait, and how long
    // its calls add up to.
    std::uint64_t waitingSince = 0, waited = 0;
    // Held by Require, Waiting or Missing, so its release writes the feature on line.
    bool announce = false;
    // The reasons brief holds have logged, so a reason is logged once however the
    // holds from several places take turns.
    std::vector<std::string> briefWhys;
};

SRWLOCK g_lock = SRWLOCK_INIT;
// Taken round a change and what it says, so the log reads in the order the changes were
// made; NotInPlace never says anything and does not take it.
SRWLOCK g_sayLock = SRWLOCK_INIT;
std::vector<Part> g_parts;
// How many parts hold the pose, so a frame with none holding takes no lock.
std::atomic<int> g_holding{0};

// What a change under the lock has to say, written once the lock is let go.
struct Said {
    std::string held, why, released, on, off, offWhy;
    bool waits = false;
    void Write() const {
        if (!held.empty() && waits)
            log::Line("aim part: %s waits (%s); head tracking goes on without it", held.c_str(), why.c_str());
        else if (!held.empty())
            log::Line("aim part: %s not in place (%s); head tracking goes on without it", held.c_str(), why.c_str());
        if (!off.empty()) feature::Off(off.c_str(), offWhy);
        if (!released.empty()) log::Line("aim part: %s in place", released.c_str());
        if (!on.empty()) feature::On(on.c_str());
    }
};

Part& Find(const std::string& name) {
    for (Part& p : g_parts)
        if (p.name == name) return p;
    return g_parts.emplace_back(Part{name});
}

// Puts `part` out of place for `why`; says only a change. Lock held.
bool Hold(Part& part, const std::string& why, bool say, Said& said) {
    if (!part.ready && part.why == why) return false;
    if (part.ready) g_holding.fetch_add(1, std::memory_order_relaxed);
    part.ready = false;
    part.why = why;
    if (say) said.held = part.name, said.why = why;
    return true;
}

// Puts `part` back in place; says only a change, and nothing for a brief hold. Lock held.
void Release(Part& part, Said& said) {
    if (part.ready) return;
    const bool brief = part.until != 0;
    part.ready = true;
    part.why.clear();
    part.until = 0;
    part.waitingSince = 0;
    g_holding.fetch_sub(1, std::memory_order_relaxed);
    if (!brief) said.released = part.name;
    if (part.announce) said.on = part.name;
    part.announce = false;
}

// A part held briefly or waiting that is now held until Ready: its reason is forgotten, so
// the hold that follows is said even for the same reason. Lock held.
void EndBrief(Part& part) {
    if (!part.until && !part.waitingSince) return;
    part.until = 0;
    part.waitingSince = 0;
    part.why.clear();
}

}  // namespace

void Require(const std::string& part) {
    Said said;
    AcquireSRWLockExclusive(&g_sayLock);
    AcquireSRWLockExclusive(&g_lock);
    Part& p = Find(part);
    if (p.ready || p.until) {
        EndBrief(p);
        Hold(p, "not installed yet", true, said);
        p.announce = true;
    }
    ReleaseSRWLockExclusive(&g_lock);
    said.Write();
    ReleaseSRWLockExclusive(&g_sayLock);
}

void Ready(const std::string& part) {
    if (g_holding.load(std::memory_order_relaxed) == 0) return;
    Said said;
    AcquireSRWLockExclusive(&g_sayLock);
    AcquireSRWLockExclusive(&g_lock);
    // Brief misses end here too, since nothing in play asks NotInPlace, so a part ready on
    // every frame takes no lock once they are over.
    const std::uint64_t now = GetTickCount64();
    for (Part& p : g_parts)
        if (p.until && now >= p.until) Release(p, said);
    Release(Find(part), said);
    ReleaseSRWLockExclusive(&g_lock);
    said.Write();
    ReleaseSRWLockExclusive(&g_sayLock);
}

void Installed(const std::string& part) {
    Said said;
    AcquireSRWLockExclusive(&g_sayLock);
    AcquireSRWLockExclusive(&g_lock);
    Part& p = Find(part);
    const bool announced = p.announce;
    Release(p, said);
    ReleaseSRWLockExclusive(&g_lock);
    if (!announced) said.on = part;
    said.Write();
    ReleaseSRWLockExclusive(&g_sayLock);
}

void Missing(const std::string& part, const std::string& why) {
    Said said;
    AcquireSRWLockExclusive(&g_sayLock);
    AcquireSRWLockExclusive(&g_lock);
    Part& p = Find(part);
    EndBrief(p);
    p.announce = true;
    if (Hold(p, why, true, said)) said.off = part, said.offWhy = why;
    ReleaseSRWLockExclusive(&g_lock);
    said.Write();
    ReleaseSRWLockExclusive(&g_sayLock);
}

void Waiting(const std::string& part, const std::string& why, std::uint64_t patienceMs) {
    Said said;
    bool lost = false;
    AcquireSRWLockExclusive(&g_sayLock);
    AcquireSRWLockExclusive(&g_lock);
    Part& p = Find(part);
    const std::uint64_t now = GetTickCount64();
    if (p.ready || p.until || p.why != why) {
        EndBrief(p);
        p.announce = true;
        p.waitingSince = now;
        p.waited = 0;
        Hold(p, why, true, said);
        said.waits = true;
    } else if (p.waitingSince) {
        const std::uint64_t gap = now - p.waitingSince;
        if (gap <= kWaitGapMs) p.waited += gap;
        p.waitingSince = now;
        lost = p.waited >= patienceMs;
    }
    ReleaseSRWLockExclusive(&g_lock);
    said.Write();
    ReleaseSRWLockExclusive(&g_sayLock);
    if (lost) Missing(part, why);
}

void HoldBriefly(const std::string& part, const std::string& why, std::uint64_t ms) {
    Said said;
    AcquireSRWLockExclusive(&g_sayLock);
    AcquireSRWLockExclusive(&g_lock);
    Part& p = Find(part);
    if (p.ready || p.until) {
        const bool fresh = std::find(p.briefWhys.begin(), p.briefWhys.end(), why) == p.briefWhys.end();
        if (fresh) p.briefWhys.push_back(why);
        Hold(p, why, fresh, said);
        p.until = GetTickCount64() + ms;
    }
    ReleaseSRWLockExclusive(&g_lock);
    if (!said.held.empty())
        said.why += "; out again on each frame it is missing, which is not logged";
    said.Write();
    ReleaseSRWLockExclusive(&g_sayLock);
}

void Retry::Failed(const std::string& why) {
    if (held_) return;
    trying_ = false;
    const std::uint64_t now = GetTickCount64();
    const std::uint64_t longest = 30 * firstMs_;
    waitMs_ = releasedAt_ && now - releasedAt_ < longest ? std::min(waitMs_ * 2, longest) : firstMs_;
    retryAt_ = now + waitMs_;
    held_ = true;
    Missing(part_, why + "; tried again after " + std::to_string(waitMs_) + " ms");
}

void Retry::Tick() {
    if (!held_ || GetTickCount64() < retryAt_) return;
    held_ = false;
    trying_ = true;
    releasedAt_ = GetTickCount64();
    Said unsaid;
    AcquireSRWLockExclusive(&g_sayLock);
    AcquireSRWLockExclusive(&g_lock);
    Part& p = Find(part_);
    p.announce = false;
    Release(p, unsaid);
    ReleaseSRWLockExclusive(&g_lock);
    log::Line("aim part: %s tried again", part_.c_str());
    ReleaseSRWLockExclusive(&g_sayLock);
}

void Retry::Worked() {
    if (!trying_) return;
    trying_ = false;
    feature::On(part_.c_str());
}

std::string NotInPlace(bool* brief) {
    if (brief) *brief = false;
    if (g_holding.load(std::memory_order_relaxed) == 0) return {};
    std::string held;
    bool onlyBrief = true;
    Said said;
    const std::uint64_t now = GetTickCount64();
    AcquireSRWLockExclusive(&g_lock);
    for (Part& p : g_parts) {
        if (p.until && now >= p.until) Release(p, said);
        if (p.ready) continue;
        if (!p.until) onlyBrief = false;
        if (!held.empty()) held += "; ";
        held += "the " + p.name + " is not in place (" + p.why + ")";
    }
    ReleaseSRWLockExclusive(&g_lock);
    said.Write();
    if (brief) *brief = !held.empty() && onlyBrief;
    return held;
}

void ResetForTest() {
    AcquireSRWLockExclusive(&g_lock);
    g_parts.clear();
    g_holding.store(0, std::memory_order_relaxed);
    ReleaseSRWLockExclusive(&g_lock);
}

}  // namespace uht::hold
