// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "rw_copies.h"

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>

#include "memory.h"
#include "rw_live.h"

namespace uht::rw::copies {

namespace log = cameraunlock::logging;

void Poser::Pose(const std::vector<profile::CameraCopy>& copies, const Affine& reference, const Affine& delta, double unitsPerMetre,
                 const char* camera, double headYaw, double headPitch, std::vector<Write>& writes) {
    const double tolerance = 0.05 * unitsPerMetre;
    held_.resize(copies.size());
    changesLogged_.resize(copies.size(), 0);
    loggedUnwritable_.resize(copies.size(), false);
    for (std::size_t i = 0; i < copies.size(); ++i) {
        const profile::CameraCopy& c = copies[i];
        const std::uintptr_t at = live::AddressOf(c.value);
        if (!at || !cameraunlock::memory::RangeWritable(at, sizeof(Matrix))) {
            if (!loggedUnwritable_[i]) {
                loggedUnwritable_[i] = true;
                log::Line("view: %s is at %p, which cannot be written; it keeps the clean view while it is", c.value.c_str(),
                          reinterpret_cast<void*>(at));
            }
            continue;
        }
        auto* m = reinterpret_cast<Matrix*>(at);
        const Affine copy = FromMatrix(*m);
        const bool holds = CopyMatches(copy, c.toWorld, reference, tolerance);
        if (held_[i] != holds) {
            held_[i] = holds;
            constexpr int kChangesLogged = 20;
            if (changesLogged_[i] < kChangesLogged) {
                ++changesLogged_[i];
                if (holds)
                    log::Line("view: %s holds the %s %s, so it is posed with the view (head yaw %.1f pitch %.1f)", c.value.c_str(),
                              camera, c.toWorld ? "to world" : "to camera", headYaw, headPitch);
                else
                    log::Line("view: %s does not hold the %s %s (eye %.2f %.2f %.2f, head yaw %.1f pitch %.1f), "
                              "so it keeps the clean view",
                              c.value.c_str(), camera, c.toWorld ? "to world" : "to camera", reference.t.x, reference.t.y,
                              reference.t.z, headYaw, headPitch);
                if (changesLogged_[i] == kChangesLogged)
                    log::Line("view: %s has had %d lines on whether it holds the camera; further changes are not logged",
                              c.value.c_str(), kChangesLogged);
            }
        }
        if (!holds) continue;
        Write w;
        w.at = m;
        w.before = *m;
        w.after = w.before;
        ToMatrix(PosedCopy(copy, c.toWorld, delta), w.after);
        *m = w.after;
        writes.push_back(w);
    }
}

}  // namespace uht::rw::copies
