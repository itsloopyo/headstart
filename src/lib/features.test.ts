// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { describe, expect, it } from "vitest";
import { featureTitle } from "./features";

describe("featureTitle", () => {
  it("names the shared features in the player's words", () => {
    expect(featureTitle({ name: "lean-collision", off: null, why: null, renderer: null, failed: false })).toBe("Leaning stops at walls");
    expect(featureTitle({ name: "stereo", off: null, why: null, renderer: null, failed: false })).toBe("The game can be drawn in 3D");
  });

  it("shows a feature it has no title for as the backend named it", () => {
    expect(featureTitle({ name: "wheel-spin", off: "not found", why: null, renderer: null, failed: true })).toBe("wheel-spin");
  });
});
