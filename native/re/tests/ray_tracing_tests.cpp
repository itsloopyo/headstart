// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "check.h"
#include "ray_tracing.h"

// The player's own choice holds with one eye, also one made while there were two.
void RunRayTracingTests() {
    uht::re::ray_tracing::Held held;
    CHECK(held.Answer(true) && !held.Answer(false));
    CHECK(held.Hold(true) && !held.Hold(true));
    CHECK(!held.Answer(true) && !held.Answer(false));
    bool field = true, seen = true;
    uht::re::ray_tracing::During(field, held.Answer(field), [&] { seen = field; });
    CHECK(!seen && field);
    CHECK(held.Hold(false) && !held.Hold(false));
    CHECK(held.Answer(true) && !held.Answer(false));
}
