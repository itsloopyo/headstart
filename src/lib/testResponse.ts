// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import type { Axis, AxisResponse, ResponseSideView, ResponseView } from "./ipc";

/** For tests: the webcam's response as the settings hold it before any is set. */
export function evenResponse(): Record<Axis, AxisResponse> {
  const even = (): AxisResponse => ({ sensitivity: 1, sensitivity_set: false, curve: { linked: true, pos: [], neg: [] } });
  return { yaw: even(), pitch: even(), roll: even(), x: even(), y: even(), z: even() };
}

/** For tests: what the card is given to draw for a turning axis before any response is set, as
 * src-tauri's webcam_response.rs answers. */
export function evenView(): ResponseView {
  const side = (): ResponseSideView => ({ even: true, handles: [{ x: 30, y: 30 }], points: 0, can_add: true, can_remove: false });
  return {
    sensitivity: 1,
    sensitivity_set: false,
    linked: true,
    limits: { input: 45, output: 180, single_point_min: 10, measure_min: 5 },
    neg: side(),
    pos: side(),
    samples: Array.from({ length: 97 }, (_, i) => ({ x: -45 + (90 * i) / 96, y: Math.abs(-45 + (90 * i) / 96) })),
    presets: ["even", "cockpit", "look-behind"],
    preset: "even",
    can_reset_axis: false,
    can_reset_all: false,
  };
}
