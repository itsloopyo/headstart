// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// @vitest-environment jsdom
import { act } from "react";
import { createRoot, type Root } from "react-dom/client";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { stereoOff, vrOff } from "@/lib/testStereo";
import type { CameraInfo, SettingsView, StartupView, TrackerView, WebcamView } from "@/lib/ipc";

const changeSetting = vi.hoisted(() => vi.fn());
const ipcMock = vi.hoisted(() => ({ startWithWindows: vi.fn(), setStartWithWindows: vi.fn() }));
vi.mock("@/lib/ipc", () => ({ ipc: ipcMock }));
vi.mock("@/lib/settings", () => ({ changeSetting }));
vi.mock("@/lib/defaults", () => ({ useDefaults: () => ({ state: null, error: null }), loadDefaults: () => undefined }));
const listed = vi.hoisted(() => ({ cameras: [] as CameraInfo[] }));
vi.mock("@/lib/cameras", () => ({ useCameras: () => ({ cameras: listed.cameras, error: null }), listCameras: () => undefined, relistCameras: () => undefined }));

import { AutoSwitches, recenterTip, vrTip } from "./AutoSwitch";
import { t } from "@/lib/i18n";
import { GAMES_TIP_READ, resetTips, SEND_OFF_READ, STEREO_TIP_READ, TIPS_READ, TRACKER_TIPS_READ, VR_TIP_READ } from "@/lib/tips";

(globalThis as { IS_REACT_ACT_ENVIRONMENT?: boolean }).IS_REACT_ACT_ENVIRONMENT = true;

let container: HTMLDivElement;
let root: Root;

beforeEach(() => {
  container = document.createElement("div");
  document.body.appendChild(container);
  root = createRoot(container);
  changeSetting.mockReset();
  changeSetting.mockResolvedValue(undefined);
  ipcMock.startWithWindows.mockReset().mockResolvedValue({ on: false, other: null });
  ipcMock.setStartWithWindows.mockReset();
  listed.cameras = [];
  // The test environment's localStorage keeps nothing; the window's WebView2 one does.
  const kept = new Map<string, string>();
  vi.stubGlobal("localStorage", { getItem: (k: string) => kept.get(k) ?? null, setItem: (k: string, v: string) => void kept.set(k, v) });
  vi.spyOn(navigator, "userAgent", "get").mockReturnValue("Mozilla/5.0 (Windows NT 10.0; Win64; x64)");
  resetTips();
});

afterEach(() => {
  vi.restoreAllMocks();
  vi.unstubAllGlobals();
  act(() => root.unmount());
  container.remove();
});

const settings = (webcam: Partial<SettingsView["webcam"]> = {}) =>
  ({
    language: "en",
    language_set: false,
    system_language: "en",
    auto_mode: true,
    update_automatically: true,
    recenter_key: "Delete",
    tracker_port: 4242,
    tracker_port_set: false,
    tracker_response: false,
    webcam: { camera: null, auto_start: true, send_port: null, ...webcam },
    stereo: stereoOff(),
    vr: vrOff(),
  }) as SettingsView;
/** The first-start bubbles are read, and with `sentOff` the send-off after them too. */
const read = (sentOff = true) => {
  localStorage.setItem(TIPS_READ, "1");
  localStorage.setItem(STEREO_TIP_READ, "1");
  localStorage.setItem(VR_TIP_READ, "1");
  localStorage.setItem(TRACKER_TIPS_READ, "1");
  localStorage.setItem(GAMES_TIP_READ, "1");
  if (sentOff) localStorage.setItem(SEND_OFF_READ, "1");
};

const show = (s: SettingsView, port = 4242, sendOffNow = true) =>
  act(async () => root.render(<AutoSwitches settings={s} port={port} tracker={null} webcam={null} onWebcam={() => undefined} askCamera="no" sendOffNow={sendOffNow} />));
const sw = (id: string) => container.querySelector<HTMLButtonElement>(`[role="switch"][aria-labelledby="${id}-label"]`)!;
const bubble = () => container.querySelector('[role="note"]');
const button = (text: string) => [...container.querySelectorAll("button")].find((b) => b.textContent === text)!;
const click = (b: HTMLElement) => act(async () => b.click());

describe("the Auto head tracking and Auto webcam switches", () => {
  it("hands the tracker and whether the webcam feeds HeadStart to the ports", async () => {
    read();
    const tracker: TrackerView = { port: 4242, error: null, stopped: false, for_page: false, idle: false, state: null, players: [], smoothing_error: null };
    const line = async (feeds: boolean) => {
      const webcam = { session: null, feeds_headstart: feeds } as WebcamView;
      await act(async () => root.render(<AutoSwitches settings={settings()} port={4242} tracker={tracker} webcam={webcam} onWebcam={() => undefined} askCamera="no" sendOffNow />));
      return container.querySelector("#rail-listen-state")!.textContent;
    };
    expect(await line(false)).toBe("Waiting for tracker");
    expect(await line(true)).toBe("Waiting for webcam");
  });

  it("saves whose curves player 1's tracker uses, and says when that could not be saved", async () => {
    read();
    await show(settings());
    await click(button("HeadStart"));
    expect(changeSetting).toHaveBeenLastCalledWith({ kind: "set", setting: { key: "tracker_response", value: true } });
    await show({ ...settings(), tracker_response: true });
    changeSetting.mockRejectedValueOnce("the disk is full");
    await click(button("Tracker"));
    expect(changeSetting).toHaveBeenLastCalledWith({ kind: "set", setting: { key: "tracker_response", value: false } });
    expect(container.querySelector('[role="alert"]')!.textContent).toContain("the disk is full");
  });

  it("has the two ports under them, and the webcam picker once there are two cameras", async () => {
    read();
    await show(settings({ send_port: 4300 }));
    expect(container.querySelector<HTMLInputElement>("#rail-input-port")!.value).toBe("4242");
    expect(container.querySelector<HTMLInputElement>("#rail-output-port")!.value).toBe("4300");
    expect(container.querySelector("#rail-webcam")).toBeNull();
    listed.cameras = [
      { id: "cam1", name: "Cam" },
      { id: "cam2", name: "Other" },
    ];
    const webcam = { camera: "cam2", session: null } as WebcamView;
    await act(async () => root.render(<AutoSwitches settings={settings({ camera: "cam1" })} port={4242} tracker={null} webcam={webcam} onWebcam={() => undefined} askCamera="no" sendOffNow />));
    expect(container.querySelector<HTMLSelectElement>("#rail-webcam")!.value).toBe("cam2");
  });

  it("asks for a webcam to be picked only once the first-start bubbles are read, and sends the player off after the pick", async () => {
    listed.cameras = [
      { id: "cam1", name: "Cam" },
      { id: "cam2", name: "Other" },
    ];
    const asking = (camera: string | null = null) =>
      act(async () => root.render(<AutoSwitches settings={settings({ camera })} port={4242} tracker={null} webcam={null} onWebcam={() => undefined} askCamera="now" sendOffNow />));
    await asking();
    expect(container.querySelectorAll('[role="note"]').length).toBe(1);
    expect(bubble()!.textContent).toContain(t("tip.inject"));
    await click(button("Skip"));
    expect(container.querySelectorAll('[role="note"]').length).toBe(1);
    expect(bubble()!.textContent).toContain("More than one webcam is plugged in. Pick the one to track with.");
    await asking("cam2");
    expect(container.querySelectorAll('[role="note"]').length).toBe(1);
    expect(bubble()!.querySelector("p")!.textContent).toBe("You're good to go. Start a supported game and have fun!");
    expect(container.querySelector("#rail-webcam")!.closest("div.relative")!.contains(bubble())).toBe(true);
    await click(button("Got it"));
    expect(bubble()).toBeNull();
    expect(localStorage.getItem(SEND_OFF_READ)).toBe("1");
  });

  it("holds the send-off back while the question about the webcam waits for the window, and says which webcam is used when it is put off", async () => {
    listed.cameras = [
      { id: "cam1", name: "Cam" },
      { id: "cam2", name: "Other" },
    ];
    read(false);
    const asking = (askCamera: "now" | "later" | "no") =>
      act(async () => root.render(<AutoSwitches settings={settings()} port={4242} tracker={null} webcam={null} onWebcam={() => undefined} askCamera={askCamera} sendOffNow />));
    await asking("later");
    expect(bubble()).toBeNull();
    await asking("now");
    expect(bubble()!.textContent).toContain("More than one webcam is plugged in.");
    await click(button("Not now"));
    expect(bubble()!.querySelector("p")!.textContent).toBe("Auto webcam will use Cam unless you pick another here. Start a supported game and have fun!");
  });

  it("sends the player off in words for the switches as they stand, beside the webcam row when there is no webcam to pick", async () => {
    listed.cameras = [{ id: "cam1", name: "Cam" }];
    read(false);
    const line = () => bubble()!.querySelector("p")!.textContent;
    const byHand = "Before you play, start the webcam on the Tracker page or your own tracker. Then start a supported game and have fun!";
    await show(settings());
    expect(line()).toBe("You're good to go. Start a supported game and have fun!");
    expect(bubble()!.parentElement).toBe(container.querySelector('button[aria-label="Look again"]')!.closest(".relative"));
    expect(bubble()!.parentElement!.className).toContain("relative");
    await show({ ...settings(), auto_mode: false });
    expect(line()).toBe("You're good to go. Start a game from the Games page and have fun!");
    await show(settings({ auto_start: false }));
    expect(line()).toBe(byHand);
    await show(settings({ send_port: 5000 }));
    expect(line()).toBe(byHand);
    await show(settings({ send_port: 4242 }));
    expect(line()).toBe("You're good to go. Start a supported game and have fun!");
    const running = { camera: "cam1", session: { running: true, error: null } } as WebcamView;
    await act(async () => root.render(<AutoSwitches settings={settings({ auto_start: false })} port={4242} tracker={null} webcam={running} onWebcam={() => undefined} askCamera="no" sendOffNow />));
    expect(line()).toBe("You're good to go. Start a supported game and have fun!");
  });

  it("keeps the send-off back until the window says it may show", async () => {
    listed.cameras = [{ id: "cam1", name: "Cam" }];
    read(false);
    await show(settings(), 4242, false);
    expect(bubble()).toBeNull();
    expect(localStorage.getItem(SEND_OFF_READ)).toBeNull();
    await show(settings());
    expect(bubble()!.textContent).toContain("You're good to go.");
  });

  it("shows the send-off once: not again after Got it, in this window or the next", async () => {
    listed.cameras = [{ id: "cam1", name: "Cam" }];
    read(false);
    await show(settings());
    await click(button("Got it"));
    expect(bubble()).toBeNull();
    expect(localStorage.getItem(SEND_OFF_READ)).toBe("1");
    act(() => root.unmount());
    root = createRoot(container);
    resetTips();
    await show(settings());
    expect(bubble()).toBeNull();
  });

  it("have the 3D and VR switches below them, 3D off until it is turned on and reset when it is turned off", async () => {
    read();
    await show(settings());
    const ids = [...container.querySelectorAll('[role="switch"]')].map((b) => b.getAttribute("aria-labelledby"));
    expect(ids.slice(0, 4)).toEqual(["rail-auto-label", "rail-auto-webcam-label", "rail-stereo-label", "rail-vr-label"]);
    expect(container.querySelector("#rail-stereo-label")!.textContent).toBe("3D display");
    expect(container.querySelector("#rail-stereo-desc")!.textContent).toBe("Draws games for a 3D display or 3D glasses.");
    expect(sw("rail-stereo").getAttribute("aria-checked")).toBe("false");
    await click(sw("rail-stereo"));
    expect(changeSetting).toHaveBeenLastCalledWith({ kind: "set", setting: { key: "stereo_enabled", value: true } });
    await show({ ...settings(), stereo: { ...stereoOff(), enabled: true } });
    expect(sw("rail-stereo").getAttribute("aria-checked")).toBe("true");
    await click(sw("rail-stereo"));
    expect(changeSetting).toHaveBeenLastCalledWith({ kind: "reset", key: { key: "stereo_enabled" } });
  });

  it("turn VR on and off without touching 3D, and keep that it was turned off", async () => {
    read();
    await show(settings());
    expect(container.querySelector("#rail-vr-label")!.textContent).toBe("VR headset");
    expect(container.querySelector("#rail-vr-desc")!.textContent).toBe("Shows games in your VR headset.");
    expect(sw("rail-vr").getAttribute("aria-checked")).toBe("false");
    await click(sw("rail-vr"));
    expect(changeSetting).toHaveBeenLastCalledWith({ kind: "set", setting: { key: "vr_enabled", value: true } });
    await show({ ...settings(), vr: { ...vrOff(), enabled: true } });
    expect(sw("rail-vr").getAttribute("aria-checked")).toBe("true");
    expect(sw("rail-stereo").getAttribute("aria-checked")).toBe("false");
    await click(sw("rail-vr"));
    expect(changeSetting).toHaveBeenLastCalledWith({ kind: "set", setting: { key: "vr_enabled", value: false } });
  });

  it("show the VR switch and its bubble on Linux", async () => {
    vi.spyOn(navigator, "userAgent", "get").mockReturnValue("Mozilla/5.0 (X11; Linux x86_64)");
    resetTips();
    await show(settings());
    expect(sw("rail-stereo")).not.toBeNull();
    expect(sw("rail-vr")).not.toBeNull();
    expect(bubble()!.textContent).toContain("1 of 7");
    await click(button("Next"));
    await click(button("Next"));
    await click(button("Next"));
    expect(bubble()!.textContent).toContain(vrTip("Home, Ctrl+Shift+V"));
  });

  it("name the VR key in its bubble, or say only what the switch does", () => {
    expect(vrTip("Home, Ctrl+Shift+V")).toBe("Turn this on to play in your VR headset. After that, Home or Ctrl+Shift+V jumps between VR and flat while you play.");
    expect(vrTip("")).toBe("Turn this on to play in your VR headset.");
  });

  it("say when the games were not given the 3D settings, and why", async () => {
    read();
    await show(settings());
    expect(container.querySelector('[role="alert"]')).toBeNull();
    const unwritten = "making C:\\R\\games: Access is denied.";
    // With 3D off too: the games' file still says it is on.
    for (const enabled of [true, false]) {
      await show({ ...settings(), stereo: { ...stereoOff(), enabled, unwritten } });
      expect(container.querySelector('[role="alert"]')!.textContent).toBe("HeadStart could not pass your 3D and VR settings on to your games.making C:\\R\\games: Access is denied.");
    }
  });

  it("turn Auto head tracking off and Auto webcam off and back to its default", async () => {
    read();
    await show(settings());
    await click(sw("rail-auto"));
    expect(changeSetting).toHaveBeenLastCalledWith({ kind: "set", setting: { key: "auto_mode", value: false } });
    await click(sw("rail-auto-webcam"));
    expect(changeSetting).toHaveBeenLastCalledWith({ kind: "set", setting: { key: "webcam_auto_start", value: false } });
    await show(settings({ auto_start: false }));
    expect(sw("rail-auto-webcam").getAttribute("aria-checked")).toBe("false");
    await click(sw("rail-auto-webcam"));
    expect(changeSetting).toHaveBeenLastCalledWith({ kind: "reset", key: { key: "webcam_auto_start" } });
  });

  it("turns Auto update off with one setting and back on by resetting it", async () => {
    read();
    await show(settings());
    expect(sw("rail-auto-update").getAttribute("aria-checked")).toBe("true");
    await click(sw("rail-auto-update"));
    expect(changeSetting).toHaveBeenLastCalledWith({ kind: "set", setting: { key: "update_automatically", value: false } });
    await show({ ...settings(), update_automatically: false });
    expect(sw("rail-auto-update").getAttribute("aria-checked")).toBe("false");
    await click(sw("rail-auto-update"));
    expect(changeSetting).toHaveBeenLastCalledWith({ kind: "reset", key: { key: "update_automatically" } });
  });

  it("says what each switch does on hover and to a screen reader", async () => {
    read();
    await show(settings());
    for (const [id, key] of [
      ["rail-auto", "auto.switch.inject.help"],
      ["rail-auto-webcam", "auto.switch.webcam.help"],
      ["rail-auto-update", "update.help"],
      ["rail-startup", "settings.startup.help"],
    ] as const) {
      expect(sw(id).closest("[title]")!.getAttribute("title")).toBe(t(key));
      expect(sw(id).getAttribute("aria-describedby")).toContain(`${id}-desc`);
      expect(container.querySelector(`#${id}-desc`)!.textContent).toBe(t(key));
    }
  });

  it("says the webcam waits for Start while it sends to another port", async () => {
    read();
    await show(settings({ send_port: 5000 }));
    expect(container.textContent).toContain("The webcam sends to port 5000, so it only starts when you press Start.");
    await show(settings({ send_port: 4242 }));
    expect(container.textContent).not.toContain("only starts when you press Start");
  });

  it("shows a bubble beside each switch and then the recenter key, and remembers the switches' once the second is passed", async () => {
    await show(settings());
    expect(bubble()!.textContent).toContain(t("tip.inject"));
    expect(bubble()!.textContent).toContain("1 of 7");
    expect(sw("rail-auto").parentElement!.parentElement!.contains(bubble())).toBe(true);
    expect(bubble()!.closest("[title]")).toBeNull();
    await click(button("Next"));
    expect(bubble()!.textContent).toContain(t("tip.webcam"));
    expect(bubble()!.textContent).toContain("2 of 7");
    expect(sw("rail-auto-webcam").parentElement!.parentElement!.contains(bubble())).toBe(true);
    expect(sw("rail-auto-webcam").getAttribute("aria-describedby")).toContain("rail-auto-webcam-tip");
    expect(localStorage.getItem(TIPS_READ)).toBeNull();
    await click(button("Next"));
    expect(bubble()!.textContent).toContain(t("tip.stereo"));
    expect(bubble()!.textContent).toContain("3 of 7");
    await click(button("Next"));
    expect(bubble()!.textContent).toContain(vrTip("Home, Ctrl+Shift+V"));
    expect(bubble()!.textContent).toContain("4 of 7");
    expect(sw("rail-vr").parentElement!.parentElement!.contains(bubble())).toBe(true);
    await click(button("Next"));
    expect(bubble()!.textContent).toContain(recenterTip("Delete"));
    expect(bubble()!.textContent).toContain("5 of 7");
    expect(container.querySelector('[role="group"][aria-labelledby="rail-recenter-label"]')!.contains(bubble())).toBe(true);
    expect(container.querySelector('[role="group"]')!.getAttribute("aria-describedby")).toContain("rail-recenter-tip");
    expect(localStorage.getItem(TIPS_READ)).toBe("1");
    expect(localStorage.getItem(TRACKER_TIPS_READ)).toBeNull();
    await click(button("Next"));
    // The tour goes on at the rail's Tracker and Games buttons, which this test does not draw.
    expect(bubble()).toBeNull();
  });

  it("names the recenter keys in its bubble, or says none is set", () => {
    expect(recenterTip("Delete, Ctrl+Shift+R")).toContain("press Delete or Ctrl+Shift+R.");
    expect(recenterTip("")).toBe("Add a key here to recenter the webcam when the view drifts.");
  });

  it("remembers every bubble when one is skipped, and goes to the send-off", async () => {
    await show(settings());
    await click(button("Skip"));
    expect(bubble()!.querySelector("p")!.textContent).toBe("HeadStart can't find a webcam. Plug one in, or track with your phone or another tracker.");
    expect(localStorage.getItem(TIPS_READ)).toBe("1");
    expect(localStorage.getItem(TRACKER_TIPS_READ)).toBe("1");
    expect(localStorage.getItem(GAMES_TIP_READ)).toBe("1");
    expect(localStorage.getItem(SEND_OFF_READ)).toBeNull();
  });

  it("shows no bubble once they have been read", async () => {
    read();
    await show(settings());
    expect(bubble()).toBeNull();
  });

  it("says why a setting could not be saved", async () => {
    changeSetting.mockRejectedValue("settings.toml is read-only");
    read();
    await show(settings());
    await click(sw("rail-auto"));
    expect(container.textContent).toContain("settings.toml is read-only");
  });
});

describe("the start with the system switch", () => {
  const label = () => container.querySelector("#rail-startup-label")!.textContent;
  const on = () => sw("rail-startup").getAttribute("aria-checked") === "true";
  const focus = () => act(async () => void window.dispatchEvent(new Event("focus")));

  it("names the system Headstart runs on", async () => {
    read();
    const agent = vi.spyOn(navigator, "userAgent", "get");
    agent.mockReturnValue("Mozilla/5.0 (Windows NT 10.0; Win64; x64)");
    await show(settings());
    expect(label()).toBe("Start with Windows");
    agent.mockReturnValue("Mozilla/5.0 (X11; Linux x86_64)");
    act(() => root.unmount());
    root = createRoot(container);
    await show(settings());
    expect(label()).toBe("Start with Linux");
    agent.mockRestore();
  });

  it("takes no click until the system's own setting is read, then changes it", async () => {
    read();
    let answer: (v: StartupView) => void = () => {};
    ipcMock.startWithWindows.mockReturnValue(new Promise<StartupView>((r) => (answer = r)));
    await show(settings());
    expect(sw("rail-startup").disabled).toBe(true);
    await act(async () => answer({ on: false, other: null }));
    expect(sw("rail-startup").disabled).toBe(false);
    ipcMock.setStartWithWindows.mockResolvedValue({ on: true, other: null });
    await click(sw("rail-startup"));
    expect(ipcMock.setStartWithWindows).toHaveBeenCalledWith(true);
    expect(on()).toBe(true);
    expect(changeSetting).not.toHaveBeenCalled();
  });

  it("reads it again when the window comes to the front, as Task Manager changes it too", async () => {
    read();
    await show(settings());
    expect(on()).toBe(false);
    ipcMock.startWithWindows.mockResolvedValue({ on: true, other: null });
    await focus();
    expect(on()).toBe(true);
  });

  it("keeps a click's answer over a read asked before it that answers after it", async () => {
    read();
    await show(settings());
    let late: (v: StartupView) => void = () => {};
    ipcMock.startWithWindows.mockReturnValue(new Promise<StartupView>((r) => (late = r)));
    await focus();
    ipcMock.setStartWithWindows.mockResolvedValue({ on: true, other: null });
    await click(sw("rail-startup"));
    await act(async () => late({ on: false, other: null }));
    expect(on()).toBe(true);
  });

  it("names another copy that starts instead, and says why a change failed", async () => {
    read();
    ipcMock.startWithWindows.mockResolvedValue({ on: false, other: "C:/old/headstart.exe" });
    await show(settings());
    expect(container.querySelector("#rail-startup-note")!.textContent).toBe("Signing in starts another copy of it: C:/old/headstart.exe.");
    ipcMock.setStartWithWindows.mockRejectedValue("access denied");
    await click(sw("rail-startup"));
    expect(container.querySelector('[role="alert"]')!.textContent).toContain("HeadStart could not change whether it starts when you sign in.");
    expect(container.querySelector('[role="alert"]')!.textContent).toContain("access denied");
    expect(on()).toBe(false);
    await focus();
    expect(container.querySelector('[role="alert"]')!.textContent).toContain("access denied");
    ipcMock.setStartWithWindows.mockResolvedValue({ on: true, other: null });
    await click(sw("rail-startup"));
    expect(container.querySelector('[role="alert"]')).toBeNull();
  });

  it("says why a change failed when the window came to the front before it did", async () => {
    read();
    await show(settings());
    let fail: (why: string) => void = () => {};
    ipcMock.setStartWithWindows.mockReturnValue(new Promise<StartupView>((_, no) => (fail = no)));
    await click(sw("rail-startup"));
    await focus();
    await act(async () => fail("access denied"));
    expect(container.querySelector('[role="alert"]')!.textContent).toContain("access denied");
  });

  it("says why it could not be read until a read works", async () => {
    read();
    ipcMock.startWithWindows.mockRejectedValue("the registry did not answer");
    await show(settings());
    expect(container.querySelector('[role="alert"]')!.textContent).toContain("the registry did not answer");
    ipcMock.startWithWindows.mockResolvedValue({ on: true, other: null });
    await focus();
    expect(container.querySelector('[role="alert"]')).toBeNull();
    expect(on()).toBe(true);
  });
});
