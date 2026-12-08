// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// @vitest-environment jsdom
import { act } from "react";
import { createRoot, type Root } from "react-dom/client";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";

const ipc = vi.hoisted(() => ({ trackerState: vi.fn(), setTracking: vi.fn(), webcamState: vi.fn() }));
vi.mock("@/lib/ipc", () => ({ ipc }));

import { useTracker } from "./useTracker";
import { useWebcam } from "./useWebcam";
import type { PoseFeed } from "./pose";

(globalThis as { IS_REACT_ACT_ENVIRONMENT?: boolean }).IS_REACT_ACT_ENVIRONMENT = true;

let container: HTMLDivElement;
let root: Root;

let feed: PoseFeed | null = null;
function Probe({ shown }: { shown: boolean }) {
  feed = useTracker(shown).pose;
  useWebcam(shown);
  return null;
}

beforeEach(() => {
  vi.useFakeTimers();
  ipc.trackerState.mockReset();
  const pose = { x: 1, y: 2, z: 3, yaw: 4, pitch: 5, roll: 6 };
  const receiver = { port: 4242, pose, packets: 1, live: true, recenters: 0, short_datagrams: 0, source: "127.0.0.1:5000", forward_ports: [] };
  ipc.trackerState.mockResolvedValue({ port: 4242, error: null, stopped: false, for_page: false, idle: false, state: receiver, players: [], smoothing_error: null });
  ipc.webcamState.mockReset();
  ipc.webcamState.mockResolvedValue({ settings: {}, session: null });
  container = document.createElement("div");
  root = createRoot(container);
});

afterEach(() => {
  act(() => root.unmount());
  vi.useRealTimers();
});

describe("the tracker poll", () => {
  it("runs 30 times a second while the window is on screen, fills the pose, and stops while it is hidden", async () => {
    await act(async () => root.render(<Probe shown={true} />));
    expect(feed!.current).toEqual({ x: 1, y: 2, z: 3, yaw: 4, pitch: 5, roll: 6 });
    await act(async () => void vi.advanceTimersByTime(330));
    const shownCalls = ipc.trackerState.mock.calls.length;
    expect(shownCalls).toBeGreaterThanOrEqual(10);
    const webcamCalls = ipc.webcamState.mock.calls.length;
    expect(webcamCalls).toBe(2);
    await act(async () => root.render(<Probe shown={false} />));
    await act(async () => void vi.advanceTimersByTime(2000));
    expect(ipc.trackerState.mock.calls.length).toBe(shownCalls);
    expect(ipc.webcamState.mock.calls.length).toBe(webcamCalls);
    // Back on screen, both ask at once rather than at their next tick.
    await act(async () => root.render(<Probe shown={true} />));
    expect(ipc.trackerState.mock.calls.length).toBe(shownCalls + 1);
    expect(ipc.webcamState.mock.calls.length).toBe(webcamCalls + 1);
  });

  it("slows to 4 times a second while no tracker is sending, and speeds up once one is", async () => {
    const sending = await ipc.trackerState();
    ipc.trackerState.mockResolvedValue({ ...sending, state: null });
    ipc.trackerState.mockClear();
    await act(async () => root.render(<Probe shown={true} />));
    await act(async () => void vi.advanceTimersByTime(1000));
    expect(ipc.trackerState).toHaveBeenCalledTimes(5);
    ipc.trackerState.mockResolvedValue(sending);
    await act(async () => void vi.advanceTimersByTime(250));
    ipc.trackerState.mockClear();
    await act(async () => void vi.advanceTimersByTime(330));
    expect(ipc.trackerState).toHaveBeenCalledTimes(10);
  });
});
