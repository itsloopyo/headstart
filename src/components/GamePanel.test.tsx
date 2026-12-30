// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// @vitest-environment jsdom
import { act } from "react";
import { createRoot, type Root } from "react-dom/client";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { stereoOff, vrOff } from "@/lib/testStereo";
import type { GameRow } from "@/lib/ipc";

const ipcMock = vi.hoisted(() => ({
  enableGame: vi.fn(),
  gameStatus: vi.fn(),
  pluginState: vi.fn(),
  gameOptions: vi.fn(),
  oldmodCheck: vi.fn(),
  openPath: vi.fn(),
  reportFiles: vi.fn(),
  shownText: vi.fn(),
  settingsState: vi.fn(),
}));
vi.mock("@/lib/ipc", () => ({ ipc: ipcMock }));
vi.mock("./GameOptions", () => ({ GameOptions: () => null }));
vi.mock("./MouseLook", () => ({ MouseLook: () => null }));

import { loadSettings, resetSettingsStore } from "@/lib/settings";
import { GamePanel } from "./GamePanel";

(globalThis as { IS_REACT_ACT_ENVIRONMENT?: boolean }).IS_REACT_ACT_ENVIRONMENT = true;

let container: HTMLDivElement;
let root: Root;

beforeEach(() => {
  container = document.createElement("div");
  document.body.appendChild(container);
  root = createRoot(container);
  for (const f of Object.values(ipcMock)) f.mockReset();
  resetSettingsStore();
  ipcMock.gameStatus.mockResolvedValue({ loaded: false, status: null, log: "l" });
  ipcMock.gameOptions.mockRejectedValue("not read in this test");
  ipcMock.oldmodCheck.mockResolvedValue(null);
});

afterEach(() => {
  vi.restoreAllMocks();
  act(() => root.unmount());
  container.remove();
});

const game = (manual: string | null, extra: Partial<GameRow> = {}): GameRow => ({
  pid: 4321,
  name: "FEAR",
  title: "F.E.A.R. v1.08",
  exe_path: "C:\\G\\FEAR.exe",
  engine: null,
  info: { engine: "lithtech", label: "LithTech", supported: true, backend: "lithtech", stereo: false, profile: { state: "named", game: "F.E.A.R.", manual_anticheat: manual } },
  probe_error: null,
  backend_loaded: false,
  auto_note: null,
  installed_mod: null,
  parked: null,
  java_main: null,
  product_name: null,
  files: [],
  steam: null,
  package: null,
  ...extra,
});

const render = (g: GameRow, onWarn = vi.fn(), onFlatpak = vi.fn()) =>
  act(async () => root.render(<GamePanel game={g} shown trackerLive port={4242} onOldMod={vi.fn()} onWarn={onWarn} onFlatpak={onFlatpak} />));
const turnOn = () => [...container.querySelectorAll("button")].find((b) => b.textContent === "Turn on head tracking")!;

describe("a game's page", () => {
  it("says anti-cheat keeps HeadStart out of a game it cannot read, and stops asking", async () => {
    vi.useFakeTimers();
    try {
      const why = { key: "guard.ships", args: { anticheat: "Easy Anti-Cheat" } };
      ipcMock.gameStatus.mockResolvedValue({ loaded: false, status: null, log: "l", closed: why });
      await render(game(null, { probe_error: "CreateToolhelp32Snapshot(4321) failed: Access is denied. (os error 5)" }));
      expect(container.querySelector('[role="note"]')!.textContent).toContain("The game ships Easy Anti-Cheat");
      expect(container.querySelector('[role="alert"]')).toBeNull();
      expect(container.textContent).not.toContain("CreateToolhelp32Snapshot");
      expect(turnOn()).toBeUndefined();
      await act(async () => void (await vi.advanceTimersByTimeAsync(60_000)));
      expect(ipcMock.gameStatus).toHaveBeenCalledTimes(3);
    } finally {
      vi.useRealTimers();
    }
  });

  it("goes on asking after a game reads as closed to HeadStart for a moment", async () => {
    vi.useFakeTimers();
    try {
      const why = { key: "guard.ships", args: { anticheat: "Easy Anti-Cheat" } };
      ipcMock.gameStatus.mockResolvedValue({ loaded: false, status: null, log: "l", closed: null });
      ipcMock.gameStatus.mockResolvedValueOnce({ loaded: false, status: null, log: "l", closed: why });
      await render(game(null));
      expect(container.textContent).toContain("The game ships Easy Anti-Cheat");
      await act(async () => void (await vi.advanceTimersByTimeAsync(1000)));
      expect(container.textContent).not.toContain("The game ships Easy Anti-Cheat");
    } finally {
      vi.useRealTimers();
    }
  });

  it("warns what an aim part that failed does to the game, and not about one the game lacks", async () => {
    const features = [
      { name: "crosshair", off: "the HUD was not found", why: null, renderer: null, failed: true },
      { name: "aim", off: "the fire routine was not found", why: null, renderer: null, failed: true },
      { name: "pick", off: "the game has none", why: null, renderer: null, failed: false },
    ];
    const status = { phase: { state: "running" }, view: { state: "applied" }, last_line: null, features };
    ipcMock.gameStatus.mockResolvedValue({ loaded: true, status, log: "l", closed: null });
    await render(game(null, { backend_loaded: true }));
    const alert = container.querySelector('[role="alert"]')!;
    expect([...alert.querySelectorAll("p")].map((p) => p.textContent)).toEqual([
      "Part of head tracking is not working in this game",
      "Shots may go where you look, not where the game aims.",
      "The crosshair may not show where your shots land.",
      "A game update may have caused this. Copy the details for a problem report below and post them on Discord.",
    ]);
  });

  it("asks for the warning before turning on a game with PunkBuster, and never turns it on itself", async () => {
    const onWarn = vi.fn();
    await render(game("PunkBuster", { auto_note: { key: "auto.manual", args: { anticheat: "PunkBuster" } } }), onWarn);
    const note = container.querySelector('[role="note"]')!;
    expect(note.textContent).toContain("PunkBuster: turn on by hand");
    expect(note.textContent).toContain("so Auto head tracking leaves it alone. You can turn it on here, from the tray's Attach menu or with Play");
    // Auto head tracking's note says the same, so it is not shown twice.
    expect(container.textContent!.split("turn on by hand")).toHaveLength(2);
    await act(async () => turnOn().click());
    expect(onWarn).toHaveBeenCalledWith({ pid: 4321, name: "F.E.A.R.", anticheat: "PunkBuster" });
    expect(ipcMock.enableGame).not.toHaveBeenCalled();
  });

  it.each([
    ["3D", (enabled: boolean) => ({ stereo: { ...stereoOff(), enabled }, vr: vrOff() })],
    ["VR", (enabled: boolean) => ({ stereo: stereoOff(), vr: { ...vrOff(), enabled } })],
  ])("says %s does not work in the game while it is on, where it does not", async (name, view) => {
    vi.spyOn(navigator, "userAgent", "get").mockReturnValue("Mozilla/5.0 (Windows NT 10.0; Win64; x64)");
    const line = `${name} does not work in this game yet.`;
    const info = game(null).info!;
    const turn = async (enabled: boolean) => {
      ipcMock.settingsState.mockResolvedValue({ state: "ready", view: view(enabled) });
      await act(() => loadSettings());
    };
    await turn(false);
    await render(game(null));
    expect(container.textContent).not.toContain("does not work in this game yet");
    await turn(true);
    expect(container.textContent!.split("does not work in this game yet")).toHaveLength(2);
    expect(container.textContent).toContain(line);
    await render(game(null, { info: { ...info, stereo: true } }));
    expect(container.textContent).not.toContain(line);
    await render(game(null, { info: { ...info, supported: false, backend: "none", profile: null } }));
    expect(container.textContent).not.toContain(line);
    await render(game(null, { parked: "a pre-release game" }));
    expect(container.textContent).not.toContain(line);
  });

  it("goes by what a game's package says of VR, once it is in the game", async () => {
    vi.spyOn(navigator, "userAgent", "get").mockReturnValue("Mozilla/5.0 (Windows NT 10.0; Win64; x64)");
    const [vr3d, vr] = ["3D does not work in this game yet.", "VR does not work in this game yet."];
    const info = { ...game(null).info!, packaged: true };
    const says = (features: object[], state = "running") => {
      const status = { phase: { state }, view: null, last_line: null, features };
      ipcMock.gameStatus.mockResolvedValue({ loaded: true, status, log: "l", closed: null });
    };
    const on = { stereo: { ...stereoOff(), enabled: true }, vr: { ...vrOff(), enabled: true } };
    ipcMock.settingsState.mockResolvedValue({ state: "ready", view: on });
    await act(() => loadSettings());

    await render(game(null, { info }));
    expect(container.textContent).toContain(vr3d);
    expect(container.textContent).not.toContain(vr);

    says([{ name: "vr", off: null, renderer: null, failed: false }]);
    await render(game(null, { pid: 4322, info, backend_loaded: true }));
    expect(container.textContent).not.toContain(vr);
    expect(container.textContent).toContain("The game can be played in a VR headset");

    says([{ name: "vr", off: "the game runs on its software renderer", renderer: null, failed: false }]);
    await render(game(null, { pid: 4323, info, backend_loaded: true }));
    expect(container.textContent).toContain(vr);
    expect(container.textContent).toContain("the game runs on its software renderer");

    says([], "discovering");
    await render(game(null, { pid: 4325, info, backend_loaded: true }));
    expect(container.textContent).not.toContain(vr);

    // A version of the package from before it had VR.
    says([]);
    await render(game(null, { pid: 4324, info, backend_loaded: true }));
    expect(container.textContent).toContain(vr);
  });

  it("says how to start a game again that draws with what 3D and VR do not work with", async () => {
    vi.spyOn(navigator, "userAgent", "get").mockReturnValue("Mozilla/5.0 (Windows NT 10.0; Win64; x64)");
    const info = { ...game(null).info!, stereo: true };
    const off = "the game draws with Vulkan, and 3D needs Direct3D 9, 11 or 12";
    const status = { phase: { state: "running" }, view: { state: "applied" }, last_line: null, features: [{ name: "stereo", off, why: null, renderer: "Vulkan", failed: false }] };
    ipcMock.gameStatus.mockResolvedValue({ loaded: true, status, log: "l", play_picks_renderer: true, closed: null });
    const turn = async (enabled: boolean) => {
      ipcMock.settingsState.mockResolvedValue({ state: "ready", view: { stereo: { ...stereoOff(), enabled }, vr: { ...vrOff(), enabled } } });
      await act(() => loadSettings());
    };
    await turn(false);
    await render(game(null, { info, backend_loaded: true }));
    expect(container.textContent).not.toContain("running on Vulkan");
    await turn(true);
    expect(container.textContent!.split("This game is running on Vulkan")).toHaveLength(2);
    expect(container.textContent).toContain("start it again with Play");
    expect(container.textContent).not.toContain("does not work in this game yet");

    // One that Play has no other way to start.
    ipcMock.gameStatus.mockResolvedValue({ loaded: true, status, log: "l", play_picks_renderer: false, closed: null });
    await render(game(null, { info, backend_loaded: true, pid: 4322 }));
    expect(container.textContent).toContain("This game is running on Vulkan, and 3D and VR do not work with that.");
    expect(container.textContent).not.toContain("start it again with Play");
  });

  it("goes by what the backend found of 3D once it is in the game", async () => {
    const line = "3D does not work in this game yet.";
    const info = { ...game(null).info!, stereo: true };
    const found = (off: string | null) => {
      const status = { phase: { state: "running" }, view: { state: "applied" }, last_line: null, features: [{ name: "stereo", off, why: null, renderer: null, failed: false }] };
      ipcMock.gameStatus.mockResolvedValue({ loaded: true, status, log: "l", closed: null });
    };
    ipcMock.settingsState.mockResolvedValue({ state: "ready", view: { stereo: { ...stereoOff(), enabled: true }, vr: vrOff() } });
    await act(() => loadSettings());
    found("the game draws with Direct3D12, and 3D needs Direct3D 11");
    await render(game(null, { info, backend_loaded: true }));
    expect(container.textContent).toContain(line);
    expect(container.textContent).toContain("The game can be drawn in 3D: off");
    found(null);
    await render(game(null, { pid: 4322, info, backend_loaded: true }));
    expect(container.textContent).not.toContain(line);
    expect(container.textContent).toContain("The game can be drawn in 3D");
  });

  it("says why 3D and VR are off on another's server, and not that they do not work", async () => {
    vi.spyOn(navigator, "userAgent", "get").mockReturnValue("Mozilla/5.0 (Windows NT 10.0; Win64; x64)");
    const info = { ...game(null).info!, stereo: true };
    const features = [{ name: "stereo", off: "the game is on a server that is not its own", why: "others_server", renderer: null, failed: false }];
    const status = { phase: { state: "running" }, view: { state: "applied" }, last_line: null, features };
    ipcMock.gameStatus.mockResolvedValue({ loaded: true, status, log: "l", closed: null });
    const turn = async (deep: boolean, vr: boolean) => {
      ipcMock.settingsState.mockResolvedValue({ state: "ready", view: { stereo: { ...stereoOff(), enabled: deep }, vr: { ...vrOff(), enabled: vr } } });
      await act(() => loadSettings());
    };
    await turn(false, false);
    await render(game(null, { info, backend_loaded: true }));
    expect(container.textContent).not.toContain("someone else's server");
    for (const [deep, vr] of [[true, false], [false, true], [true, true]] as const) {
      await turn(deep, vr);
      expect(container.textContent!.split("3D and VR are off: you are on someone else's server.")).toHaveLength(2);
      expect(container.textContent).not.toContain("does not work in this game yet");
    }
  });

  it("says that the game's HDR has to be off for 3D and VR, and not that they do not work", async () => {
    vi.spyOn(navigator, "userAgent", "get").mockReturnValue("Mozilla/5.0 (Windows NT 10.0; Win64; x64)");
    const info = { ...game(null).info!, stereo: true };
    const features = [
      { name: "stereo", off: "the game's picture is in HDR (format 24)", why: "hdr", renderer: null, failed: false },
      { name: "vr", off: "the game's picture is in HDR (format 24)", why: "hdr", renderer: null, failed: false },
    ];
    const status = { phase: { state: "running" }, view: { state: "applied" }, last_line: null, features };
    ipcMock.gameStatus.mockResolvedValue({ loaded: true, status, log: "l", closed: null });
    for (const [deep, vr] of [[true, false], [false, true], [true, true]] as const) {
      ipcMock.settingsState.mockResolvedValue({ state: "ready", view: { stereo: { ...stereoOff(), enabled: deep }, vr: { ...vrOff(), enabled: vr } } });
      await act(() => loadSettings());
      await render(game(null, { info, backend_loaded: true }));
      expect(container.textContent!.split("Turn HDR off in the game's own options, then restart the game.")).toHaveLength(2);
      expect(container.textContent).not.toContain("does not work in this game yet");
    }
  });

  it("turns any other game on at once", async () => {
    ipcMock.enableGame.mockResolvedValue({ pid: 4321, relay_port: 5000, log: "l" });
    const onWarn = vi.fn();
    await render(game(null), onWarn);
    expect(container.textContent).not.toContain("turn on by hand");
    await act(async () => turnOn().click());
    expect(ipcMock.enableGame).toHaveBeenCalledWith(4321, false);
    expect(onWarn).not.toHaveBeenCalled();
  });

  it("leaves a Flatpak app that hides HeadStart's folders to the window to ask about", async () => {
    const closed = { key: "enable.flatpak_closed", args: { app: "Steam" } };
    ipcMock.enableGame.mockRejectedValue(closed);
    const onFlatpak = vi.fn();
    await render(game(null, { auto_note: closed as GameRow["auto_note"] }), vi.fn(), onFlatpak);
    await act(async () => turnOn().click());
    expect(onFlatpak).toHaveBeenCalledWith({ pid: 4321, closed });
    expect(container.textContent).not.toContain("Flatpak");
    expect(container.querySelector('[role="alert"]')).toBeNull();
  });

  it("says a pre-release game is parked, with what is still wrong, and offers no way to turn it on", async () => {
    const why = "Pre-release, parked until its profile is fixed: the gun swings";
    const profile = { state: "named" as const, game: "F.E.A.R.", prerelease: "the gun swings" };
    const info = { engine: "lithtech", label: "LithTech", supported: true, backend: "lithtech", stereo: false, profile };
    await render(game(null, { info, parked: why, auto_note: why }));
    const note = container.querySelector('[role="note"]')!;
    expect(note.textContent).toContain("Pre-release, parked");
    expect(note.textContent).toContain("the gun swings");
    expect(turnOn()).toBeUndefined();
    // A development build shows the same game as pre-release and turns it on.
    await render(game(null, { info }));
    expect(container.querySelector('[role="note"]')!.textContent).not.toContain("parked");
    expect(container.querySelector('[role="note"]')!.textContent).toContain("the gun swings");
    expect(turnOn()).toBeDefined();
  });

  it("never offers to turn on a game that loads the plugin itself, and offers to set it up there", async () => {
    ipcMock.pluginState.mockResolvedValue({ set_up: false, in_game: false, profiles: 1, skipped: [] });
    const info = { engine: "unknown", label: "Euro Truck Simulator 2", supported: true, backend: "Prism3D backend", stereo: false, profile: { state: "named" as const, game: "Euro Truck Simulator 2" }, plugin: "prism3d/Euro Truck Simulator 2" };
    await render(game(null, { info, auto_note: { key: "plugin.needed", args: { game: "Euro Truck Simulator 2" } } }));
    expect(turnOn()).toBeUndefined();
    expect(ipcMock.pluginState).toHaveBeenCalledWith("prism3d/Euro Truck Simulator 2");
    const setUp = () => [...container.querySelectorAll("button")].find((b) => b.textContent === "Set up");
    expect(setUp()).toBeDefined();
    expect(container.textContent).not.toContain("needs HeadStart's plugin");
    await render(game(null, { info, auto_note: { key: "plugin.not_played", args: { game: "Euro Truck Simulator 2" } } }));
    expect(container.textContent).toContain("Close it, then start it with Play");
  });

  it("says why a truck sim reads no head pose, until it reads one", async () => {
    const auto_note = { key: "plugin.no_controls" as const, args: { game: "American Truck Simulator" } };
    await render(game(null, { auto_note }));
    expect(container.querySelector('[role="note"]')!.textContent).toContain("press Play in HeadStart again");
    await act(async () => root.unmount());
    root = createRoot(container);
    const status = { phase: { state: "running" }, view: { state: "applied" }, last_line: null, features: [] };
    ipcMock.gameStatus.mockResolvedValue({ loaded: true, status, log: "l", closed: null });
    await render(game(null, { auto_note, backend_loaded: true }));
    expect(container.textContent).not.toContain("press Play in HeadStart again");
  });

  it("does not say the engine is unknown in a game its backend knows by its exe", async () => {
    const info = { engine: "unknown", label: "Assassin's Creed Unity", supported: true, backend: "AnvilNext engine backend", stereo: false, profile: { state: "named" as const, game: "Assassin's Creed Unity" } };
    await render(game(null, { name: "ACU", info }));
    expect(container.querySelector("header p")!.textContent).toBe("ACU.exe");
    await render(game(null, { name: "ACU", info: { ...info, supported: false, backend: "none", profile: null } }));
    expect(container.querySelector("header p")!.textContent).toBe("ACU.exe, engine unknown");
  });

  it("offers a game no profile names only a profile request, and a try in a development build", async () => {
    const why = "No profile names this game yet, so HeadStart does not turn head tracking on in it";
    const info = { engine: "lithtech", label: "LithTech", supported: true, backend: "lithtech", stereo: false, profile: { state: "untested" as const } };
    const button = (text: string) => [...container.querySelectorAll("button")].find((b) => b.textContent === text);
    const tryIt = "Try it. If it doesn't work, I'll ask for a profile";
    await render(game(null, { info, parked: why, auto_note: why }));
    expect(container.querySelector('[role="note"]')!.textContent).toContain("HeadStart only turns head tracking on in games it has a profile for");
    expect(button("Copy the details for a profile request")).toBeDefined();
    expect(button(tryIt)).toBeUndefined();
    expect(turnOn()).toBeUndefined();
    await act(async () =>
      root.render(<GamePanel game={game(null, { info, parked: why })} shown trackerLive={false} port={4242} onOldMod={vi.fn()} onWarn={vi.fn()} onFlatpak={vi.fn()} />),
    );
    expect(container.textContent).not.toContain("You can turn it on now");
    await render(game(null, { info }));
    expect(button(tryIt)).toBeDefined();
  });

  it("reminds the player what it means once a game with PunkBuster is on", async () => {
    ipcMock.gameStatus.mockResolvedValue({ loaded: true, status: null, log: "l" });
    await render(game("PunkBuster", { backend_loaded: true }));
    expect(container.querySelector('[role="note"]')?.textContent).toContain(
      "HeadStart stays loaded in the game until the game closes, even with tracking off. Do not join an online server until you close the game.",
    );
    expect(turnOn()).toBeUndefined();
  });

  it("copies a problem report for a game with a profile once it is on, and offers none for a game without one", async () => {
    const writeText = vi.fn().mockResolvedValue(undefined);
    Object.defineProperty(navigator, "clipboard", { value: { writeText }, configurable: true });
    try {
      ipcMock.gameStatus.mockResolvedValue({ loaded: true, status: null, log: "l" });
      ipcMock.reportFiles.mockResolvedValue({
        version: "0.1.0",
        exe: "C:\\G\\FEAR.exe",
        dll: "C:\\H\\LithTech.dll",
        dll_written_ms: 0,
        profile: "C:\\H\\profiles\\FEAR.toml",
        options_path: "C:\\R\\FEAR.ini",
        options: null,
        log: "l",
        log_tail: ["backend: running, tracking on"],
      });
      const report = () => [...container.querySelectorAll("button")].find((b) => b.textContent === "Copy the details for a problem report");
      await render(game(null, { backend_loaded: true }));
      await act(async () => report()!.click());
      expect(ipcMock.reportFiles).toHaveBeenCalledWith(4321);
      expect(writeText.mock.calls[0][0]).toContain("Problem report: F.E.A.R. v1.08");
      expect(writeText.mock.calls[0][0]).toContain("Profile: C:\\H\\profiles\\FEAR.toml");
      expect(container.textContent).toContain("Copied");

      const untested = game(null, { backend_loaded: true });
      untested.info = { ...untested.info!, profile: { state: "untested" } };
      await render(untested);
      expect(report()).toBeUndefined();
    } finally {
      Reflect.deleteProperty(navigator, "clipboard");
    }
  });

  it("copies a profile request for a game without a profile, as HeadStart shows its text", async () => {
    const writeText = vi.fn().mockResolvedValue(undefined);
    Object.defineProperty(navigator, "clipboard", { value: { writeText }, configurable: true });
    try {
      ipcMock.shownText.mockImplementation((text: string) => Promise.resolve(text.replaceAll("C:\\G", "%HOME%")));
      const request = () => [...container.querySelectorAll("button")].find((b) => b.textContent === "Copy the details for a profile request")!;
      const untested = (extra: Partial<GameRow>) => {
        const g = game(null, extra);
        g.info = { ...g.info!, profile: { state: "untested" } };
        return g;
      };
      await render(untested({}));
      await act(async () => request().click());
      expect(ipcMock.shownText.mock.calls[0][0]).toContain("Executable: C:\\G\\FEAR.exe\n");
      expect(writeText.mock.calls[0][0]).toContain("Executable: %HOME%\\FEAR.exe\n");
      expect(writeText.mock.calls[0][0]).not.toContain("Backend log");

      ipcMock.gameStatus.mockResolvedValue({ loaded: true, status: null, log: "C:\\R\\FEAR.log" });
      await render(untested({ pid: 4322, backend_loaded: true }));
      await act(async () => request().click());
      expect(writeText.mock.calls[1][0]).toContain("Executable: %HOME%\\FEAR.exe\n");
      expect(writeText.mock.calls[1][0]).toContain("Backend log: C:\\R\\FEAR.log\n");
      expect(ipcMock.shownText).toHaveBeenCalledTimes(2);
    } finally {
      Reflect.deleteProperty(navigator, "clipboard");
    }
  });

  it("says why when the backend's log cannot be shown", async () => {
    ipcMock.gameStatus.mockResolvedValue({ loaded: true, status: null, log: "C:\\R\\FEAR.log" });
    ipcMock.openPath.mockRejectedValue("C:\\R\\FEAR.log is not there");
    await render(game(null, { backend_loaded: true }));
    expect(container.querySelector('[role="alert"]')).toBeNull();
    await act(async () => [...container.querySelectorAll("button")].find((b) => b.textContent === "Show the backend's log")!.click());
    expect(ipcMock.openPath).toHaveBeenCalledWith("C:\\R\\FEAR.log");
    expect(container.querySelector('[role="alert"]')!.textContent).toBe("HeadStart could not show the backend's log.C:\\R\\FEAR.log is not there");
  });

  it("stops saying the progress could not be read once it reads again", async () => {
    vi.useFakeTimers();
    try {
      ipcMock.gameStatus.mockRejectedValueOnce("the module list did not read");
      await render(game(null));
      expect(container.querySelector('[role="alert"]')!.textContent).toBe("HeadStart could not read what head tracking is doing in this game.the module list did not read");
      await act(async () => vi.advanceTimersByTimeAsync(1000));
      expect(container.querySelector('[role="alert"]')).toBeNull();
    } finally {
      vi.useRealTimers();
    }
  });

  it("says nothing is wrong when the game closes, and stops asking after it", async () => {
    vi.useFakeTimers();
    try {
      ipcMock.gameStatus.mockResolvedValue({ loaded: true, status: null, log: "l" });
      await render(game(null));
      ipcMock.gameStatus.mockResolvedValue(null);
      ipcMock.gameOptions.mockResolvedValue(null);
      await act(async () => vi.advanceTimersByTimeAsync(1000));
      await act(async () => window.dispatchEvent(new Event("focus")));
      expect(container.querySelector('[role="alert"]')).toBeNull();
      const asked = ipcMock.gameStatus.mock.calls.length;
      await act(async () => vi.advanceTimersByTimeAsync(5000));
      expect(ipcMock.gameStatus).toHaveBeenCalledTimes(asked);
    } finally {
      vi.useRealTimers();
    }
  });

  it("clears a failed read seen while the game was still closing once it has ended", async () => {
    vi.useFakeTimers();
    try {
      ipcMock.gameStatus.mockRejectedValueOnce("process 4321 is not running");
      await render(game(null));
      expect(container.querySelector('[role="alert"]')).not.toBeNull();
      ipcMock.gameStatus.mockResolvedValue(null);
      await act(async () => vi.advanceTimersByTimeAsync(1000));
      expect(container.querySelector('[role="alert"]')).toBeNull();
    } finally {
      vi.useRealTimers();
    }
  });

  it("asks for the game's progress and its old mod only while the window is on screen, and keeps what it had meanwhile", async () => {
    vi.useFakeTimers();
    try {
      ipcMock.gameStatus.mockResolvedValue({ loaded: true, status: null, log: "l" });
      const g = game("PunkBuster");
      const show = (shown: boolean) =>
        act(async () => root.render(<GamePanel game={g} shown={shown} trackerLive port={4242} onOldMod={vi.fn()} onWarn={vi.fn()} onFlatpak={vi.fn()} />));
      await show(true);
      expect(ipcMock.gameStatus).toHaveBeenCalledTimes(1);
      expect(ipcMock.oldmodCheck).toHaveBeenCalledTimes(1);
      await act(async () => vi.advanceTimersByTimeAsync(5000));
      expect(ipcMock.gameStatus).toHaveBeenCalledTimes(6);
      expect(ipcMock.oldmodCheck).toHaveBeenCalledTimes(2);
      await show(false);
      await act(async () => vi.advanceTimersByTimeAsync(10_000));
      expect(ipcMock.gameStatus).toHaveBeenCalledTimes(6);
      expect(ipcMock.oldmodCheck).toHaveBeenCalledTimes(2);
      expect(container.textContent).toContain("PunkBuster: turned on by hand");
      // Back on screen, both ask at once rather than at their next tick.
      await show(true);
      expect(ipcMock.gameStatus).toHaveBeenCalledTimes(7);
      expect(ipcMock.oldmodCheck).toHaveBeenCalledTimes(3);
    } finally {
      vi.useRealTimers();
    }
  });

  it("stops reading HeadStart's settings once the running game turns out to have a package", async () => {
    ipcMock.gameOptions.mockResolvedValue({ rows: [] });
    await render(game(null));
    expect(ipcMock.gameOptions).toHaveBeenCalledTimes(1);
    await render(game(null, { package: "zomboid" }));
    ipcMock.gameOptions.mockClear();
    await act(async () => window.dispatchEvent(new Event("focus")));
    expect(ipcMock.gameOptions).not.toHaveBeenCalled();
  });
});
