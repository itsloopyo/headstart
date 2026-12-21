// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { describe, expect, it } from "vitest";
import { featureTitle } from "./features";

describe("featureTitle", () => {
  it("names the shared features in the player's words", () => {
    expect(featureTitle({ name: "lean-collision", off: null, failed: false })).toBe("Leaning stops at walls");
  });

  it("shows a feature it has no title for as the backend named it", () => {
    expect(featureTitle({ name: "wheel-spin", off: "not found", failed: true })).toBe("wheel-spin");
  });
});
