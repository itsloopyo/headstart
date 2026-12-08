// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view_dev.h"

#include <cstdio>
#include <string>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/os/module_paths.h>

#include "cull.h"
#include "projection.h"

namespace uht::criterion::view_dev {
namespace {

namespace log = ::cameraunlock::logging;

constexpr int kSeenLogged = 48;
// The census is logged every this many frames.
constexpr unsigned kCensusFrames = 300;

struct Seen {
    unsigned reg;
    int kind;
};
Seen g_seen[kSeenLogged];
int g_seenCount = 0;
unsigned g_kinds[3] = {};
unsigned g_kindsFrame = 0;

}  // namespace

void NoteUpload(const float* p, unsigned reg, unsigned frame) {
    if (!(projection::IsPerspective(p) || projection::IsPacked(p))) return;
    const int kind = projection::IsPacked(p) ? 2 : projection::IsSquare(p) ? 1 : 0;
    static const char* const kNames[] = {"projection", "square projection", "packed transform"};
    ++g_kinds[kind];
    if (frame / kCensusFrames != g_kindsFrame / kCensusFrames) {
        log::Line("view: dev uploads since frame %u: %u projections, %u square, %u packed", g_kindsFrame, g_kinds[0], g_kinds[1], g_kinds[2]);
        g_kinds[0] = g_kinds[1] = g_kinds[2] = 0;
        g_kindsFrame = frame;
    }
    for (int i = 0; i < g_seenCount; ++i)
        if (g_seen[i].reg == reg && g_seen[i].kind == kind) return;
    if (g_seenCount == kSeenLogged) return;
    g_seen[g_seenCount++] = {reg, kind};
    log::Line("view: dev first %s to c%u at frame %u: [%g %g %g %g] [%g %g %g %g] [%g %g %g %g] [%g %g %g %g]", kNames[kind], reg, frame, p[0],
              p[1], p[2], p[3], p[4], p[5], p[6], p[7], p[8], p[9], p[10], p[11], p[12], p[13], p[14], p[15]);
}

Knobs::Knobs() : path_(cameraunlock::os::SelfModuleDirectory() + L"\\UniversalHeadTracking.dev.txt") {}

void Knobs::ReadIfChanged() {
    WIN32_FILE_ATTRIBUTE_DATA a{};
    if (!GetFileAttributesExW(path_.c_str(), GetFileExInfoStandard, &a)) return;
    if (CompareFileTime(&a.ftLastWriteTime, &time_) == 0) return;
    time_ = a.ftLastWriteTime;
    FILE* f = _wfopen(path_.c_str(), L"r");
    if (!f) return;
    char line[256];
    while (std::fgets(line, sizeof line, f)) {
        char name[64] = {};
        double v = 0;
        if (std::sscanf(line, "%63s %lf", name, &v) < 2) {
            if (name[0]) log::Line("view: dev knob line '%s' has no value", name);
            continue;
        }
        if (std::string(name) == "cull") cull::SetEnabled(v != 0);
        else log::Line("view: dev knob '%s' is not one the backend knows", name);
    }
    std::fclose(f);
}

}  // namespace uht::criterion::view_dev
