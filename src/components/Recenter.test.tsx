// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// @vitest-environment jsdom
import { act } from "react";
import { evenResponse, evenView } from "@/lib/testResponse";
import { stereoOff, vrOff } from "@/lib/testStereo";
import { createRoot, type Root } from "react-dom/client";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import type {
  DefaultsRow,
  DefaultsState,
  GameOptionRow,
  GameOptions as Options,
  SettingsView,
  TrackerView,
  WebcamSession,
  WebcamView,
} from "@/lib/ipc";

const ipcMock = vi.hoisted(() => ({
  settingsState: vi.fn(),
  changeSettings: vi.fn(),
  defaultsState: vi.fn(),
  defaultsSetRows: vi.fn(),
  startWithWindows: vi.fn(),
  updateState: vi.fn(),
  setStartWithWindows: vi.fn(),
  packagesSize: vi.fn(),
  deletePackages: vi.fn(),
  gameSetRows: vi.fn(),
  webcamCameras: vi.fn(),
  webcamState: vi.fn(),
  webcamPreview: vi.fn(),
  webcamResponse: vi.fn(),
  responsePoses: vi.fn(),
  lanAddress: vi.fn(),
  firewallState: vi.fn(async () => ({ state: "open" })),
  holdTrackerPort: vi.fn(),
}));
vi.mock("@/lib/ipc", () => ({ ipc: ipcMock }));
vi.mock("@/lib/cameras", () => ({ useCameras: () => ({ cameras: [], error: null }), listCameras: () => undefined, relistCameras: () => undefined }));
vi.mock("@/components/HeadView", () => ({ HeadView: () => null }));
vi.mock("@/lib/windowShown", () => ({ useWindowShown: () => ({ shown: true, error: null }) }));

import { loadSettings, resetSettingsStore, useSettings } from "@/lib/settings";
import { publishDefaults, resetDefaultsStore } from "@/lib/defaults";
import { resetTips } from "@/lib/tips";
import { AutoSwitches } from "./AutoSwitch";
import { GameOptions } from "./GameOptions";
import { Settings } from "./Settings";
import { TrackerSources } from "./TrackerSources";
import { TrackerStatus } from "./TrackerStrip";
import { testWords } from "@/lib/testWords";

(globalThis as { IS_REACT_ACT_ENVIRONMENT?: boolean }).IS_REACT_ACT_ENVIRONMENT = true;

let container: HTMLDivElement;
let root: Root;

const view = (recenter_key: string, recenter_key_set = false): SettingsView => ({
  language: "en",
  language_set: false,
  system_language: "en",
  auto_mode: true,
  recenter_key,
  recenter_key_set,
  one_game_list: false,
  newest_first: false,
  favourite_games: [],
  quiet_games: [],
  close_to_tray: true,
  update_automatically: true,
  test_updates: false,
  firewall_warning: true,
  tracker_port: 4242,
  tracker_port_set: false,
  tracker_smoothing: { players: [], amount: 0.15, set: { players: false, amount: false } },
  tracker_response: false,
  webcam: { camera: "cam1", fov_deg: 56, fov_listed: null, smoothing: 0.75, moves: 0, move_filter: "one_euro", move_amount: 0.35, engine: "headlock", headlock_label: "Headlock", ask_camera: true, auto_start: true, send_port: null, camera_tilt: true, share: false, response: evenResponse(), set: { fov_deg: false, smoothing: false, moves: false, move_filter: false, move_amount: false, engine: false, ask_camera: false } },
  kept_old_mods: [],
  box_art: { ask: true, ask_set: false, offered: [] },
  stereo: stereoOff(),
  vr: vrOff(),
  path: "settings.toml",
});

async function withKey(key: string, set = false) {
  ipcMock.settingsState.mockResolvedValue({ state: "ready", view: view(key, set) });
  await act(() => loadSettings());
}

beforeEach(() => {
  container = document.createElement("div");
  document.body.appendChild(container);
  root = createRoot(container);
  for (const f of Object.values(ipcMock)) f.mockReset();
  resetSettingsStore();
  resetDefaultsStore();
  // The test environment's localStorage keeps nothing; the window's WebView2 one does.
  const kept = new Map<string, string>();
  vi.stubGlobal("localStorage", { getItem: (k: string) => kept.get(k) ?? null, setItem: (k: string, v: string) => void kept.set(k, v) });
  resetTips();
  ipcMock.startWithWindows.mockResolvedValue({ on: false, other: null });
  ipcMock.updateState.mockResolvedValue({ running: "0.1.0", phase: { state: "not_installed" }, content: { state: "settled" }, asks_password: false, problem: null });
  ipcMock.packagesSize.mockResolvedValue(0);
  ipcMock.webcamCameras.mockResolvedValue([{ id: "cam1", name: "Cam" }]);
  ipcMock.lanAddress.mockResolvedValue("192.168.1.2");
  ipcMock.holdTrackerPort.mockResolvedValue(undefined);
  ipcMock.webcamPreview.mockReturnValue(new Promise(() => undefined));
  ipcMock.webcamResponse.mockResolvedValue(evenView());
  ipcMock.responsePoses.mockResolvedValue(null);
});

afterEach(() => {
  vi.unstubAllGlobals();
  act(() => root.unmount());
  container.remove();
});

async function render(node: React.ReactNode) {
  await act(async () => root.render(node));
}

const text = () => container.textContent ?? "";

function key(el: Element, init: KeyboardEventInit & { keyCode: number }) {
  const e = new KeyboardEvent("keydown", { bubbles: true, cancelable: true, ...init });
  Object.defineProperty(e, "keyCode", { value: init.keyCode });
  act(() => {
    el.dispatchEvent(e);
  });
}

const hotkeyRow = (id: string, builtIn: string): DefaultsRow => ({
  id,
  section: "Hotkeys",
  key: id,
  codec: { kind: "hotkeys" },
  builtIn,
  help: "",
  ...testWords(id),
  read: null,
});

const defaults = (toggle: string): DefaultsState => ({
  kind: "absent",
  path: "Defaults.ini",
  keys: [
    { name: "End", vk: 0x23 },
    { name: "Home", vk: 0x24 },
    { name: "F9", vk: 0x78 },
  ],
  rows: [hotkeyRow("ToggleKey", toggle), hotkeyRow("YawModeKey", "Ctrl+Shift+Y")],
});

/** The rail's switches as the window draws them, from the settings the page last heard. */
function Rail() {
  const state = useSettings().state;
  return state?.state === "ready" ? <AutoSwitches settings={state.view} port={4242} webcam={null} onWebcam={() => undefined} askCamera="no" sendOffNow /> : null;
}

describe("the recenter key in the rail", () => {
  it("shows the key, records another, and sends the list as text", async () => {
    await withKey("Home");
    ipcMock.defaultsState.mockResolvedValue(defaults("End"));
    ipcMock.changeSettings.mockResolvedValue(view("Home, F9", true));
    await render(<Rail />);
    expect(container.querySelector('[aria-label="Recenter keys"]')?.textContent).toBe("Home");
    expect(text()).not.toContain("No key is set");
    expect(text()).not.toContain("recenters the webcam or a VR headset too");
    act(() => container.querySelector<HTMLButtonElement>('[aria-label="Add a key to Recenter"]')!.click());
    key(container.querySelector('[aria-label^="Press the new key for Recenter"]')!, { key: "F9", keyCode: 0x78 });
    await act(async () => undefined);
    expect(ipcMock.changeSettings).toHaveBeenCalledWith({ kind: "set", setting: { key: "recenter_key", value: "Home, F9" } });
    expect(container.querySelector('[aria-label="Recenter keys"]')?.textContent).toContain("F9");
  });

  it("says when no key is set", async () => {
    await withKey("");
    ipcMock.defaultsState.mockResolvedValue(defaults("End"));
    await render(<Rail />);
    expect(text()).toContain("No key is set, so the webcam and a VR headset keep the centre they take by themselves.");
  });

  it("warns when a key in Defaults.ini fires on the same press", async () => {
    await withKey("Ctrl+End", true);
    ipcMock.defaultsState.mockResolvedValue(defaults("End"));
    await render(<Rail />);
    expect(text()).toContain("In games, End also turns head tracking on and off, so pressing it there recenters the webcam or a VR headset too.");
    expect(container.querySelector('[aria-label="Reset “Recenter key” to its default"]')).not.toBeNull();
  });

  it("warns when it is the VR key too, where there is VR", async () => {
    ipcMock.defaultsState.mockResolvedValue(defaults("End"));
    await withKey("Home");
    await render(<Rail />);
    const both = "Home is both the VR key and the recenter key, so pressing it in a game does both.";
    expect(text()).not.toContain(both);
    const agent = vi.spyOn(navigator, "userAgent", "get").mockReturnValue("Mozilla/5.0 (Windows NT 10.0; Win64; x64)");
    await withKey("Home, F9");
    expect(text()).toContain(both);
    await withKey("F9");
    expect(text()).not.toContain("the VR key and the recenter key");
    agent.mockRestore();
  });

  it("checks for a clash against Defaults.ini as the Settings page last read it", async () => {
    await withKey("Ctrl+End", true);
    ipcMock.defaultsState.mockResolvedValueOnce(defaults("Home"));
    await render(<Rail />);
    expect(text()).not.toContain("recenters the webcam or a VR headset too");
    ipcMock.defaultsState.mockResolvedValueOnce(defaults("End"));
    await render(
      <>
        <Rail />
        <Settings catalog={null} games={[]} />
      </>,
    );
    expect(text()).toContain("End also turns head tracking on and off");
  });

  it("reads Defaults.ini again when the window comes back to the front", async () => {
    await withKey("Ctrl+End", true);
    ipcMock.defaultsState.mockResolvedValue(defaults("Home"));
    await render(<Rail />);
    expect(text()).not.toContain("recenters the webcam or a VR headset too");
    ipcMock.defaultsState.mockResolvedValue(defaults("End"));
    await act(async () => window.dispatchEvent(new Event("focus")));
    expect(text()).toContain("End also turns head tracking on and off");
  });

  it("drops a read that comes back after the Settings page published a newer state", async () => {
    await withKey("Ctrl+End", true);
    let answer: (s: DefaultsState) => void = () => undefined;
    ipcMock.defaultsState.mockReturnValueOnce(new Promise<DefaultsState>((r) => (answer = r)));
    await render(<Rail />);
    act(() => publishDefaults(defaults("End")));
    expect(text()).toContain("End also turns head tracking on and off");
    await act(async () => answer(defaults("Home")));
    expect(text()).toContain("End also turns head tracking on and off");
  });

  it("shows the keys as text, and why none can be recorded, while Defaults.ini can't be opened", async () => {
    await withKey("Home");
    ipcMock.defaultsState.mockResolvedValue({ kind: "unopenable", path: "Defaults.ini", reason: "it is locked" });
    await render(<Rail />);
    expect(container.querySelector('[aria-label="Add a key to Recenter"]')).toBeNull();
    expect(text()).toContain("HeadStart can't record a key while it can't open Defaults.ini.it is locked");
  });

  it("is no longer on the Settings page", async () => {
    await withKey("Home");
    ipcMock.defaultsState.mockResolvedValue(defaults("End"));
    await render(<Settings catalog={null} games={[]} />);
    expect(container.querySelector('[aria-label="Recenter keys"]')).toBeNull();
  });
});

describe("the recenter key on a game's page", () => {
  const row = (id: string, held: GameOptionRow["held"], value: GameOptionRow["value"], own = false): GameOptionRow => ({
    id,
    section: "Hotkeys",
    key: id,
    codec: { kind: "hotkeys" },
    help: "",
    ...testWords(id),
    held,
    value,
    own,
    fallback: { from: "defaults", text: "End", value: { kind: "hotkeys", value: [{ modifiers: [], key: "End" }] } },
    note: null,
  });
  const options = (rows: GameOptionRow[]): Options => ({ path: "game.ini", identity: "a", notEdited: null, profile: null, ads: true, firstPerson: false, frameRateUnlock: false, fxaa: false, mirrors: false, widescreen: false, cutscenes: false, gameFovOwnOnly: null, rows, keys: [] });

  it("warns about a key the game's own file sets, not one it takes from Defaults.ini", async () => {
    await withKey("End");
    await render(<GameOptions game={{ pid: 1 }} options={options([row("ToggleKey", { state: "missing" }, null)])} onOptions={() => undefined} />);
    expect(text()).not.toContain("recenters the webcam or a VR headset too");
    await render(
      <GameOptions
        game={{ pid: 1 }}
        options={options([row("ToggleKey", { state: "set", text: "Shift+End" }, { kind: "hotkeys", value: [{ modifiers: ["Shift"], key: "End" }] })])}
        onOptions={() => undefined}
      />,
    );
    expect(text()).toContain("In this game, Shift+End also turns head tracking on and off");
  });

  it("warns when a key the game's own file sets is the VR key, where there is VR", async () => {
    const both = "Home is both the VR key and another of HeadStart's keys in games, so pressing it there does both.";
    const home = options([row("ToggleKey", { state: "set", text: "Home" }, { kind: "hotkeys", value: [{ modifiers: [], key: "Home" }] })]);
    await withKey("Delete");
    await render(<GameOptions game={{ pid: 1 }} options={home} onOptions={() => undefined} />);
    expect(text()).not.toContain(both);
    const agent = vi.spyOn(navigator, "userAgent", "get").mockReturnValue("Mozilla/5.0 (Windows NT 10.0; Win64; x64)");
    await render(<GameOptions game={{ pid: 1 }} options={home} onOptions={() => undefined} />);
    expect(text()).toContain(both);
    await render(<GameOptions game={{ pid: 1 }} options={options([row("ToggleKey", { state: "missing" }, null)])} onOptions={() => undefined} />);
    expect(text()).not.toContain(both);
    agent.mockRestore();
  });

  it("ignores the first person key in a game without first person, where the backend does not bind it", async () => {
    await withKey("Delete");
    const swoop = row("FirstPersonKey", { state: "missing" }, null, true);
    swoop.fallback = { from: "profile", text: "Delete", value: { kind: "hotkeys", value: [{ modifiers: [], key: "Delete" }] } };
    await render(<GameOptions game={{ pid: 1 }} options={options([swoop])} onOptions={() => undefined} />);
    expect(text()).not.toContain("recenters the webcam or a VR headset too");
    await render(<GameOptions game={{ pid: 1 }} options={{ ...options([swoop]), firstPerson: true }} onOptions={() => undefined} />);
    expect(text()).toContain("In this game, Delete also switches to first person and back");
  });
});

describe("the webcam's centre", () => {
  const tracker: TrackerView = { port: 4242, error: null, stopped: false, for_page: false, idle: false, state: null, players: [], smoothing_error: null };
  const session = (s: Partial<WebcamSession>): WebcamSession => ({
    running: true,
    camera: "Cam",
    format: null,
    exposure: null,
    focus: null,
    tracker: null,
    sender: null,
    centred: false,
    last_recenter: null,
    recenter_missed: null,
    no_picture_s: null,
    fov_deg: 72,
    fov_measured: false,
    camera_tilt: null,
    error: null,
    ...s,
  });

  it("is asked for in the strip while the webcam has none", async () => {
    await withKey("Home");
    await render(<TrackerStatus tracker={tracker} session={session({})} />);
    expect(text()).toBe("Look at the screen with your head level and hold still");
    await render(<TrackerStatus tracker={tracker} session={session({ centred: true, recenter_missed: 500 })} />);
    expect(text()).toBe("Recenter missed: the webcam can't see your face");
    await render(<TrackerStatus tracker={tracker} session={session({ centred: true })} />);
    expect(text().trim()).toBe("Waiting for the webcam tracker.");
    await render(<TrackerStatus tracker={tracker} session={null} />);
    expect(text()).not.toContain("Look at the screen");
  });

  it("has no Recenter button on the webcam card", async () => {
    await withKey("");
    const webcam: WebcamView = { settings: view("").webcam, session: session({}), auto: null, feeds_headstart: true, camera: "cam1", share: { state: "off" } };
    await render(
      <TrackerSources
        tracker={tracker}
        portSet={false}
        smoothing={view("").tracker_smoothing}
        trackerResponse={false}
        onPort={async () => undefined}
        onResetPort={async () => undefined}
        onTracking={async () => undefined}
        webcam={webcam}
        onWebcam={() => undefined}
      />,
    );
    expect([...container.querySelectorAll("button")].map((b) => b.textContent)).not.toContain("Recenter");
    expect(text()).toContain("Look at the screen with your head level and hold still");
  });
});
