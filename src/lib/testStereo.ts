// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import type { StereoSettings, VrSettings } from "./ipc";

/** For tests: the 3D settings as they are before any is set. */
export function stereoOff(): StereoSettings {
  return {
    enabled: false,
    output: "half-side-by-side",
    depth: 2,
    pop_out: 1,
    hud_depth: 0,
    swap_eyes: false,
    set: { output: false, depth: false, pop_out: false, hud_depth: false },
    unwritten: null,
  };
}

/** The same for VR. */
export function vrOff(): VrSettings {
  return { enabled: false, mode: "inside", headset_tracking: true, key: "Home, Ctrl+Shift+V", resolution: 100, automatic_resolution: true, turn_at: 15, height: 0, set: { mode: false, key: false, resolution: false, turn_at: false, height: false } };
}
