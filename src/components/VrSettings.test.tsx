// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// @vitest-environment jsdom
import { act } from "react";
import { createRoot, type Root } from "react-dom/client";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import type { DefaultsState, GameRow, HeadsetView, VrMode, VrSettings } from "@/lib/ipc";

const ipcMock = vi.hoisted(() => ({ settingsState: vi.fn(), changeSettings: vi.fn(), headsetState: vi.fn() }));
vi.mock("@/lib/ipc", () => ({ ipc: ipcMock }));
const windowState = vi.hoisted(() => ({ shown: true, error: null }));
vi.mock("@/lib/windowShown", () => ({ useWindowShown: () => ({ ...windowState }) }));

import { publishDefaults, resetDefaultsStore } from "@/lib/defaults";
import { loadSettings, resetSettingsStore } from "@/lib/settings";
import { vrOff } from "@/lib/testStereo";
import { VrGroup } from "./VrSettings";

(globalThis as { IS_REACT_ACT_ENVIRONMENT?: boolean }).IS_REACT_ACT_ENVIRONMENT = true;

let container: HTMLDivElement;
let root: Root;

beforeEach(() => {
  container = document.createElement("div");
  document.body.appendChild(container);
  root = createRoot(container);
  for (const f of Object.values(ipcMock)) f.mockReset();
  ipcMock.headsetState.mockResolvedValue({ kind: "waiting" });
  windowState.shown = true;
  vi.spyOn(navigator, "userAgent", "get").mockReturnValue("Mozilla/5.0 (Windows NT 10.0; Win64; x64)");
  resetSettingsStore();
  resetDefaultsStore();
});

afterEach(() => {
  vi.useRealTimers();
  vi.restoreAllMocks();
  act(() => root.unmount());
  container.remove();
});

const view = (vr: Partial<VrSettings> = {}) => ({ vr: { ...vrOff(), ...vr }, recenter_key: "Delete, Ctrl+Shift+R" });
const show = async (vr: Partial<VrSettings> = {}, games: GameRow[] = []) => {
  ipcMock.settingsState.mockResolvedValue({ state: "ready", view: view(vr) });
  ipcMock.changeSettings.mockResolvedValue(view(vr));
  await act(() => loadSettings());
  await act(async () => root.render(<VrGroup games={games} />));
};
const help = (name: string) => container.querySelector(`#vr-${name}-help`)!.textContent;
const status = () => container.querySelector('[role="status"].selectable')?.textContent;
const reset = (label: string) => container.querySelector<HTMLButtonElement>(`button[aria-label="Reset “${label}” to its default"]`);

describe("the VR settings", () => {
  it("offer each way a game comes into the headset and say what it does", async () => {
    await show();
    const select = container.querySelector<HTMLSelectElement>("#vr-mode")!;
    expect([...select.options].map((o) => [o.value, o.textContent])).toEqual([
      ["inside", "Inside the game"],
      ["screen", "On a screen (SteamVR)"],
    ]);
    expect(help("mode")).toContain("Puts you inside the game");
    expect(reset("Headset view")).toBeNull();
    ipcMock.changeSettings.mockResolvedValue(view({ mode: "screen", set: { mode: true, key: false, resolution: false, turn_at: false, height: false } }));
    await act(async () => {
      Object.getOwnPropertyDescriptor(HTMLSelectElement.prototype, "value")!.set!.call(select, "screen");
      select.dispatchEvent(new Event("change", { bubbles: true }));
    });
    expect(ipcMock.changeSettings).toHaveBeenLastCalledWith({ kind: "set", setting: { key: "vr_mode", value: "screen" } });
    expect(help("mode")).toContain("through SteamVR");
    await act(async () => reset("Headset view")!.click());
    expect(ipcMock.changeSettings).toHaveBeenLastCalledWith({ kind: "reset", key: { key: "vr_mode" } });
  });

  it("send a new resolution once, as the slider is let go of", async () => {
    await show({ set: { mode: false, key: false, resolution: true, turn_at: false, height: false } });
    const slider = container.querySelector<HTMLInputElement>("#vr-resolution")!;
    expect([slider.min, slider.max, slider.value, slider.parentElement!.textContent]).toEqual(["50", "100", "100", "100%"]);
    const drag = (to: string) =>
      act(async () => {
        Object.getOwnPropertyDescriptor(HTMLInputElement.prototype, "value")!.set!.call(slider, to);
        slider.dispatchEvent(new Event("input", { bubbles: true }));
      });
    await act(async () => slider.dispatchEvent(new Event("pointerdown", { bubbles: true })));
    await drag("90");
    await drag("75");
    expect(slider.parentElement!.textContent).toBe("75%");
    expect(ipcMock.changeSettings).not.toHaveBeenCalled();
    await act(async () => slider.dispatchEvent(new Event("pointerup", { bubbles: true })));
    expect(ipcMock.changeSettings.mock.calls).toEqual([[{ kind: "set", setting: { key: "vr_resolution", value: 75 } }]]);
    await act(async () => reset("Resolution")!.click());
    expect(ipcMock.changeSettings).toHaveBeenLastCalledWith({ kind: "reset", key: { key: "vr_resolution" } });
  });

  it("leave the resolution to HeadStart where the player asks for that, and show neither for a screen", async () => {
    await show({ automatic_resolution: true });
    const automatic = () => container.querySelector<HTMLButtonElement>('[role="switch"][aria-labelledby="vr-automatic_resolution-label"]');
    const slider = () => container.querySelector<HTMLInputElement>("#vr-resolution")!;
    expect([automatic()!.getAttribute("aria-checked"), slider().disabled]).toEqual(["true", true]);
    ipcMock.changeSettings.mockResolvedValue(view({ automatic_resolution: false }));
    await act(async () => automatic()!.click());
    expect(ipcMock.changeSettings).toHaveBeenLastCalledWith({ kind: "set", setting: { key: "vr_automatic_resolution", value: false } });
    expect(slider().disabled).toBe(false);
    await act(async () => automatic()!.click());
    expect(ipcMock.changeSettings).toHaveBeenLastCalledWith({ kind: "reset", key: { key: "vr_automatic_resolution" } });
    act(() => root.unmount());
    root = createRoot(container);
    await show({ mode: "screen" });
    expect(automatic()).toBeNull();
    expect(container.querySelector("#vr-resolution")).toBeNull();
  });

  it("have how far the aim goes before the view turns, inside a game only", async () => {
    await show({ set: { mode: false, key: false, resolution: false, turn_at: true, height: false } });
    const slider = container.querySelector<HTMLInputElement>("#vr-turn_at")!;
    expect([slider.min, slider.max, slider.value, slider.parentElement!.textContent]).toEqual(["0", "60", "15", "15°"]);
    await act(async () => {
      slider.dispatchEvent(new Event("pointerdown", { bubbles: true }));
      Object.getOwnPropertyDescriptor(HTMLInputElement.prototype, "value")!.set!.call(slider, "20");
      slider.dispatchEvent(new Event("input", { bubbles: true }));
    });
    await act(async () => slider.dispatchEvent(new Event("pointerup", { bubbles: true })));
    expect(ipcMock.changeSettings.mock.calls).toEqual([[{ kind: "set", setting: { key: "vr_turn_at", value: 20 } }]]);
    await act(async () => reset("Aim before turning")!.click());
    expect(ipcMock.changeSettings).toHaveBeenLastCalledWith({ kind: "reset", key: { key: "vr_turn_at" } });
    act(() => root.unmount());
    root = createRoot(container);
    await show({ mode: "screen" });
    expect(container.querySelector("#vr-turn_at")).toBeNull();
  });

  it("have how high the player looks from, inside a game only", async () => {
    await show({ height: 12, set: { mode: false, key: false, resolution: false, turn_at: false, height: true } });
    const slider = container.querySelector<HTMLInputElement>("#vr-height")!;
    expect([slider.min, slider.max, slider.step, slider.value, slider.parentElement!.textContent]).toEqual(["0", "30", "1", "12", "12 cm"]);
    await act(async () => {
      slider.dispatchEvent(new Event("pointerdown", { bubbles: true }));
      Object.getOwnPropertyDescriptor(HTMLInputElement.prototype, "value")!.set!.call(slider, "20");
      slider.dispatchEvent(new Event("input", { bubbles: true }));
    });
    await act(async () => slider.dispatchEvent(new Event("pointerup", { bubbles: true })));
    expect(ipcMock.changeSettings.mock.calls).toEqual([[{ kind: "set", setting: { key: "vr_height", value: 20 } }]]);
    await act(async () => reset("Raise my view")!.click());
    expect(ipcMock.changeSettings).toHaveBeenLastCalledWith({ kind: "reset", key: { key: "vr_height" } });
    act(() => root.unmount());
    root = createRoot(container);
    await show({ mode: "screen" });
    expect(container.querySelector("#vr-height")).toBeNull();
  });

  it("say on Linux only that VR is not there", async () => {
    vi.spyOn(navigator, "userAgent", "get").mockReturnValue("Mozilla/5.0 (X11; Linux x86_64)");
    await show({ enabled: true });
    expect(container.textContent).toBe("VR headsetHeadStart shows games in a headset on Windows only.");
    expect(ipcMock.headsetState).not.toHaveBeenCalled();
  });

  it("say why a change was not saved", async () => {
    await show({ set: { mode: true, key: false, resolution: false, turn_at: false, height: false } });
    ipcMock.changeSettings.mockRejectedValue({ changed_outside: false, message: "making C:\\R\\games: Access is denied." });
    await act(async () => reset("Headset view")!.click());
    expect(container.querySelector('[role="alert"]')!.textContent).toBe("HeadStart could not save that setting.making C:\\R\\games: Access is denied.");
  });
});

describe("the VR key", () => {
  const row = () => container.querySelector("#vr-key-help")!.parentElement!;
  const clashes = () => [...row().querySelectorAll('[role="status"]')].map((p) => p.textContent);
  const inGames = (keys: string) => {
    const bindings = keys.split(", ").map((k) => ({ modifiers: [], key: k }));
    return { kind: "ready", path: "Defaults.ini", keys: [], rows: [{ id: "ToggleKey", codec: { kind: "hotkeys" }, read: { state: "accepted", value: { kind: "hotkeys", value: bindings } } }] } as unknown as DefaultsState;
  };

  it("is shown before the key names are read, and taken off or reset once they are", async () => {
    await show({ set: { mode: false, key: true, resolution: false, turn_at: false, height: false } });
    expect(row().textContent).toContain("Home, Ctrl+Shift+V");
    await act(async () => publishDefaults(inGames("End")));
    expect(row().textContent).toContain("Home");
    expect(clashes()).toEqual([]);
    await act(async () => reset("VR key")!.click());
    expect(ipcMock.changeSettings).toHaveBeenLastCalledWith({ kind: "reset", key: { key: "vr_key" } });
  });

  it("says when the recenter key or a game's head tracking key is the same", async () => {
    await act(async () => publishDefaults(inGames("End")));
    await show({ key: "Delete" });
    expect(clashes()).toEqual(["Delete is both the VR key and the recenter key, so pressing it in a game does both."]);
    await show({ key: "End" });
    expect(clashes()).toEqual(["End is both the VR key and another of HeadStart's keys in games, so pressing it there does both."]);
  });
});

describe("what the headset shows", () => {
  const follow = () => container.querySelector<HTMLButtonElement>('[role="switch"][aria-labelledby="vr-headset_tracking-label"]');
  const running = (pid: number, title: string) => ({ pid, title, name: "Fear.exe" }) as GameRow;
  const says = async (headset: HeadsetView, games: GameRow[] = [], mode: VrMode = "screen") => {
    ipcMock.headsetState.mockResolvedValue(headset);
    act(() => root.unmount());
    root = createRoot(container);
    await show({ enabled: true, mode }, games);
    return status();
  };

  it("is there only while VR is on, and nothing asks for it otherwise", async () => {
    await show({ mode: "screen" });
    expect(status()).toBeUndefined();
    expect(ipcMock.headsetState).not.toHaveBeenCalled();
    ipcMock.headsetState.mockResolvedValue({ kind: "not_running" });
    await show({ enabled: true, mode: "screen" });
    expect(status()).toBe("SteamVR is not running. Start it and put the headset on.");
    expect(follow()!.getAttribute("aria-checked")).toBe("true");
  });

  it("say what the headset shows, or what stands in the way", async () => {
    expect(await says({ kind: "off" })).toBeUndefined();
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
    const inside = (headset: HeadsetView, games?: GameRow[]) => says(headset, games, "inside");
    expect(await inside({ kind: "looking" })).toBe("Looking for your headset.");
    expect(help("mode")).toContain("Puts you inside the game");
    expect(follow()).toBeNull();
    expect(await inside({ kind: "no_runtime" })).toBe("This PC has no OpenXR runtime that works. Choose one in your headset's software, such as Virtual Desktop or SteamVR.");
    expect(await inside({ kind: "no_headset" })).toBe("No headset found. Connect yours to this PC.");
    expect(await inside({ kind: "resting" })).toBe("The headset is not on your head, or it is showing something else.");
    expect(await inside({ kind: "unseen" })).toBe("Nothing from HeadStart is seen in the headset. Check that it is still connected to this PC. If it is, turn VR off and on again.");
    expect(await inside({ kind: "closed" })).toBe("You closed HeadStart in the headset. It comes back with the next game you start.");
    expect(await inside({ kind: "runtime_not_answering" })).toBe("Your headset's software does not answer, so the headset shows no game. Restart that software.");
    expect(await inside({ kind: "lost", reason: "ERROR_INSTANCE_LOST" })).toBe("HeadStart lost the headset and is looking for it again.ERROR_INSTANCE_LOST");
    const games = [running(7, "Superliminal")];
    expect(await inside({ kind: "inside", pid: 7 }, games)).toBe("You are inside Superliminal.");
    expect(await inside({ kind: "on_screen", pid: 7 }, games)).toBe("Showing Superliminal on a screen in the headset.");
    expect(await inside({ kind: "no_picture", pid: 7 }, games)).toBe("HeadStart has no picture of Superliminal for the headset.");
    expect(await inside({ kind: "inside", pid: 7 })).toBeUndefined();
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
    await show({ enabled: true, mode: "screen" });
    ipcMock.headsetState.mockClear();
    await act(async () => vi.advanceTimersByTimeAsync(5000));
    expect(ipcMock.headsetState).not.toHaveBeenCalled();
  });

  it("go on naming the game the headset shows while the game has no window", async () => {
    vi.useFakeTimers();
    const showing = { kind: "showing", pid: 7, other_tracker: false } as const;
    expect(await says(showing, [running(7, "F.E.A.R.")])).toBe("Showing F.E.A.R. in the headset.");
    await act(async () => root.render(<VrGroup games={[]} />));
    await act(async () => vi.advanceTimersByTimeAsync(3000));
    expect(status()).toBe("Showing F.E.A.R. in the headset.");
    ipcMock.headsetState.mockResolvedValue({ ...showing, pid: 8 });
    await act(async () => vi.advanceTimersByTimeAsync(1000));
    expect(status()).toBeUndefined();
  });

  it("follow the headset's movement until that is turned off, and reset it when it is turned on again", async () => {
    ipcMock.headsetState.mockResolvedValue({ kind: "waiting" });
    await show({ enabled: true, mode: "screen" });
    expect(help("headset_tracking")).toContain("a running webcam stops, and it starts again afterwards");
    ipcMock.changeSettings.mockResolvedValue(view({ mode: "screen", headset_tracking: false }));
    await act(async () => follow()!.click());
    expect(ipcMock.changeSettings).toHaveBeenLastCalledWith({ kind: "set", setting: { key: "vr_headset_tracking", value: false } });
    expect(follow()!.getAttribute("aria-checked")).toBe("false");
    await act(async () => follow()!.click());
    expect(ipcMock.changeSettings).toHaveBeenLastCalledWith({ kind: "reset", key: { key: "vr_headset_tracking" } });
  });
});
