// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view_cull_fit.h"

#include <Windows.h>

#include <cmath>
#include <cstdint>
#include <cstring>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/logging/log_limit.h>

#include "live.h"
#include "view_state.h"

namespace uht::gamebryo::view::cull_fit {
namespace {

namespace log = cameraunlock::logging;

// The side planes the culling process last built from the posed world
// camera at its own lens this frame, and how far they lay from the view
// the camera held at Present over the frames since the last report.
float g_sides[16]{};
float g_lens[4]{};
bool g_valid = false;
PlaneFit g_worstFit;
double g_worstTurn = 0;
unsigned g_fitFrames = 0;
unsigned g_uncheckedFrames = 0;
unsigned g_unposedFrames = 0;
ULONGLONG g_loggedAt = 0;
// Measure runs only for the log, so it stops once the fit reports are spent.
// A report with no planes to compare has a cap of its own, so a stretch of
// those does not use up the fit's.
log::LogLimit g_fitReports{12};
log::LogLimit g_emptyReports{4};

void Measure() {
    if (!g->hasRotation) return;
    if (!g_valid) {
        ++g_uncheckedFrames;
        return;
    }
    if (!StillPosed(g->matrix) || !PositionStillPosed(g->position)) {
        ++g_unposedFrames;
        return;
    }
    const PlaneFit fit = SidePlanesFit(g_sides, g->matrix, g->position, g_lens);
    if (!(fit.degrees <= g_worstFit.degrees)) g_worstFit.degrees = fit.degrees;
    if (!(fit.units <= g_worstFit.units)) g_worstFit.units = fit.units;
    const double turned =
        std::acos(std::fmin(1.0, static_cast<double>(V3::Dot(Axis(g->before, 0), Axis(g->after, 0))))) * 180.0 / kPi;
    g_worstTurn = std::fmax(g_worstTurn, turned);
    ++g_fitFrames;
}

}  // namespace

void Culled(const void* planes, const float lens[4]) {
    if (g_fitReports.Spent()) return;
    std::memcpy(g_sides, static_cast<const std::uint8_t*>(planes) + live::L().sidePlanes, sizeof(g_sides));
    std::memcpy(g_lens, lens, sizeof(g_lens));
    g_valid = true;
}

void Forget() { g_valid = false; }

void AtPresent() {
    if (g_fitReports.Spent()) return;
    Measure();
    const ULONGLONG now = GetTickCount64();
    if (now - g_loggedAt < kReportEveryMs) return;
    g_loggedAt = now;
    if (g_fitFrames == 0 && g_uncheckedFrames == 0 && g_unposedFrames == 0) return;
    if (g_fitFrames == 0) {
        if (const char* more = g_emptyReports.Take())
            log::Line("cull: no posed frame in the last 5 s had planes to compare (%u posed frames with no cull at the posed "
                      "lens, %u with the pose already off at Present)%s", g_uncheckedFrames, g_unposedFrames, more);
    } else if (const char* more = g_fitReports.Take()) {
        log::Line("cull: the world camera's culling planes lie within %.4f degrees and %.3f units of the view it holds at "
                  "Present over %u frames in the last 5 s, the view turned up to %.1f degrees off the clean one (lens %.3f "
                  "%.3f %.3f %.3f; %u posed frames with no cull at the posed lens, %u with the pose already off at Present)%s",
                  g_worstFit.degrees, g_worstFit.units, g_fitFrames, g_worstTurn, g_lens[0], g_lens[1], g_lens[2], g_lens[3],
                  g_uncheckedFrames, g_unposedFrames, more);
    }
    g_worstFit = {};
    g_worstTurn = 0;
    g_fitFrames = 0;
    g_uncheckedFrames = 0;
    g_unposedFrames = 0;
}

}  // namespace uht::gamebryo::view::cull_fit
