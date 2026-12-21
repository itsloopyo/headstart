// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <exception>
#include <string>
#include <utility>

// The parts that keep the aim, the crosshair or the held gun off the head: a crosshair
// mover, an aim or shot hook, a pick, a weapon pass. A part the profile asks for that is
// not in place is logged, with its feature off line, and head tracking goes on without
// it: the owner would rather track with the crosshair where the game puts it than lose
// tracking (2026-12-02, after three games stopped tracking for a part that missed).
// "Held" below means the part is out of place, never the head pose. A part the profile
// does not ask for, or says the game lacks, is never reported. Part names are the
// feature names: crosshair, aim, pick, weapon-view. Every call is safe from any thread.
namespace uht::hold {

// The profile asks for `part` and it is not installed yet: out of place until Ready.
void Require(const std::string& part);
// `part` is installed and working. A part that was out of place writes its feature on
// line; an install that was never out of place writes its own.
void Ready(const std::string& part);
// The install of `part` completed: Ready, and its feature on line written once either way.
void Installed(const std::string& part);
// `part` was not found, or stood down: out of place until Ready, and feature::Off says why.
void Missing(const std::string& part, const std::string& why);
// `part` waits for something the game has yet to make or load (its world, a manager): out of
// place until Ready, with no feature line, so the player is not warned of a failure. Ask on
// every frame or poll of play that needs it: once those add up to `patienceMs` for the same
// reason it is Missing. A gap of over kWaitGapMs between two calls (a menu) is not counted.
inline constexpr std::uint64_t kWaitGapMs = 5000;
inline constexpr std::uint64_t kPatienceMs = 60000;
void Waiting(const std::string& part, const std::string& why, std::uint64_t patienceMs = kPatienceMs);
// Runs `install` unless `missing` says what it needs was not found, then Installed, or Missing
// for `missing` or for what `install` threw. Never throws a std::exception on, so a part that
// misses cannot stop tracking. `install` leaves nothing in place when it throws. Whether
// the part is in.
template <class Install>
bool InstallOrMissing(const std::string& part, const std::string& missing, Install&& install) {
    std::string why = missing;
    if (why.empty()) {
        try {
            install();
        } catch (const std::exception& e) {
            why = e.what();
        }
    }
    if (!why.empty()) {
        Missing(part, why);
        return false;
    }
    Installed(part);
    return true;
}
// `part` failed for this frame only: out of place, and back by itself `ms` after the
// last call. A part out of place by Missing stays so. No feature line is written
// either way, and the line is logged the first time `part` fails briefly for each
// reason, not on every frame; its return is not logged.
inline constexpr std::uint64_t kBriefMs = 100;
void HoldBriefly(const std::string& part, const std::string& why, std::uint64_t ms = kBriefMs);

// A part whose check runs on posed frames (a call that throws on a posed frame, a matrix
// checked against the posed camera): a failure puts it out of place, and after a wait it
// is tried again. The wait starts at `firstMs` and doubles, to 30 times that, each time
// the part fails again within that longest wait of being tried. For one thread.
class Retry {
public:
    explicit Retry(std::string part, std::uint64_t firstMs = 10000) : part_(std::move(part)), firstMs_(firstMs) {}
    // Puts the part out of place for `why`, unless it is already.
    void Failed(const std::string& why);
    // Tries the part again once its wait is over, saying it is tried, not that it is in
    // place; on every frame, out of place or not.
    void Tick();
    // The part worked on a posed frame: its feature on line, once after each try.
    void Worked();
    bool Held() const { return held_; }

private:
    std::string part_;
    std::uint64_t firstMs_;
    bool held_ = false, trying_ = false;
    std::uint64_t waitMs_ = 0, retryAt_ = 0, releasedAt_ = 0;
};

// Which parts are out of place and why, empty while every part asked for is in place.
// `brief` is set when only brief failures put them out.
std::string NotInPlace(bool* brief = nullptr);

// Forgets every part, for a test.
void ResetForTest();

}  // namespace uht::hold
