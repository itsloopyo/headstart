// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// @vitest-environment jsdom
import { act } from "react";
import { createRoot, type Root } from "react-dom/client";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import type { UpdatePhase, UpdateView } from "@/lib/ipc";

const ipcMock = vi.hoisted(() => ({
  updateState: vi.fn(),
  downloadUpdate: vi.fn(),
  checkForUpdate: vi.fn(),
  installUpdate: vi.fn(),
  downloadContent: vi.fn(),
  settingsState: vi.fn(),
  changeSettings: vi.fn(),
}));
vi.mock("@/lib/ipc", () => ({ ipc: ipcMock }));

import { UpdateRow, updateWords } from "./UpdateRow";
import { loadSettings, resetSettingsStore } from "@/lib/settings";

(globalThis as { IS_REACT_ACT_ENVIRONMENT?: boolean }).IS_REACT_ACT_ENVIRONMENT = true;

let container: HTMLDivElement;
let root: Root;

const view = (phase: UpdatePhase, problem: string | null = null): UpdateView => ({ running: "0.1.0", phase, content: { state: "settled" }, asks_password: false, problem });

beforeEach(() => {
  container = document.createElement("div");
  document.body.appendChild(container);
  root = createRoot(container);
  for (const f of Object.values(ipcMock)) f.mockReset();
  resetSettingsStore();
});

afterEach(() => {
  act(() => root.unmount());
  container.remove();
});

const show = async (phase: UpdatePhase, automatic = true) => {
  ipcMock.settingsState.mockResolvedValue({ state: "ready", view: { update_automatically: automatic } });
  await act(() => loadSettings());
  ipcMock.updateState.mockResolvedValue(view(phase));
  await act(async () => root.render(<UpdateRow />));
};
const button = () => container.querySelector<HTMLButtonElement>("button:not([role])");
const toggle = () => container.querySelector<HTMLButtonElement>('[role="switch"][aria-labelledby="update-label"]');
const warned = () => container.querySelector('[role="status"] svg') !== null;
const status = () => container.querySelector('[role="status"]')!.textContent;

describe("the words for each place an update can stand", () => {
  it("names the version and offers the one thing to do", () => {
    const of = (phase: UpdatePhase, automatic = true) => updateWords(view(phase), automatic);
    expect(of({ state: "up_to_date" })).toEqual({ text: "This is HeadStart 0.1.0. HeadStart knows of no newer version.", why: null, action: null, label: "" });
    expect(of({ state: "unchecked" }).text).toContain("has not looked for a newer version yet");
    expect(of({ state: "available", version: "0.2.0" })).toMatchObject({ action: "download", label: "Download" });
    expect(of({ state: "downloading", version: "0.2.0", done: 50, total: 200 }).text).toBe("Downloading HeadStart 0.2.0: 25%.");
    expect(of({ state: "downloading", version: "0.2.0", done: 0, total: 0 }).text).toBe("Downloading HeadStart 0.2.0: 0%.");
    expect(of({ state: "ready", version: "0.2.0" })).toMatchObject({ action: "install", label: "Restart to update" });
    expect(of({ state: "ready", version: "0.2.0" }).text).toContain("the next time HeadStart starts");
    expect(of({ state: "ready", version: "0.2.0" }, false).text).toContain("when you choose Restart to update");
    expect(updateWords({ ...view({ state: "ready", version: "0.2.0" }), asks_password: true }, true).text).toContain("starts, and asks for your password.");
    expect(of({ state: "ready", version: "0.2.0" }).text).not.toContain("password");
    expect(of({ state: "waiting", version: "0.2.0", game: "Subnautica" }).text).toContain("while Subnautica is running");
    expect(of({ state: "download_failed", version: "0.2.0", why: "no network" })).toMatchObject({ action: "download", label: "Try again" });
    expect(of({ state: "install_failed", version: "0.2.0", why: "exit code 2" })).toMatchObject({ text: "HeadStart 0.2.0 could not be installed.", why: "exit code 2" });
    expect(of({ state: "unreadable", why: "x" }).text).toContain("github.com/itsloopyo/headstart/releases");
    expect(of({ state: "unreadable", why: "the schema is 3" }).why).toBe("the schema is 3");
    expect(of({ state: "installing", version: "0.2.0" }).action).toBeNull();
  });
});

describe("the update row", () => {
  it("says a copy the installer did not put there does not update itself, and still has the switch but no button", async () => {
    await show({ state: "not_installed" });
    expect(status()).toContain("does not update itself");
    expect(status()).toContain("The switch still applies to an installed copy");
    expect(toggle()!.getAttribute("aria-checked")).toBe("true");
    expect(button()).toBeNull();
  });

  it("installs a downloaded update when asked, and shows why when it did not go in", async () => {
    await show({ state: "ready", version: "0.2.0" });
    expect(button()!.textContent).toBe("Restart to update");
    ipcMock.installUpdate.mockResolvedValue(view({ state: "waiting", version: "0.2.0", game: "Subnautica" }));
    await act(async () => button()!.click());
    expect(ipcMock.installUpdate).toHaveBeenCalledTimes(1);
    expect(status()).toContain("while Subnautica is running: close the game first");
    expect(warned()).toBe(true);
    expect(button()!.disabled).toBe(true);
  });

  it("holds its button while a game is in the way, and gives it back once the game has closed", async () => {
    vi.useFakeTimers();
    try {
      await show({ state: "waiting", version: "0.2.0", game: "Subnautica" });
      expect(button()!.textContent).toBe("Restart to update");
      expect(button()!.disabled).toBe(true);
      expect(warned()).toBe(true);
      ipcMock.updateState.mockResolvedValue(view({ state: "ready", version: "0.2.0" }));
      await act(async () => vi.advanceTimersByTime(2000));
      expect(button()!.disabled).toBe(false);
      expect(warned()).toBe(false);
    } finally {
      vi.useRealTimers();
    }
  });

  it("says nothing of game support that is settled, and downloads what is newer when asked", async () => {
    await show({ state: "up_to_date" }, false);
    const said = () => container.querySelector("[data-content]")?.textContent ?? null;
    expect(said()).toBeNull();
    ipcMock.updateState.mockResolvedValue({ ...view({ state: "up_to_date" }), content: { state: "available" } });
    await act(async () => root.render(<UpdateRow key="again" />));
    expect(said()).toBe("Newer game support is out.");
    expect(button()!.textContent).toBe("Download");
    ipcMock.downloadContent.mockResolvedValue({ ...view({ state: "up_to_date" }), content: { state: "unusable", why: "a profile does not parse" } });
    await act(async () => button()!.click());
    expect(said()).toBe("HeadStart could not use the newer game support it downloaded.a profile does not parse");
    expect(button()!.textContent).toBe("Try again");
    ipcMock.downloadContent.mockResolvedValue(view({ state: "up_to_date" }));
    await act(async () => button()!.click());
    expect(said()).toBeNull();
    expect(ipcMock.downloadUpdate).not.toHaveBeenCalled();
  });

  it("downloads on Download and on Try again", async () => {
    await show({ state: "available", version: "0.2.0" }, false);
    ipcMock.downloadUpdate.mockResolvedValue(view({ state: "download_failed", version: "0.2.0", why: "no network" }));
    await act(async () => button()!.click());
    expect(status()).toBe("HeadStart 0.2.0 could not be downloaded.no network");
    expect(button()!.textContent).toBe("Try again");
    ipcMock.downloadUpdate.mockResolvedValue(view({ state: "ready", version: "0.2.0" }));
    await act(async () => button()!.click());
    expect(ipcMock.downloadUpdate).toHaveBeenCalledTimes(2);
    expect(button()!.textContent).toBe("Restart to update");
  });

  it("turns updating automatically off with one setting and back on by resetting it", async () => {
    await show({ state: "up_to_date" });
    expect(toggle()!.getAttribute("aria-checked")).toBe("true");
    ipcMock.changeSettings.mockResolvedValue({ update_automatically: false });
    await act(async () => toggle()!.click());
    expect(ipcMock.changeSettings).toHaveBeenLastCalledWith({ kind: "set", setting: { key: "update_automatically", value: false } });
    expect(toggle()!.getAttribute("aria-checked")).toBe("false");
    ipcMock.changeSettings.mockResolvedValue({ update_automatically: true });
    await act(async () => toggle()!.click());
    expect(ipcMock.changeSettings).toHaveBeenLastCalledWith({ kind: "reset", key: { key: "update_automatically" } });
  });

  it("shows Test updates after seven clicks, and looks at once when it is turned on", async () => {
    await show({ state: "up_to_date" });
    const test = () => container.querySelector<HTMLButtonElement>('[role="switch"][aria-labelledby="test-updates-label"]');
    for (let i = 0; i < 7; i++) {
      expect(test()).toBeNull();
      await act(async () => container.querySelector<HTMLElement>('[role="status"]')!.click());
    }
    ipcMock.changeSettings.mockResolvedValue({ update_automatically: true, test_updates: true });
    ipcMock.checkForUpdate.mockResolvedValue(view({ state: "ready", version: "0.2.0" }));
    await act(async () => test()!.click());
    expect(ipcMock.changeSettings).toHaveBeenLastCalledWith({ kind: "set", setting: { key: "test_updates", value: true } });
    expect(ipcMock.checkForUpdate).toHaveBeenCalledTimes(1);
    expect(status()).toContain("0.2.0");
    expect([...container.querySelectorAll("button")].map((b) => b.textContent)).toContain("Check now");
    ipcMock.changeSettings.mockResolvedValue({ update_automatically: true, test_updates: false });
    await act(async () => test()!.click());
    expect(ipcMock.changeSettings).toHaveBeenLastCalledWith({ kind: "reset", key: { key: "test_updates" } });
  });

  it("reads where the update stands again every two seconds, and stops once it is gone", async () => {
    vi.useFakeTimers();
    try {
      await show({ state: "unchecked" });
      ipcMock.updateState.mockResolvedValue(view({ state: "downloading", version: "0.2.0", done: 1, total: 4 }));
      await act(async () => vi.advanceTimersByTime(2000));
      expect(status()).toBe("Downloading HeadStart 0.2.0: 25%.");
      const calls = ipcMock.updateState.mock.calls.length;
      act(() => root.unmount());
      await act(async () => vi.advanceTimersByTime(10000));
      expect(ipcMock.updateState.mock.calls.length).toBe(calls);
      root = createRoot(container);
    } finally {
      vi.useRealTimers();
    }
  });

  it("keeps a click's answer over a read asked before it that answers after it", async () => {
    vi.useFakeTimers();
    try {
      await show({ state: "available", version: "0.2.0" });
      let late: (v: UpdateView) => void = () => {};
      ipcMock.updateState.mockReturnValue(new Promise<UpdateView>((r) => (late = r)));
      await act(async () => vi.advanceTimersByTime(2000));
      ipcMock.downloadUpdate.mockResolvedValue(view({ state: "downloading", version: "0.2.0", done: 1, total: 4 }));
      await act(async () => button()!.click());
      expect(status()).toBe("Downloading HeadStart 0.2.0: 25%.");
      await act(async () => late(view({ state: "available", version: "0.2.0" })));
      expect(status()).toBe("Downloading HeadStart 0.2.0: 25%.");
    } finally {
      vi.useRealTimers();
    }
  });

  it("holds its button while the install it asked for is still answering", async () => {
    await show({ state: "ready", version: "0.2.0" });
    let answer: (v: UpdateView) => void = () => {};
    ipcMock.installUpdate.mockReturnValue(new Promise<UpdateView>((r) => (answer = r)));
    await act(async () => button()!.click());
    expect(button()!.disabled).toBe(true);
    await act(async () => answer(view({ state: "install_failed", version: "0.2.0", why: "exit code 2" })));
    expect(button()!.disabled).toBe(false);
    expect(button()!.textContent).toBe("Try again");
  });

  it("takes a failed read's problem away once a read works again", async () => {
    vi.useFakeTimers();
    try {
      await show({ state: "up_to_date" });
      ipcMock.updateState.mockRejectedValueOnce("the app did not answer");
      await act(async () => vi.advanceTimersByTime(2000));
      expect(container.textContent).toContain("the app did not answer");
      await act(async () => vi.advanceTimersByTime(2000));
      expect(container.textContent).not.toContain("the app did not answer");
    } finally {
      vi.useRealTimers();
    }
  });

  it("keeps the problem of an install it asked for while the reads go on working", async () => {
    vi.useFakeTimers();
    try {
      await show({ state: "ready", version: "0.2.0" });
      ipcMock.installUpdate.mockRejectedValue("a game is still running");
      await act(async () => button()!.click());
      await act(async () => vi.advanceTimersByTime(4000));
      expect(container.textContent).toContain("a game is still running");
    } finally {
      vi.useRealTimers();
    }
  });

  it("shows a problem the app reports beside the phase", async () => {
    ipcMock.settingsState.mockResolvedValue({ state: "ready", view: { update_automatically: true } });
    await act(() => loadSettings());
    ipcMock.updateState.mockResolvedValue(view({ state: "up_to_date" }, "the last install of HeadStart did not finish"));
    await act(async () => root.render(<UpdateRow />));
    expect(container.textContent).toContain("the last install of HeadStart did not finish");
  });
});
