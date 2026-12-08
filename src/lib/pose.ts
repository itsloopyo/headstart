// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import type { Pose } from "./ipc";

const same = (a: Pose | null, b: Pose | null) =>
  a === b ||
  (a !== null && b !== null && a.x === b.x && a.y === b.y && a.z === b.z && a.yaw === b.yaw && a.pitch === b.pitch && a.roll === b.roll);

/** Player one's latest pose, and who to tell when it changes: the head view draws only then. */
export class PoseFeed {
  current: Pose | null = null;
  private listeners = new Set<() => void>();

  set(pose: Pose | null) {
    if (same(pose, this.current)) return;
    this.current = pose;
    this.listeners.forEach((l) => l());
  }

  subscribe(listener: () => void): () => void {
    this.listeners.add(listener);
    return () => {
      this.listeners.delete(listener);
    };
  }
}
