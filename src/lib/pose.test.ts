// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { describe, expect, it, vi } from "vitest";
import { PoseFeed } from "./pose";

describe("PoseFeed", () => {
  it("tells its listeners only when the pose changes, until they leave", () => {
    const feed = new PoseFeed();
    const heard = vi.fn();
    const leave = feed.subscribe(heard);
    const p = { x: 1, y: 2, z: 3, yaw: 4, pitch: 5, roll: 6 };
    feed.set(p);
    feed.set({ ...p });
    expect(heard).toHaveBeenCalledTimes(1);
    feed.set({ ...p, roll: 7 });
    feed.set(null);
    feed.set(null);
    expect(heard).toHaveBeenCalledTimes(3);
    leave();
    feed.set(p);
    expect(heard).toHaveBeenCalledTimes(3);
    expect(feed.current).toEqual(p);
  });
});
