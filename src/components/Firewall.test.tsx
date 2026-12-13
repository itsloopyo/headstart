// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// @vitest-environment jsdom
import { act } from "react";
import { createRoot, type Root } from "react-dom/client";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import type { TrackerView } from "@/lib/ipc";

const ipcMock = vi.hoisted(() => ({ firewallState: vi.fn(), allowThroughFirewall: vi.fn() }));
vi.mock("@/lib/ipc", () => ({ ipc: ipcMock }));
const windowState = vi.hoisted(() => ({ shown: true }));
vi.mock("@/lib/windowShown", () => ({ useWindowShown: () => ({ ...windowState }) }));

import { Firewall } from "./Firewall";

(globalThis as { IS_REACT_ACT_ENVIRONMENT?: boolean }).IS_REACT_ACT_ENVIRONMENT = true;

let container: HTMLDivElement;
let root: Root;

beforeEach(() => {
  vi.useFakeTimers({ toFake: ["setInterval", "clearInterval"] });
  container = document.createElement("div");
  root = createRoot(container);
  ipcMock.firewallState.mockReset().mockResolvedValue({ state: "closed" });
  ipcMock.allowThroughFirewall.mockReset();
  windowState.shown = true;
});

afterEach(() => {
  act(() => root.unmount());
  vi.useRealTimers();
});

const tracker = (live: boolean, port = 4242): TrackerView => ({
  port,
  error: null,
  stopped: false,
  for_page: true,
  idle: false,
  state: { port, pose: null, packets: live ? 9 : 0, live, recenters: 0, short_datagrams: 0, source: null, forward_ports: [] },
  players: [],
  smoothing_error: null,
});

const show = (view: TrackerView) => act(async () => root.render(<Firewall tracker={view} />));
const wait = (ms: number) => act(async () => void vi.advanceTimersByTime(ms));
const press = () => act(async () => container.querySelector("button")!.click());

describe("the Tracker page's firewall notice", () => {
  it("looks only once nothing has arrived for six seconds", async () => {
    await show(tracker(false));
    await wait(5900);
    expect(ipcMock.firewallState).not.toHaveBeenCalled();
    await wait(100);
    expect(container.textContent).toContain("Windows Firewall may be keeping other devices");
  });

  it("stays quiet while a tracker is live, the port is closed or the window is hidden", async () => {
    await show(tracker(true));
    await wait(20000);
    await show({ ...tracker(false), state: null });
    await wait(20000);
    windowState.shown = false;
    await show(tracker(false));
    await wait(20000);
    expect(ipcMock.firewallState).not.toHaveBeenCalled();
    expect(container.textContent).toBe("");
  });

  it("goes when a tracker arrives, or the firewall is changed elsewhere", async () => {
    await show(tracker(false));
    await wait(6000);
    await show(tracker(true));
    expect(container.textContent).toBe("");
    await show(tracker(false));
    await wait(6000);
    expect(container.querySelector("button")).not.toBeNull();
    ipcMock.firewallState.mockResolvedValue({ state: "open" });
    await wait(6000);
    expect(container.textContent).toBe("");
  });

  it("looks again for a new port, and drops what it heard about the old one", async () => {
    await show(tracker(false));
    await wait(6000);
    let late = (_: unknown) => {};
    ipcMock.firewallState.mockReturnValue(new Promise((done) => (late = done)));
    await wait(6000);
    await show(tracker(false, 5555));
    await act(async () => late({ state: "closed" }));
    expect(container.textContent).toBe("");
    const before = ipcMock.firewallState.mock.calls.length;
    await wait(6000);
    expect(ipcMock.firewallState.mock.calls.length).toBe(before + 1);
  });

  it("lets HeadStart through and goes", async () => {
    ipcMock.allowThroughFirewall.mockResolvedValue({ state: "open" });
    await show(tracker(false));
    await wait(6000);
    await press();
    expect(ipcMock.allowThroughFirewall).toHaveBeenCalledOnce();
    expect(container.textContent).toBe("");
  });

  it("does not look while Windows asks, so the answer is not overtaken", async () => {
    let answer = (_: unknown) => {};
    ipcMock.allowThroughFirewall.mockReturnValue(new Promise((done) => (answer = done)));
    await show(tracker(false));
    await wait(6000);
    await press();
    await wait(30000);
    expect(ipcMock.firewallState).toHaveBeenCalledOnce();
    expect(container.querySelector("button")!.disabled).toBe(true);
    await act(async () => answer({ state: "open" }));
    expect(container.textContent).toBe("");
  });

  it("says when the permission prompt was closed, and can be pressed again", async () => {
    ipcMock.allowThroughFirewall.mockRejectedValue({ key: "tracker.firewall.prompt_closed" });
    await show(tracker(false));
    await wait(6000);
    await press();
    expect(container.querySelector('[role="alert"]')!.textContent).toBe("HeadStart could not change Windows Firewall.The permission prompt was closed, so Windows Firewall was not changed.");
    expect(container.querySelector("button")!.disabled).toBe(false);
  });

  it("names a rule someone made, and offers no button for what it cannot change", async () => {
    for (const [state, said] of [
      [{ state: "rule", name: "No phones" }, 'The Windows Firewall rule "No phones"'],
      [{ state: "all_blocked" }, "blocking all incoming connections"],
      [{ state: "managed" }, "managed by your organization"],
    ] as const) {
      ipcMock.firewallState.mockResolvedValue(state);
      await show(tracker(false));
      await wait(6000);
      expect(container.textContent).toContain(said);
      expect(container.querySelector("button")).toBeNull();
    }
  });
});
