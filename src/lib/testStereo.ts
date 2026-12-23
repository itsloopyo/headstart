// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import type { StereoSettings } from "./ipc";

/** For tests: the 3D settings as they are before any is set. */
export function stereoOff(): StereoSettings {
  return {
    enabled: false,
    output: "half-side-by-side",
    depth: 2,
    pop_out: 1,
    hud_depth: 0,
    swap_eyes: false,
    headset_tracking: true,
    set: { output: false, depth: false, pop_out: false, hud_depth: false },
    unwritten: null,
  };
}
