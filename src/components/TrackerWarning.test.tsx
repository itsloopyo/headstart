// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// @vitest-environment jsdom
import { act } from "react";
import { createRoot, type Root } from "react-dom/client";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import type { TrackerView } from "@/lib/ipc";

const ipcMock = vi.hoisted(() => ({ firewallState: vi.fn(), allowThroughFirewall: vi.fn(), retryTracker: vi.fn() }));
vi.mock("@/lib/ipc", () => ({ ipc: ipcMock }));
const changeSetting = vi.hoisted(() => vi.fn());
vi.mock("@/lib/settings", () => ({ changeSetting }));

import { TrackerWarning } from "./TrackerWarning";

(globalThis as { IS_REACT_ACT_ENVIRONMENT?: boolean }).IS_REACT_ACT_ENVIRONMENT = true;

let container: HTMLDivElement;
let root: Root;

beforeEach(() => {
  vi.useFakeTimers({ toFake: ["setInterval", "clearInterval"] });
  container = document.createElement("div");
  root = createRoot(container);
  ipcMock.firewallState.mockReset().mockResolvedValue({ state: "closed" });
  ipcMock.allowThroughFirewall.mockReset().mockResolvedValue({ state: "open" });
  ipcMock.retryTracker.mockReset().mockResolvedValue(undefined);
  changeSetting.mockReset().mockResolvedValue(undefined);
});

afterEach(() => {
  act(() => root.unmount());
  vi.useRealTimers();
});

/** As HeadStart opens with Auto head tracking on: nothing needs the port yet, so it is closed. */
const idle: TrackerView = { port: 4242, error: null, stopped: false, for_page: false, idle: true, state: null, players: [], smoothing_error: null };
const taken: TrackerView = {
  ...idle,
  idle: false,
  error: { port: 4242, kind: "in_use", owner: { pid: 812, exe: "opentrack.exe" }, who: "program", advice: "close_or_change", detail: "os error 10048" },
};

const show = (tracker: TrackerView, more: Partial<{ shown: boolean; fed: boolean; quietPort: boolean; warnFirewall: boolean }> = {}) =>
  act(async () => root.render(<TrackerWarning tracker={tracker} shown fed={false} quietPort={false} warnFirewall {...more} />));
const wait = (ms: number) => act(async () => void vi.advanceTimersByTime(ms));
const button = (text: string) => [...container.querySelectorAll("button")].find((b) => b.textContent === text)!;
const press = (text: string) => act(async () => button(text).click());

describe("the warning across the pages", () => {
  it("says the firewall is in the way the moment HeadStart opens, before anything needs the port", async () => {
    await show(idle);
    expect(container.querySelector('[role="alert"]')!.textContent).toContain("Windows Firewall may be keeping other devices");
    await press("Allow through firewall");
    expect(ipcMock.allowThroughFirewall).toHaveBeenCalledOnce();
    expect(container.textContent).toBe("");
  });

  it("goes when the player answers Windows' own prompt, and then stops looking", async () => {
    await show(idle);
    ipcMock.firewallState.mockResolvedValue({ state: "open" });
    await wait(6000);
    expect(container.textContent).toBe("");
    const looks = ipcMock.firewallState.mock.calls.length;
    await wait(60000);
    expect(ipcMock.firewallState).toHaveBeenCalledTimes(looks);
  });

  it("looks again for a new port after the old one was let through", async () => {
    ipcMock.firewallState.mockResolvedValue({ state: "open" });
    await show(idle);
    ipcMock.firewallState.mockResolvedValue({ state: "closed" });
    await show({ ...idle, port: 5555 });
    expect(button("Allow through firewall")).toBeDefined();
  });

  it("does not ask about the firewall once the webcam or a tracker has fed HeadStart, or while tracking is stopped, the window is hidden or the player turned it off", async () => {
    await show(idle, { fed: true });
    await show({ ...idle, idle: false, stopped: true });
    await show(idle, { shown: false });
    await show(idle, { warnFirewall: false });
    await wait(20000);
    expect(ipcMock.firewallState).not.toHaveBeenCalled();
    expect(container.textContent).toBe("");
  });

  it("can be turned off for good, with or without something HeadStart can fix", async () => {
    for (const state of [{ state: "closed" }, { state: "rule", name: "No phones" }]) {
      ipcMock.firewallState.mockResolvedValue(state);
      await show(idle, { shown: false });
      await show(idle);
      await press("Don't show this again");
      expect(changeSetting).toHaveBeenLastCalledWith({ kind: "set", setting: { key: "firewall_warning", value: false } });
    }
    expect(changeSetting).toHaveBeenCalledTimes(2);
  });

  it("says why it could not be turned off, or the firewall not changed", async () => {
    changeSetting.mockRejectedValue("settings.toml is read only");
    await show(idle);
    await press("Don't show this again");
    expect(container.textContent).toContain("settings.toml is read only");
    ipcMock.allowThroughFirewall.mockRejectedValue({ key: "tracker.firewall.prompt_closed" });
    await press("Allow through firewall");
    expect(container.textContent).toContain("The permission prompt was closed");
    expect(container.textContent).not.toContain("settings.toml is read only");
  });

  it("names the program that has the port, whatever fed HeadStart before and the firewall setting, and tries again", async () => {
    await show(taken, { quietPort: true });
    expect(container.textContent).toBe("");
    await show(taken, { fed: true, warnFirewall: false });
    expect(container.querySelector("p")!.textContent).toBe(
      'opentrack.exe (PID 812) is using UDP port 4242. Close it and press Try again. If you need it open, change "Listen on port" on the left, then set your tracker to the same port.',
    );
    expect(ipcMock.firewallState).not.toHaveBeenCalled();
    await press("Try again");
    expect(ipcMock.retryTracker).toHaveBeenCalledOnce();
    await show({ ...idle, error: null }, { warnFirewall: false });
    expect(container.textContent).toBe("");
  });
});
