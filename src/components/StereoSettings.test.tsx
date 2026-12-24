// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// @vitest-environment jsdom
import { act } from "react";
import { createRoot, type Root } from "react-dom/client";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import type { GameRow, HeadsetView, StereoSettings } from "@/lib/ipc";

const ipcMock = vi.hoisted(() => ({ settingsState: vi.fn(), changeSettings: vi.fn(), headsetState: vi.fn() }));
vi.mock("@/lib/ipc", () => ({ ipc: ipcMock }));
const windowState = vi.hoisted(() => ({ shown: true, error: null }));
vi.mock("@/lib/windowShown", () => ({ useWindowShown: () => ({ ...windowState }) }));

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
  windowState.shown = true;
  resetSettingsStore();
});

afterEach(() => {
  vi.useRealTimers();
  act(() => root.unmount());
  container.remove();
});

const view = (stereo: Partial<StereoSettings> = {}) => ({ stereo: { ...stereoOff(), ...stereo } });
const show = async (stereo: Partial<StereoSettings> = {}, games: GameRow[] = []) => {
  ipcMock.settingsState.mockResolvedValue({ state: "ready", view: view(stereo) });
  ipcMock.changeSettings.mockResolvedValue(view(stereo));
  await act(() => loadSettings());
  await act(async () => root.render(<StereoGroup games={games} />));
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
      ["openxr", "VR headset, inside the game"],
      ["steamvr", "VR headset, on a screen (SteamVR)"],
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
    ipcMock.headsetState.mockResolvedValue({ kind: "off" });
    ipcMock.changeSettings.mockRejectedValue({ changed_outside: false, message: "making C:\\R\\games: Access is denied." });
    await enter(select(), "steamvr", "change");
    expect(container.querySelector('[role="alert"]')!.textContent).toBe("HeadStart could not save that setting.making C:\\R\\games: Access is denied.");
    expect(select().value).toBe("half-side-by-side");
  });
});

describe("the 3D settings for a VR headset", () => {
  const status = () => container.querySelector('[role="status"]')?.textContent;
  const follow = () => container.querySelector<HTMLButtonElement>('[role="switch"][aria-labelledby="stereo-headset_tracking-label"]');
  const running = (pid: number, title: string) => ({ pid, title, name: "Fear.exe" }) as GameRow;
  const says = async (headset: HeadsetView, games: GameRow[] = [], output: "steamvr" | "openxr" = "steamvr") => {
    ipcMock.headsetState.mockResolvedValue(headset);
    act(() => root.unmount());
    root = createRoot(container);
    await show({ enabled: true, output }, games);
    return status();
  };

  it("are there only while the display type is the headset, and nothing asks for its state otherwise", async () => {
    await show({ enabled: true });
    expect(status()).toBeUndefined();
    expect(follow()).toBeNull();
    expect(ipcMock.headsetState).not.toHaveBeenCalled();
    ipcMock.headsetState.mockResolvedValue({ kind: "not_running" });
    await show({ enabled: true, output: "steamvr" });
    expect(status()).toBe("SteamVR is not running. Start it and put the headset on.");
    expect(follow()!.getAttribute("aria-checked")).toBe("true");
  });

  it("say what the headset shows, or what stands in the way", async () => {
    expect(await says({ kind: "off" })).toBe("Turn on the 3D switch on the left to use your headset.");
    expect(await says({ kind: "windows_only" })).toBe("HeadStart shows games in a headset on Windows only.");
    expect(await says({ kind: "not_installed" })).toBe("SteamVR is not installed. Install it from Steam.");
    expect(await says({ kind: "waiting" })).toBe("Waiting for a game that draws in 3D.");
    expect(await says({ kind: "untracked" })).toBe("The headset is not tracked yet. Put it on.");
    expect(await says({ kind: "other_version" })).toBe("The game has a different version of HeadStart loaded. Restart the game to show it in the headset.");
    expect(await says({ kind: "not_answering" })).toBe("SteamVR does not answer, so the headset shows no game. Restart SteamVR.");
    expect(await says({ kind: "failed", reason: "Hmd Not Found (108)" })).toBe("The headset shows no game.Hmd Not Found (108)");
    expect(container.querySelector('[role="status"] [lang="en"]')!.textContent).toBe("Hmd Not Found (108)");
    expect(await says({ kind: "showing", pid: 7, other_tracker: false }, [running(6, "Other"), running(7, " F.E.A.R. ")])).toBe("Showing F.E.A.R. in the headset.");
    expect(await says({ kind: "showing", pid: 7, other_tracker: false }, [running(7, "")])).toBe("Showing Fear.exe in the headset.");
    expect(await says({ kind: "showing", pid: 7, other_tracker: false })).toBeUndefined();
    expect(await says({ kind: "showing", pid: 7, other_tracker: true }, [running(7, "F.E.A.R.")])).toBe(
      "Showing F.E.A.R. in the headset. Another tracker is sending, so the head movement comes from that one.",
    );
  });

  it("say how it is with a headset the player is inside the game with, which has no switch for its movement", async () => {
    const openxr = (headset: HeadsetView, games?: GameRow[]) => says(headset, games, "openxr");
    expect(await openxr({ kind: "looking" })).toBe("Looking for your headset.");
    expect(help("output")).toContain("Puts you inside the game");
    expect(follow()).toBeNull();
    expect(await openxr({ kind: "no_runtime" })).toBe("This PC has no OpenXR runtime that works. Choose one in your headset's software, such as Virtual Desktop or SteamVR.");
    expect(await openxr({ kind: "no_headset" })).toBe("No headset found. Connect yours to this PC.");
    expect(await openxr({ kind: "resting" })).toBe("The headset is not on your head, or it is showing something else.");
    expect(await openxr({ kind: "unseen" })).toBe("Nothing from HeadStart is seen in the headset. Check that it is still connected to this PC. If it is, turn 3D off and on again.");
    expect(await openxr({ kind: "closed" })).toBe("You closed HeadStart in the headset. It comes back with the next game you start.");
    expect(await openxr({ kind: "runtime_not_answering" })).toBe("Your headset's software does not answer, so the headset shows no game. Restart that software.");
    expect(await openxr({ kind: "lost", reason: "ERROR_INSTANCE_LOST" })).toBe("HeadStart lost the headset and is looking for it again.ERROR_INSTANCE_LOST");
    const games = [running(7, "Superliminal")];
    expect(await openxr({ kind: "inside", pid: 7 }, games)).toBe("You are inside Superliminal.");
    expect(await openxr({ kind: "on_screen", pid: 7 }, games)).toBe("Showing Superliminal on a screen in the headset.");
    expect(await openxr({ kind: "inside", pid: 7 })).toBeUndefined();
  });

  it("follow the state each second while the window is on screen", async () => {
    vi.useFakeTimers();
    expect(await says({ kind: "not_running" })).toContain("not running");
    ipcMock.headsetState.mockResolvedValue({ kind: "waiting" });
    await act(async () => vi.advanceTimersByTimeAsync(1000));
    expect(status()).toBe("Waiting for a game that draws in 3D.");
    ipcMock.headsetState.mockRejectedValue("why");
    await act(async () => vi.advanceTimersByTimeAsync(1000));
    expect(container.querySelector('[role="alert"]')!.textContent).toBe("HeadStart could not read what to show here.why");
    windowState.shown = false;
    await show({ enabled: true, output: "steamvr" });
    ipcMock.headsetState.mockClear();
    await act(async () => vi.advanceTimersByTimeAsync(5000));
    expect(ipcMock.headsetState).not.toHaveBeenCalled();
  });

  it("go on naming the game the headset shows while the game has no window", async () => {
    vi.useFakeTimers();
    const showing = { kind: "showing", pid: 7, other_tracker: false } as const;
    expect(await says(showing, [running(7, "F.E.A.R.")])).toBe("Showing F.E.A.R. in the headset.");
    await act(async () => root.render(<StereoGroup games={[]} />));
    await act(async () => vi.advanceTimersByTimeAsync(3000));
    expect(status()).toBe("Showing F.E.A.R. in the headset.");
    ipcMock.headsetState.mockResolvedValue({ ...showing, pid: 8 });
    await act(async () => vi.advanceTimersByTimeAsync(1000));
    expect(status()).toBeUndefined();
  });

  it("follow the headset's movement until that is turned off, and reset it when it is turned on again", async () => {
    ipcMock.headsetState.mockResolvedValue({ kind: "waiting" });
    await show({ enabled: true, output: "steamvr" });
    expect(help("headset_tracking")).toContain("a running webcam stops, and it starts again afterwards");
    ipcMock.changeSettings.mockResolvedValue(view({ output: "steamvr", headset_tracking: false }));
    await act(async () => follow()!.click());
    expect(ipcMock.changeSettings).toHaveBeenLastCalledWith({ kind: "set", setting: { key: "stereo_headset_tracking", value: false } });
    expect(follow()!.getAttribute("aria-checked")).toBe("false");
    await act(async () => follow()!.click());
    expect(ipcMock.changeSettings).toHaveBeenLastCalledWith({ kind: "reset", key: { key: "stereo_headset_tracking" } });
  });

  it("say that full width needs the game in a window", async () => {
    await show({ output: "full-side-by-side" });
    expect(help("output")).toContain("The game must run in a window or borderless, not in exclusive full screen.");
  });
});
