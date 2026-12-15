// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// @vitest-environment jsdom
import { act } from "react";
import { createRoot, type Root } from "react-dom/client";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import type { CameraInfo, SettingsView, WebcamView } from "@/lib/ipc";

const changeSetting = vi.hoisted(() => vi.fn());
vi.mock("@/lib/settings", () => ({ changeSetting }));
vi.mock("@/lib/defaults", () => ({ useDefaults: () => ({ state: null, error: null }), loadDefaults: () => undefined }));
const listed = vi.hoisted(() => ({ cameras: [] as CameraInfo[] }));
vi.mock("@/lib/cameras", () => ({ useCameras: () => ({ cameras: listed.cameras, error: null }), listCameras: () => undefined, relistCameras: () => undefined }));

import { AutoSwitches, recenterTip } from "./AutoSwitch";
import { t } from "@/lib/i18n";
import { GAMES_TIP_READ, resetTips, SEND_OFF_READ, TIPS_READ, TRACKER_TIPS_READ } from "@/lib/tips";

(globalThis as { IS_REACT_ACT_ENVIRONMENT?: boolean }).IS_REACT_ACT_ENVIRONMENT = true;

let container: HTMLDivElement;
let root: Root;

beforeEach(() => {
  container = document.createElement("div");
  document.body.appendChild(container);
  root = createRoot(container);
  changeSetting.mockReset();
  changeSetting.mockResolvedValue(undefined);
  listed.cameras = [];
  // The test environment's localStorage keeps nothing; the window's WebView2 one does.
  const kept = new Map<string, string>();
  vi.stubGlobal("localStorage", { getItem: (k: string) => kept.get(k) ?? null, setItem: (k: string, v: string) => void kept.set(k, v) });
  resetTips();
});

afterEach(() => {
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
    recenter_key: "Delete",
    tracker_port: 4242,
    tracker_port_set: false,
    webcam: { camera: null, auto_start: true, send_port: null, ...webcam },
  }) as SettingsView;
/** The first-start bubbles are read, and with `sentOff` the send-off after them too. */
const read = (sentOff = true) => {
  localStorage.setItem(TIPS_READ, "1");
  localStorage.setItem(TRACKER_TIPS_READ, "1");
  localStorage.setItem(GAMES_TIP_READ, "1");
  if (sentOff) localStorage.setItem(SEND_OFF_READ, "1");
};

const show = (s: SettingsView, port = 4242, sendOffNow = true) =>
  act(async () => root.render(<AutoSwitches settings={s} port={port} webcam={null} onWebcam={() => undefined} askCamera="no" sendOffNow={sendOffNow} />));
const sw = (id: string) => container.querySelector<HTMLButtonElement>(`[role="switch"][aria-labelledby="${id}-label"]`)!;
const bubble = () => container.querySelector('[role="note"]');
const button = (text: string) => [...container.querySelectorAll("button")].find((b) => b.textContent === text)!;
const click = (b: HTMLElement) => act(async () => b.click());

describe("the Auto inject and Auto webcam switches", () => {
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
    await act(async () => root.render(<AutoSwitches settings={settings({ camera: "cam1" })} port={4242} webcam={webcam} onWebcam={() => undefined} askCamera="no" sendOffNow />));
    expect(container.querySelector<HTMLSelectElement>("#rail-webcam")!.value).toBe("cam2");
  });

  it("asks for a webcam to be picked only once the first-start bubbles are read, and sends the player off after the pick", async () => {
    listed.cameras = [
      { id: "cam1", name: "Cam" },
      { id: "cam2", name: "Other" },
    ];
    const asking = (camera: string | null = null) =>
      act(async () => root.render(<AutoSwitches settings={settings({ camera })} port={4242} webcam={null} onWebcam={() => undefined} askCamera="now" sendOffNow />));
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
      act(async () => root.render(<AutoSwitches settings={settings()} port={4242} webcam={null} onWebcam={() => undefined} askCamera={askCamera} sendOffNow />));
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
    await act(async () => root.render(<AutoSwitches settings={settings({ auto_start: false })} port={4242} webcam={running} onWebcam={() => undefined} askCamera="no" sendOffNow />));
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

  it("turn Auto inject off and Auto webcam off and back to its default", async () => {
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
    expect(bubble()!.textContent).toContain("1 of 5");
    expect(sw("rail-auto").parentElement!.parentElement!.contains(bubble())).toBe(true);
    await click(button("Next"));
    expect(bubble()!.textContent).toContain(t("tip.webcam"));
    expect(bubble()!.textContent).toContain("2 of 5");
    expect(sw("rail-auto-webcam").parentElement!.parentElement!.contains(bubble())).toBe(true);
    expect(sw("rail-auto-webcam").getAttribute("aria-describedby")).toContain("rail-auto-webcam-tip");
    expect(localStorage.getItem(TIPS_READ)).toBeNull();
    await click(button("Next"));
    expect(bubble()!.textContent).toContain(recenterTip("Delete"));
    expect(bubble()!.textContent).toContain("3 of 5");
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
