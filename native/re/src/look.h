// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <deque>
#include <string>
#include <utility>
#include <vector>

// What the first-person mouse look learns from the game while it plays, apart
// from the game, so the tests run it on made-up frames: how the camera
// controller's own yaw and pitch fields map onto where its camera looks, and how
// far the game turns those fields for one count of the mouse.
namespace uht::re::look {

// A controller angle field against the world angle its camera looks at, in
// degrees: world = scale * field + offset, the scale one of +1 or -1 (a field
// in degrees) or +57.3 or -57.3 (a field in radians). Learnt from samples taken
// while the camera is still, so the camera's own easing has caught up.
class AngleMap {
public:
    // `minSpreadDeg`: how far apart in world angle two samples must be before
    // the scale is decided.
    explicit AngleMap(double minSpreadDeg) : minSpread_(minSpreadDeg) {}

    // A sample of the field and the world angle, from a still camera.
    void Add(double field, double worldDeg);

    bool Known() const { return known_; }
    // Set when eight samples spread far enough and no scale fits them all,
    // nor all but any one: the field does not map onto the camera this way.
    bool Failed() const { return failed_; }
    double Scale() const { return scale_; }
    double Offset() const { return offset_; }
    double ToWorld(double field) const { return scale_ * field + offset_; }
    double ToField(double worldDeg) const;
    // Field units for one degree of world angle.
    double PerDegree() const { return 1.0 / scale_; }
    // The samples, for the log.
    std::string Samples() const;

private:
    void Decide();
    std::vector<std::pair<double, double>> Fits(std::ptrdiff_t skip) const;

    double minSpread_;
    std::deque<std::pair<double, double>> samples_;
    bool known_ = false;
    bool failed_ = false;
    double scale_ = 0;
    double offset_ = 0;
};

// How far the game turns a controller field for one count of a mouse source,
// from the counts the source gave and what the field did in the same frames.
// A turn of the mouse is summed from its first count until the field has been
// still for a while after the last, so the game's own easing has finished, and
// only a turn mostly one way counts. The answer is the median of the last few
// three turns, taken each time they agree.
class MouseScale {
public:
    // `counts`: what the source gave this frame; `response`: how far the field
    // moved this frame beyond what was written to it; `seconds`: the frame's
    // length.
    void Frame(double counts, double response, double seconds);

    // Forgets a turn under way, for a break in the frames it is given.
    void Reset();

    bool Known() const { return known_; }
    double PerCount() const { return perCount_; }
    std::size_t Turns() const { return ratios_.size(); }

private:
    void CloseTurn();

    double sumCounts_ = 0;
    double sumAbsCounts_ = 0;
    double sumResponse_ = 0;
    double stillFor_ = 0;
    double turnFor_ = 0;
    bool inTurn_ = false;
    std::vector<double> ratios_;
    bool known_ = false;
    double perCount_ = 0;
};

// A field angle in `period` (360 degrees, or 2 pi radians) brought within half
// a period of zero.
double Wrap(double angle, double period);

// The share of a yaw difference `deltaDeg` turned in `seconds` at most
// `degPerSecond`, keeping its sign.
double LimitTurn(double deltaDeg, double seconds, double degPerSecond);

// `share` (0 to 1) raised toward 1 while `on`, reaching it from 0 in
// `overSeconds`; 0 at once while not.
double EaseShare(double share, bool on, double seconds, double overSeconds);

// The turn `wholeDeg` (within 180 either way) written as the angle nearest
// `lastDeg` that ends in the same place, so a turn taken part way keeps to the
// side it was on: facing straight away it is 180 either way round, and the two
// would swap from frame to frame.
double ContinueTurn(double wholeDeg, double lastDeg);

}  // namespace uht::re::look
