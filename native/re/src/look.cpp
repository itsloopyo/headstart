// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "look.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace uht::re::look {
namespace {

constexpr double kDegPerRad = 57.29577951308232;
constexpr double kFullTurnDeg = 360.0;
// How far a sample may sit from the others under a scale that fits.
constexpr double kFitDeg = 1.5;
constexpr std::size_t kKeepSamples = 8;

// A turn ends once the field has moved less than this for kStillSeconds.
constexpr double kStillField = 1e-6;
constexpr double kStillSeconds = 0.3;
// A turn longer than this is dropped: the field never came to rest.
constexpr double kLongestTurn = 3.0;
constexpr double kMinCounts = 100;
// The share of a turn's counts that go one way.
constexpr double kOneWay = 0.8;
constexpr std::size_t kKeepTurns = 7;
// How far each of the three latest turns may sit from their median.
constexpr double kAgree = 0.2;
constexpr std::ptrdiff_t kAgreeTurns = 3;

double Median(std::vector<double> v) {
    std::sort(v.begin(), v.end());
    const std::size_t n = v.size();
    return n % 2 ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
}

}  // namespace

double Wrap(double angle, double period) { return angle - period * std::floor(angle / period + 0.5); }

double LimitTurn(double deltaDeg, double seconds, double degPerSecond) {
    const double most = degPerSecond * seconds;
    return std::clamp(deltaDeg, -most, most);
}

double EaseShare(double share, bool on, double seconds, double overSeconds) {
    return on ? std::min(1.0, share + seconds / overSeconds) : 0.0;
}

double ContinueTurn(double wholeDeg, double lastDeg) { return lastDeg + std::remainder(wholeDeg - lastDeg, 360.0); }

void AngleMap::Add(double field, double worldDeg) {
    if (known_ || failed_) return;
    samples_.emplace_back(field, worldDeg);
    if (samples_.size() > kKeepSamples) samples_.pop_front();
    Decide();
}

// The scales that fit every sample but the one at `skip` (none skipped for
// -1), each with the offset it asks for.
std::vector<std::pair<double, double>> AngleMap::Fits(std::ptrdiff_t skip) const {
    std::vector<std::pair<double, double>> fits;
    std::vector<std::pair<double, double>> kept;
    for (std::size_t i = 0; i < samples_.size(); ++i)
        if (static_cast<std::ptrdiff_t>(i) != skip) kept.push_back(samples_[i]);
    for (const double scale : {1.0, -1.0, kDegPerRad, -kDegPerRad}) {
        // The offset each sample asks for, about the first one's.
        const double base = Wrap(kept.front().second - scale * kept.front().first, kFullTurnDeg);
        double sum = 0, worst = 0;
        for (const auto& [field, world] : kept) sum += Wrap(world - scale * field - base, kFullTurnDeg);
        const double mean = sum / static_cast<double>(kept.size());
        for (const auto& [field, world] : kept) worst = std::max(worst, std::fabs(Wrap(world - scale * field - base, kFullTurnDeg) - mean));
        if (worst <= kFitDeg) fits.emplace_back(scale, Wrap(base + mean, kFullTurnDeg));
    }
    return fits;
}

void AngleMap::Decide() {
    double low = 0, high = 0;
    const double first = samples_.front().second;
    for (const auto& [field, world] : samples_) {
        const double d = Wrap(world - first, kFullTurnDeg);
        low = std::min(low, d);
        high = std::max(high, d);
    }
    if (high - low < minSpread_) return;
    const auto fits = Fits(-1);
    if (fits.size() == 1) {
        known_ = true;
        scale_ = fits[0].first;
        offset_ = fits[0].second;
        return;
    }
    if (!fits.empty()) return;
    // One sample off the rest (taken as the camera settled somewhere odd) is
    // dropped; the field fails only when no single sample explains the misfit.
    if (samples_.size() >= 4)
        for (std::size_t i = 0; i < samples_.size(); ++i)
            if (Fits(static_cast<std::ptrdiff_t>(i)).size() == 1) {
                samples_.erase(samples_.begin() + static_cast<std::ptrdiff_t>(i));
                return;
            }
    if (samples_.size() >= kKeepSamples) failed_ = true;
}

double AngleMap::ToField(double worldDeg) const { return (worldDeg - offset_) / scale_; }

std::string AngleMap::Samples() const {
    std::string out;
    char item[64];
    for (const auto& [field, world] : samples_) {
        std::snprintf(item, sizeof item, "%s%.4f at %.2f", out.empty() ? "" : ", ", field, world);
        out += item;
    }
    return out;
}

void MouseScale::Frame(double counts, double response, double seconds) {
    if (counts != 0) {
        if (!inTurn_) {
            inTurn_ = true;
            sumCounts_ = sumAbsCounts_ = sumResponse_ = stillFor_ = 0;
            turnFor_ = 0;
        }
        sumCounts_ += counts;
        sumAbsCounts_ += std::fabs(counts);
        stillFor_ = 0;
    }
    if (!inTurn_) return;
    sumResponse_ += response;
    turnFor_ += seconds;
    if (counts == 0) stillFor_ = std::fabs(response) < kStillField ? stillFor_ + seconds : 0;
    if (turnFor_ > kLongestTurn) {
        inTurn_ = false;
        return;
    }
    if (stillFor_ >= kStillSeconds) CloseTurn();
}

void MouseScale::Reset() { inTurn_ = false; }

void MouseScale::CloseTurn() {
    inTurn_ = false;
    if (sumAbsCounts_ < kMinCounts || std::fabs(sumCounts_) < kOneWay * sumAbsCounts_) return;
    const double ratio = sumResponse_ / sumCounts_;
    if (ratio == 0 || !std::isfinite(ratio)) return;
    ratios_.push_back(ratio);
    if (ratios_.size() > kKeepTurns) ratios_.erase(ratios_.begin());
    if (std::ssize(ratios_) < kAgreeTurns) return;
    const std::vector<double> latest(ratios_.end() - kAgreeTurns, ratios_.end());
    const double mid = Median(latest);
    bool agree = true;
    for (const double r : latest) agree = agree && std::fabs(r - mid) <= kAgree * std::fabs(mid);
    if (!agree) return;
    // Taken again whenever three agree, so a change to the game's mouse speed
    // is followed from its third turn.
    known_ = true;
    perCount_ = mid;
}

}  // namespace uht::re::look
