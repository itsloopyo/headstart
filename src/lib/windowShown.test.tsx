// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// @vitest-environment jsdom
import { act } from "react";
import { createRoot, type Root } from "react-dom/client";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";

const win = vi.hoisted(() => ({
  isMinimized: vi.fn(),
  isVisible: vi.fn(),
  onResized: vi.fn(),
  onFocusChanged: vi.fn(),
  handlers: [] as (() => void)[],
}));
vi.mock("@tauri-apps/api/window", () => ({ getCurrentWindow: () => win }));

import { resetWindowShown, useWindowShown } from "./windowShown";

(globalThis as { IS_REACT_ACT_ENVIRONMENT?: boolean }).IS_REACT_ACT_ENVIRONMENT = true;

let container: HTMLDivElement;
let root: Root;
let seen: ReturnType<typeof useWindowShown> | null = null;

function Probe() {
  seen = useWindowShown();
  return null;
}

beforeEach(() => {
  vi.useFakeTimers();
  resetWindowShown();
  win.handlers = [];
  win.isMinimized.mockReset().mockResolvedValue(false);
  win.isVisible.mockReset().mockResolvedValue(true);
  win.onResized.mockReset().mockImplementation(async (h: () => void) => void win.handlers.push(h));
  win.onFocusChanged.mockReset().mockImplementation(async (h: () => void) => void win.handlers.push(h));
  container = document.createElement("div");
  root = createRoot(container);
});

afterEach(() => {
  act(() => root.unmount());
  resetWindowShown();
  vi.useRealTimers();
});

const fire = () => act(async () => win.handlers[0]());

describe("useWindowShown", () => {
  it("follows the window as it is minimised, sent to the tray and brought back", async () => {
    await act(async () => root.render(<Probe />));
    expect(seen).toEqual({ shown: true, error: null });
    win.isMinimized.mockResolvedValue(true);
    await fire();
    expect(seen!.shown).toBe(false);
    win.isMinimized.mockResolvedValue(false);
    win.isVisible.mockResolvedValue(false);
    await fire();
    expect(seen!.shown).toBe(false);
    win.isVisible.mockResolvedValue(true);
    await fire();
    expect(seen!.shown).toBe(true);
  });

  it("reads the page's own visibility too, on visibilitychange", async () => {
    await act(async () => root.render(<Probe />));
    const visibility = vi.spyOn(document, "visibilityState", "get").mockReturnValue("hidden");
    await act(async () => void document.dispatchEvent(new Event("visibilitychange")));
    expect(seen!.shown).toBe(false);
    visibility.mockReturnValue("visible");
    await act(async () => void document.dispatchEvent(new Event("visibilitychange")));
    expect(seen!.shown).toBe(true);
    visibility.mockRestore();
  });

  it("asks the window again every second, so going to the tray or back with no event still counts", async () => {
    await act(async () => root.render(<Probe />));
    win.isVisible.mockResolvedValue(false);
    await act(async () => void vi.advanceTimersByTime(1000));
    expect(seen!.shown).toBe(false);
    win.isVisible.mockResolvedValue(true);
    await act(async () => void vi.advanceTimersByTime(1000));
    expect(seen!.shown).toBe(true);
    const asked = win.isVisible.mock.calls.length;
    for (let i = 0; i < 3; i++) await act(async () => void vi.advanceTimersByTime(1000));
    expect(win.isVisible.mock.calls.length).toBe(asked + 3);
  });

  it("asks again with no event after a minimise too", async () => {
    await act(async () => root.render(<Probe />));
    win.isMinimized.mockResolvedValue(true);
    await act(async () => void vi.advanceTimersByTime(1000));
    expect(seen!.shown).toBe(false);
  });

  it("waits for a slow answer instead of asking over it every second", async () => {
    await act(async () => root.render(<Probe />));
    let answer: (v: boolean) => void = () => {};
    win.isVisible.mockReturnValueOnce(new Promise<boolean>((r) => (answer = r)));
    await act(async () => void vi.advanceTimersByTime(1000));
    const asked = win.isVisible.mock.calls.length;
    await act(async () => void vi.advanceTimersByTime(2500));
    expect(win.isVisible.mock.calls.length).toBe(asked);
    await act(async () => answer(false));
    expect(seen!.shown).toBe(false);
  });

  it("drops an older answer that comes after a newer one", async () => {
    await act(async () => root.render(<Probe />));
    let oldAnswer: (v: boolean) => void = () => {};
    win.isMinimized.mockReturnValueOnce(new Promise<boolean>((r) => (oldAnswer = r)));
    await act(async () => void win.handlers[0]());
    win.isMinimized.mockResolvedValue(true);
    await fire();
    expect(seen!.shown).toBe(false);
    await act(async () => oldAnswer(false));
    expect(seen!.shown).toBe(false);
  });

  it("says why when the window cannot be asked, and treats it as shown", async () => {
    win.isVisible.mockRejectedValue("window.is_visible not allowed");
    await act(async () => root.render(<Probe />));
    expect(seen).toEqual({ shown: true, error: "window.is_visible not allowed" });
  });

  it("keeps saying its events are unheard after a later check works", async () => {
    win.onResized.mockRejectedValue("event.listen not allowed");
    await act(async () => root.render(<Probe />));
    expect(seen!.error).toBe("event.listen not allowed");
    await act(async () => void document.dispatchEvent(new Event("visibilitychange")));
    expect(seen!.error).toBe("event.listen not allowed");
  });
});
