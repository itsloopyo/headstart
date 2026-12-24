// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// @vitest-environment jsdom
import { act } from "react";
import { createRoot, type Root } from "react-dom/client";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import type { StereoSettings } from "@/lib/ipc";

const ipcMock = vi.hoisted(() => ({ settingsState: vi.fn(), changeSettings: vi.fn() }));
vi.mock("@/lib/ipc", () => ({ ipc: ipcMock }));

import { loadSettings, resetSettingsStore } from "@/lib/settings";
import { stereoOff } from "@/lib/testStereo";
import { StereoGroup } from "./StereoSettings";

(globalThis as { IS_REACT_ACT_ENVIRONMENT?: boolean }).IS_REACT_ACT_ENVIRONMENT = true;

let container: HTMLDivElement;
let root: Root;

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

const view = (stereo: Partial<StereoSettings> = {}) => ({ stereo: { ...stereoOff(), ...stereo } });
const show = async (stereo: Partial<StereoSettings> = {}) => {
  ipcMock.settingsState.mockResolvedValue({ state: "ready", view: view(stereo) });
  ipcMock.changeSettings.mockResolvedValue(view(stereo));
  await act(() => loadSettings());
  await act(async () => root.render(<StereoGroup />));
};
const select = () => container.querySelector<HTMLSelectElement>("#stereo-output")!;
const range = (name: string) => container.querySelector<HTMLInputElement>(`#stereo-${name}`)!;
const help = (name: string) => container.querySelector(`#stereo-${name}-help`)!.textContent;
const resets = () => [...container.querySelectorAll("button[aria-label]")].map((b) => b.getAttribute("aria-label"));
const enter = (el: HTMLSelectElement | HTMLInputElement, value: string, event: "change" | "input") =>
  act(async () => {
    Object.getOwnPropertyDescriptor(Object.getPrototypeOf(el), "value")!.set!.call(el, value);
    el.dispatchEvent(new Event(event, { bubbles: true }));
  });

describe("the 3D settings", () => {
  it("offer each display type by name and say what is drawn for the one picked", async () => {
    await show();
    expect([...select().options].map((o) => [o.value, o.textContent])).toEqual([
      ["half-side-by-side", "Side by side"],
      ["full-side-by-side", "Side by side, full width"],
      ["top-bottom", "Top and bottom"],
      ["row-interleaved", "Row interleaved"],
      ["red-cyan", "Red and cyan glasses"],
    ]);
    expect(help("output")).toBe("Draws each eye's picture at half width, the left eye's on the left, for a display set to its side-by-side 3D mode.");
    ipcMock.changeSettings.mockResolvedValue(view({ output: "red-cyan" }));
    await enter(select(), "red-cyan", "change");
    expect(ipcMock.changeSettings).toHaveBeenLastCalledWith({ kind: "set", setting: { key: "stereo_output", value: "red-cyan" } });
    expect(select().value).toBe("red-cyan");
    expect(help("output")).toContain("the left eye's picture in red and the right eye's in cyan");
  });

  it("have a slider each for depth, pop-out and the HUD, over the range the games take", async () => {
    await show({ hud_depth: -0.5 });
    for (const [name, min, max, value, shown, to] of [
      ["depth", "0.2", "6", "2", "2.0%", 3.1],
      ["pop_out", "0.2", "4", "1", "100%", 1.5],
      ["hud_depth", "-2", "2", "-0.5", "-0.5%", 0.4],
    ] as const) {
      const r = range(name);
      expect([r.min, r.max, r.value]).toEqual([min, max, value]);
      expect(r.parentElement!.textContent).toBe(shown);
      await enter(r, String(to), "input");
      expect(ipcMock.changeSettings).toHaveBeenLastCalledWith({ kind: "set", setting: { key: `stereo_${name}`, value: to } });
    }
  });

  it("have a Reset beside each one that is set", async () => {
    await show();
    expect(resets()).toEqual([]);
    await show({ set: { output: true, depth: true, pop_out: true, hud_depth: true } });
    expect(resets()).toEqual(["Display type", "Depth", "Pop-out", "HUD depth"].map((l) => `Reset “${l}” to its default`));
    for (const [i, key] of ["stereo_output", "stereo_depth", "stereo_pop_out", "stereo_hud_depth"].entries()) {
      await act(async () => container.querySelectorAll<HTMLButtonElement>("button[aria-label]")[i].click());
      expect(ipcMock.changeSettings).toHaveBeenLastCalledWith({ kind: "reset", key: { key } });
    }
  });

  it("swap the eyes with a switch, and reset it when it is turned off", async () => {
    await show();
    const swap = () => container.querySelector<HTMLButtonElement>('[role="switch"][aria-labelledby="stereo-swap_eyes-label"]')!;
    ipcMock.changeSettings.mockResolvedValue(view({ swap_eyes: true }));
    await act(async () => swap().click());
    expect(ipcMock.changeSettings).toHaveBeenLastCalledWith({ kind: "set", setting: { key: "stereo_swap_eyes", value: true } });
    expect(swap().getAttribute("aria-checked")).toBe("true");
    await act(async () => swap().click());
    expect(ipcMock.changeSettings).toHaveBeenLastCalledWith({ kind: "reset", key: { key: "stereo_swap_eyes" } });
  });

  it("say to turn depth down if it strains the eyes, and why a change was not saved", async () => {
    await show();
    expect(container.textContent).toContain("turn it down if it strains your eyes");
    expect(container.querySelector('[role="alert"]')).toBeNull();
    ipcMock.changeSettings.mockRejectedValue({ changed_outside: false, message: "making C:\\R\\games: Access is denied." });
    await enter(select(), "top-bottom", "change");
    expect(container.querySelector('[role="alert"]')!.textContent).toBe("HeadStart could not save that setting.making C:\\R\\games: Access is denied.");
    expect(select().value).toBe("half-side-by-side");
  });

  it("say that full width needs the game in a window", async () => {
    await show({ output: "full-side-by-side" });
    expect(help("output")).toContain("The game must run in a window or borderless, not in exclusive full screen.");
  });
});
