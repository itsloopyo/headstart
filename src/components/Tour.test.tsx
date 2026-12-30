// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// @vitest-environment jsdom
import { act } from "react";
import { createRoot, type Root } from "react-dom/client";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { stereoOff, vrOff } from "@/lib/testStereo";
import type { SettingsView } from "@/lib/ipc";

vi.mock("@/lib/ipc", () => ({ ipc: { startWithWindows: async () => ({ on: false, other: null }) } }));
vi.mock("@/lib/settings", () => ({ changeSetting: vi.fn() }));
vi.mock("@/lib/defaults", () => ({ useDefaults: () => ({ state: null, error: null }), loadDefaults: () => undefined }));
vi.mock("@/lib/cameras", () => ({ useCameras: () => ({ cameras: [{ id: "cam1", name: "Cam" }], error: null }), listCameras: () => undefined, relistCameras: () => undefined }));
vi.mock("./Discord", () => ({ DiscordRow: () => null }));

import { AutoSwitches, recenterTip, vrTip } from "./AutoSwitch";
import { t } from "@/lib/i18n";
import { gamesTip, GameRail, udpTip } from "./GameRail";
import { GAMES_TIP_READ, resetTips, SEND_OFF_READ, STEREO_TIP_READ, TIPS_READ, TRACKER_TIPS_READ, VR_TIP_READ } from "@/lib/tips";

(globalThis as { IS_REACT_ACT_ENVIRONMENT?: boolean }).IS_REACT_ACT_ENVIRONMENT = true;

let container: HTMLDivElement;
let root: Root;
let kept: Map<string, string>;

beforeEach(() => {
  container = document.createElement("div");
  document.body.appendChild(container);
  root = createRoot(container);
  // The test environment's localStorage keeps nothing; the window's WebView2 one does.
  kept = new Map();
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

const settings = {
  language: "en",
  language_set: false,
  system_language: "en",
  auto_mode: false,
  recenter_key: "Delete, Ctrl+Shift+R",
  tracker_port: 4242,
  tracker_port_set: false,
  tracker_response: false,
  webcam: { camera: null, auto_start: true, send_port: null },
  stereo: stereoOff(),
  vr: vrOff(),
} as unknown as SettingsView;
const nothing = () => {};

/** The rail as the window draws it: the switches above the pages. */
const show = (port: number | null = 4242) =>
  act(async () =>
    root.render(
      <>
        <AutoSwitches settings={settings} port={4242} tracker={null} webcam={null} onWebcam={() => undefined} askCamera="no" sendOffNow />
        <GameRail
          games={[]}
          selected={null}
          onSelect={nothing}
          loading={false}
          catalogShown={false}
          catalogNote=""
          onCatalog={nothing}
          settingsShown={false}
          onSettings={nothing}
          trackerShown={false}
          trackerNote=""
          onTracker={nothing}
          supportShown={false}
          onSupport={nothing}
          port={port}
        />
      </>,
    ),
  );
const bubble = () => container.querySelector('[role="note"]');
const SEND_OFF = "You're good to go. Start a game from the Games page and have fun!";
const button = (text: string) => [...container.querySelectorAll("button")].find((b) => b.textContent === text)!;
const click = (text: string) => act(async () => button(text).click());
const escape = () => act(async () => bubble()!.dispatchEvent(new KeyboardEvent("keydown", { key: "Escape", bubbles: true })));
/** The window opened again: the tour starts from what storage says. */
const reopen = async () => {
  act(() => root.unmount());
  root = createRoot(container);
  resetTips();
  await show();
};

describe("the first-start tour", () => {
  it("goes from the switches to the recenter key and the rail's Tracker and Games buttons, numbered out of seven, then sends the player off", async () => {
    await show();
    const seen: string[] = [];
    const at = ["rail-auto-tip", "rail-auto-webcam-tip", "rail-stereo-tip", "rail-vr-tip", "rail-recenter-tip", "rail-udp-tip", "rail-games-tip"];
    for (const text of [t("tip.inject"), t("tip.webcam"), t("tip.stereo"), vrTip("Home, Ctrl+Shift+V"), recenterTip("Delete, Ctrl+Shift+R"), udpTip(4242), gamesTip()]) {
      expect(bubble()!.textContent).toContain(text);
      expect(bubble()!.querySelector("p")!.id).toBe(at[seen.length]);
      seen.push(bubble()!.textContent!.match(/\d of \d/)![0]);
      await click(text === gamesTip() ? "Got it" : "Next");
    }
    expect(seen).toEqual(["1 of 7", "2 of 7", "3 of 7", "4 of 7", "5 of 7", "6 of 7", "7 of 7"]);
    expect(container.querySelectorAll('[role="note"]').length).toBe(1);
    expect(bubble()!.textContent).toBe(`${SEND_OFF}Got it`);
    expect([kept.get(TIPS_READ), kept.get(STEREO_TIP_READ), kept.get(VR_TIP_READ), kept.get(TRACKER_TIPS_READ), kept.get(GAMES_TIP_READ), kept.get(SEND_OFF_READ)]).toEqual(["1", "1", "1", "1", "1", undefined]);
    expect(document.activeElement).toBe(button("Got it"));
    await click("Got it");
    expect(bubble()).toBeNull();
    expect(kept.get(SEND_OFF_READ)).toBe("1");
    await reopen();
    expect(bubble()).toBeNull();
  });

  it("gives the next bubble's button the focus Next took away", async () => {
    await show();
    await click("Next");
    expect(document.activeElement).toBe(button("Next"));
    await click("Next");
    await click("Next");
    await click("Next");
    expect(bubble()!.textContent).toContain(recenterTip("Delete, Ctrl+Shift+R"));
    expect(document.activeElement).toBe(button("Next"));
  });

  it("marks every bubble read when one in the rail is skipped, or Escape is pressed, and goes to the send-off", async () => {
    kept.set(TIPS_READ, "1");
    await show();
    expect(bubble()!.textContent).toContain("1 of 5");
    await click("Skip");
    expect(bubble()!.textContent).toContain(SEND_OFF);
    expect(kept.get(TRACKER_TIPS_READ)).toBe("1");
    expect(kept.get(GAMES_TIP_READ)).toBe("1");

    kept.clear();
    await reopen();
    await escape();
    expect(bubble()!.textContent).toContain(SEND_OFF);
    expect([kept.get(TIPS_READ), kept.get(STEREO_TIP_READ), kept.get(VR_TIP_READ), kept.get(TRACKER_TIPS_READ), kept.get(GAMES_TIP_READ), kept.get(SEND_OFF_READ)]).toEqual(["1", "1", "1", "1", "1", undefined]);
    await escape();
    expect(bubble()).toBeNull();
    expect(kept.get(SEND_OFF_READ)).toBe("1");
  });

  it("sends off a player who read the bubbles before there was a send-off", async () => {
    kept.set(TIPS_READ, "1");
    kept.set(STEREO_TIP_READ, "1");
    kept.set(VR_TIP_READ, "1");
    kept.set(TRACKER_TIPS_READ, "1");
    kept.set(GAMES_TIP_READ, "1");
    await show();
    expect(bubble()!.textContent).toContain(SEND_OFF);
  });

  it.each([
    ["passed", () => click("Got it")],
    ["closed with Escape", escape],
  ])("shows a player who has read all the rest only the 3D and VR switches' bubbles, once, and no send-off after the last is %s", async (_, close) => {
    for (const key of [TIPS_READ, TRACKER_TIPS_READ, GAMES_TIP_READ, SEND_OFF_READ]) kept.set(key, "1");
    await show();
    for (const [id, says] of [["stereo", `${t("tip.stereo")}1 of 2SkipNext`], ["vr", `${vrTip("Home, Ctrl+Shift+V")}2 of 2Got it`]]) {
      expect(bubble()!.textContent).toBe(says);
      const at = container.querySelector(`[role="switch"][aria-describedby~="rail-${id}-tip"]`)!;
      expect(at.getAttribute("aria-describedby")).toBe(`rail-${id}-desc rail-${id}-tip`);
      expect(bubble()!.querySelector("p")!.id).toBe(`rail-${id}-tip`);
      expect(at.parentElement!.parentElement!.contains(bubble())).toBe(true);
      if (id === "stereo") await click("Next");
    }
    await close();
    expect(bubble()).toBeNull();
    expect([kept.get(STEREO_TIP_READ), kept.get(VR_TIP_READ)]).toEqual(["1", "1"]);
    await reopen();
    expect(bubble()).toBeNull();
  });

  it("does not show the 3D switch's bubble again once the tour is skipped at it", async () => {
    await show();
    await click("Next");
    await click("Next");
    expect(bubble()!.textContent).toContain(t("tip.stereo"));
    await click("Skip");
    expect(kept.get(STEREO_TIP_READ)).toBe("1");
    await reopen();
    expect(bubble()!.textContent).toBe(`${SEND_OFF}Got it`);
  });

  it("shows a player who read all but the last bubble, and the send-off, only the Games button's, numbered 1 of 1", async () => {
    kept.set(TIPS_READ, "1");
    kept.set(STEREO_TIP_READ, "1");
    kept.set(VR_TIP_READ, "1");
    kept.set(TRACKER_TIPS_READ, "1");
    kept.set(SEND_OFF_READ, "1");
    await show();
    expect(bubble()!.textContent).toContain(gamesTip());
    expect(bubble()!.textContent).toContain("1 of 1");
    await click("Got it");
    expect(bubble()).toBeNull();
    expect(kept.get(GAMES_TIP_READ)).toBe("1");
  });

  it("shows again the bubbles under a key whose last bubble was not passed when the window closed", async () => {
    await show();
    await click("Next");
    await reopen();
    expect(bubble()!.textContent).toContain(t("tip.inject"));
    expect(bubble()!.textContent).toContain("1 of 7");
    await click("Next");
    await click("Next");
    await click("Next");
    await click("Next");
    await reopen();
    expect(bubble()!.textContent).toContain(recenterTip("Delete, Ctrl+Shift+R"));
    expect(bubble()!.textContent).toContain("1 of 3");
  });

  it("waits for the tracker port before saying where to send", async () => {
    kept.set(TIPS_READ, "1");
    kept.set(STEREO_TIP_READ, "1");
    kept.set(VR_TIP_READ, "1");
    await show(null);
    await click("Next");
    expect(bubble()).toBeNull();
    await show(5000);
    expect(bubble()!.textContent).toContain(udpTip(5000));
  });
});
