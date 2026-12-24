// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// @vitest-environment jsdom
import { act, type ReactNode } from "react";
import { createRoot, type Root } from "react-dom/client";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import type { GameRow, SettingsFailure, TrayAttach, TrayTracker } from "@/lib/ipc";

const ipcMock = vi.hoisted(() => ({
  listGames: vi.fn(),
  onTrayAttach: vi.fn(),
  onTrayTracker: vi.fn(),
  onShowNewGames: vi.fn(),
  onSettingsChanged: vi.fn(),
  onSettingsRefused: vi.fn(),
  allowFlatpak: vi.fn(),
}));
vi.mock("@/lib/ipc", () => ({ ipc: ipcMock }));
const settings = vi.hoisted(() => ({
  state: {
    state: "ready",
    view: {
      language: "en",
      language_set: false,
      system_language: "en",
      auto_mode: true,
      tracker_port_set: false,
      tracker_smoothing: { players: [], amount: 0.15, set: { players: false, amount: false } },
      tracker_response: false,
      webcam: { ask_camera: false, camera: null },
      stereo: { enabled: false },
      vr: { enabled: false, mode: "inside" },
      path: "C:\\R\\settings.toml",
    },
  },
  changedOutside: null,
}));
const noted = vi.hoisted(() => vi.fn());
vi.mock("@/lib/settings", () => ({ useSettings: () => settings, loadSettings: () => Promise.resolve(), changeSetting: vi.fn(), changedOutside: noted }));
/** What the window's hooks say, for a test to change before it draws the window again. */
const heard = vi.hoisted(() => ({ shown: true, tracker: null as unknown, webcam: null as unknown }));
vi.mock("@/lib/windowShown", () => ({ useWindowShown: () => ({ shown: heard.shown, error: null }) }));
vi.mock("@/lib/useTracker", () => ({
  useTracker: () => ({ tracker: heard.tracker, pose: null, setPort: vi.fn(), resetPort: vi.fn(), setTracking: vi.fn() }),
}));
vi.mock("@/lib/useCatalog", () => ({ useCatalog: () => ({ catalog: null, error: null, packages: null, packagesError: null, during: vi.fn() }) }));
vi.mock("@/lib/useWebcam", () => ({ useWebcam: () => ({ webcam: heard.webcam, setWebcam: vi.fn(), error: null }) }));
vi.mock("@/lib/useOldMods", () => ({ useOldMods: () => ({ shown: null, ask: vi.fn(), close: vi.fn(), error: null }) }));
const rail = vi.hoisted(() => ({
  select: null as ((pid: number) => void) | null,
  open: null as { settings: () => void; catalog: () => void } | null,
  switches: null as { askCamera: string; sendOffNow: boolean } | null,
}));
vi.mock("@/components/GameRail", () => ({
  GameRail: ({ onSelect, onSettings, onCatalog, errors }: { onSelect: (pid: number) => void; onSettings: () => void; onCatalog: () => void; errors: ReactNode }) => {
    rail.select = onSelect;
    rail.open = { settings: onSettings, catalog: onCatalog };
    return errors;
  },
}));
vi.mock("@/components/GamePanel", () => ({ GamePanel: ({ game }: { game: GameRow }) => `The page of game ${game.pid}` }));
const listed = vi.hoisted(() => ({ props: null as { everyGame: boolean; onEveryGame: (every: boolean) => void } | null }));
vi.mock("@/components/Games", () => ({
  Games: (props: { everyGame: boolean; onEveryGame: (every: boolean) => void }) => {
    listed.props = props;
    return "The Games page";
  },
}));
vi.mock("@/components/Settings", () => ({ Settings: () => null }));
vi.mock("@/components/Support", () => ({ Support: () => null }));
vi.mock("@/components/AutoSwitch", () => ({
  AutoSwitches: (props: { askCamera: string; sendOffNow: boolean }) => {
    rail.switches = props;
    return null;
  },
}));
vi.mock("@/components/TitleBar", () => ({ TitleBar: () => null, ResizeEdges: () => null }));
vi.mock("@/components/TrackerChip", () => ({ TrackerChip: () => null }));
vi.mock("@/components/TrackerSources", () => ({ TrackerSources: () => "The Tracker page" }));
vi.mock("@/components/TrackerStrip", () => ({ TrackerStrip: () => null }));
const warning = vi.hoisted(() => ({ props: null as { fed: boolean; quietPort: boolean } | null }));
vi.mock("@/components/TrackerWarning", () => ({
  TrackerWarning: (props: { fed: boolean; quietPort: boolean }) => {
    warning.props = props;
    return "What is in a tracker's way";
  },
}));
vi.mock("@/components/SettingsError", () => ({ SettingsError: () => null, SettingsChangedOutside: () => null }));
vi.mock("@/components/OldModDialog", () => ({ OldModDialog: () => null }));
vi.mock("@/components/AnticheatWarning", () => ({ AnticheatWarning: () => null }));

import { App } from "./App";

(globalThis as { IS_REACT_ACT_ENVIRONMENT?: boolean }).IS_REACT_ACT_ENVIRONMENT = true;

let container: HTMLDivElement;
let root: Root;
let trayAttach!: (pick: TrayAttach) => unknown;
let showNewGames!: () => unknown;
let trayTracker!: (told: TrayTracker) => unknown;
let settingsRefused!: (why: SettingsFailure) => unknown;

beforeEach(() => {
  container = document.createElement("div");
  document.body.appendChild(container);
  root = createRoot(container);
  for (const f of Object.values(ipcMock)) f.mockReset();
  Object.assign(heard, { shown: true, tracker: null, webcam: null });
  settings.state.view.webcam.ask_camera = false;
  settings.state.view.stereo = { enabled: false };
  ipcMock.onTrayAttach.mockImplementation((f: (pick: TrayAttach) => unknown) => {
    trayAttach = f;
    return Promise.resolve(() => undefined);
  });
  ipcMock.onTrayTracker.mockImplementation((f: (told: TrayTracker) => unknown) => {
    trayTracker = f;
    return Promise.resolve(() => undefined);
  });
  ipcMock.onShowNewGames.mockImplementation((f: () => unknown) => {
    showNewGames = f;
    return Promise.resolve(() => undefined);
  });
  ipcMock.onSettingsChanged.mockImplementation(() => Promise.resolve(() => undefined));
  ipcMock.onSettingsRefused.mockImplementation((f: (why: SettingsFailure) => unknown) => {
    settingsRefused = f;
    return Promise.resolve(() => undefined);
  });
});

afterEach(() => {
  act(() => root.unmount());
  container.remove();
});

const fear: GameRow = {
  pid: 4321,
  name: "FEAR",
  title: "F.E.A.R. v1.08",
  exe_path: "C:\\G\\FEAR.exe",
  engine: null,
  info: { engine: "lithtech", label: "LithTech", supported: true, backend: "lithtech", stereo: false, profile: { state: "named", game: "F.E.A.R.", manual_anticheat: null } },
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
};

const show = () => act(async () => root.render(<App />));
const pick = (p: TrayAttach) => act(async () => void (await trayAttach(p)));

describe("a game picked from the tray's Attach menu", () => {
  it("opens the page of a game that started since the games were last listed, and says why it could not be turned on", async () => {
    ipcMock.listGames.mockResolvedValueOnce([]);
    await show();
    expect(container.textContent).toContain("The Games page");
    ipcMock.listGames.mockResolvedValue([fear]);
    await pick({ pid: 4321, name: "F.E.A.R.", warn: null, error: "FEAR.exe refused HeadStart" });
    expect(ipcMock.listGames).toHaveBeenCalledTimes(2);
    expect(container.textContent).toContain("The page of game 4321");
    expect(container.querySelector('[role="alert"]')!.textContent).toBe("HeadStart could not turn head tracking on from the tray.FEAR.exe refused HeadStart");
  });

  it("says why a game that has since closed could not be turned on, over the Games page", async () => {
    ipcMock.listGames.mockResolvedValue([]);
    await show();
    await pick({ pid: 4321, name: "F.E.A.R.", warn: null, error: "FEAR.exe is no longer running" });
    expect(container.textContent).toContain("The Games page");
    expect(container.querySelector('[role="alert"]')!.textContent).toBe("HeadStart could not turn head tracking on in F.E.A.R. from the tray.FEAR.exe is no longer running");
  });

  it("names a game that has since closed on the page of the game shown in its place", async () => {
    ipcMock.listGames.mockResolvedValue([fear]);
    await show();
    await pick({ pid: 999, name: "Prey", warn: null, error: "Prey.exe is no longer running" });
    expect(container.textContent).toContain("The page of game 4321");
    expect(container.querySelector('[role="alert"]')!.textContent).toBe("HeadStart could not turn head tracking on in Prey from the tray.Prey.exe is no longer running");
  });

  it("says the game when the pick failed before HeadStart could name it", async () => {
    ipcMock.listGames.mockResolvedValue([]);
    await show();
    await pick({ pid: 999, name: "", warn: null, error: "process 999 is not running" });
    expect(container.querySelector('[role="alert"]')!.textContent).toBe("HeadStart could not turn head tracking on in the game from the tray.process 999 is not running");
  });

  it("stops saying why once the player picks a game themselves", async () => {
    ipcMock.listGames.mockResolvedValue([fear]);
    await show();
    await pick({ pid: 999, name: "Prey", warn: null, error: "Prey.exe is no longer running" });
    expect(container.querySelector('[role="alert"]')).not.toBeNull();
    await act(async () => rail.select!(4321));
    expect(container.textContent).toContain("The page of game 4321");
    expect(container.querySelector('[role="alert"]')).toBeNull();
  });
});

describe("a tray item that opens the Tracker page", () => {
  const tell = (t: TrayTracker) => act(async () => void trayTracker(t));

  it("opens the page to choose a camera, with nothing to say", async () => {
    ipcMock.listGames.mockResolvedValue([]);
    await show();
    expect(container.textContent).toContain("The Games page");
    await tell({ error: null });
    expect(container.textContent).toContain("The Tracker page");
    expect(container.querySelector('[role="alert"]')).toBeNull();
  });

  it("says why the item could not do its job until a game's page shows", async () => {
    ipcMock.listGames.mockResolvedValue([fear]);
    await show();
    await tell({ error: "HeadStart could not start the webcam from the tray: the webcam you chose is not plugged in" });
    expect(container.textContent).toContain("The Tracker page");
    expect(container.querySelector('[role="alert"]')!.textContent).toBe(
      "HeadStart could not start the webcam from the tray: the webcam you chose is not plugged in",
    );
    await act(async () => rail.select!(4321));
    expect(container.querySelector('[role="alert"]')).toBeNull();
    await tell({ error: null });
    expect(container.textContent).toContain("The Tracker page");
    expect(container.querySelector('[role="alert"]')).toBeNull();
  });
});

describe("what would keep a tracker from reaching HeadStart", () => {
  it("is said on the page HeadStart opens on, and left to the Tracker page on its own", async () => {
    ipcMock.listGames.mockResolvedValue([fear]);
    heard.tracker = { port: 4242, error: null, stopped: false, idle: true, state: null, players: [] };
    await show();
    expect(container.textContent).toContain("The Games page");
    expect(container.textContent).toContain("What is in a tracker's way");
    await act(async () => rail.select!(4321));
    expect(container.textContent).toContain("What is in a tracker's way");
    await act(async () => void trayTracker({ error: null }));
    expect(container.textContent).not.toContain("What is in a tracker's way");
  });

  const view = { port: 4242, error: null, stopped: false, idle: true, state: null, players: [] };

  it("is not the firewall once a tracker got through, even while it is quiet again", async () => {
    ipcMock.listGames.mockResolvedValue([]);
    heard.tracker = view;
    await show();
    expect(warning.props!.fed).toBe(false);
    heard.tracker = { ...view, idle: false, state: { live: true } };
    await show();
    heard.tracker = view;
    await show();
    expect(warning.props!.fed).toBe(true);
  });

  it("is not a game whose own mod has the port, unless a game of HeadStart's needs it", async () => {
    const taken = (pid: number) => ({ ...view, idle: false, error: { port: 4242, kind: "in_use", who: "program", owner: { pid, exe: "x.exe" }, advice: "close_or_change", detail: "" } });
    const quiet = async (pid: number, games: GameRow[]) => {
      act(() => root.unmount());
      root = createRoot(container);
      ipcMock.listGames.mockResolvedValue(games);
      heard.tracker = taken(pid);
      await show();
      return warning.props!.quietPort;
    };
    expect(await quiet(4321, [fear])).toBe(true);
    expect(await quiet(4321, [{ ...fear, info: null, installed_mod: "HeadTracking.dll" }])).toBe(true);
    expect(await quiet(4321, [fear, { ...fear, pid: 5, backend_loaded: true }])).toBe(false);
    expect(await quiet(812, [fear])).toBe(false);
    expect(await quiet(812, [fear, { ...fear, pid: 812, info: null }])).toBe(false);
  });
});

describe("a click on the tray's notification of new games", () => {
  it("opens the Games page from another page", async () => {
    ipcMock.listGames.mockResolvedValue([]);
    await show();
    await act(async () => void trayTracker({ error: null }));
    expect(container.textContent).toContain("The Tracker page");
    await act(async () => void showNewGames());
    expect(container.textContent).toContain("The Games page");
  });
});

describe("what the window tells the rail's switches", () => {
  const tracker = (over: object = {}) => ({ port: 4242, stopped: false, error: null, state: null, ...over });
  const webcam = (running: boolean | null) => ({ session: running === null ? null : { running }, feeds_headstart: running === true });
  const drawn = async (over: Partial<typeof heard>) => {
    Object.assign(heard, over);
    await show();
    return rail.switches!;
  };

  beforeEach(() => {
    ipcMock.listGames.mockResolvedValue([]);
    settings.state.view.webcam.ask_camera = true;
  });

  it("has the webcam asked about now only in a shown window, off the Tracker page, with the webcam known and no tracker sending", async () => {
    expect((await drawn({})).askCamera).toBe("later");
    expect((await drawn({ webcam: webcam(null) })).askCamera).toBe("now");
    expect((await drawn({ shown: false })).askCamera).toBe("later");
    expect((await drawn({ shown: true, tracker: tracker({ state: { live: true } }) })).askCamera).toBe("later");
    expect((await drawn({ tracker: tracker({ state: { live: false } }) })).askCamera).toBe("now");
    await act(async () => void trayTracker({ error: null }));
    expect(rail.switches!.askCamera).toBe("later");
    await act(async () => void showNewGames());
    expect(rail.switches!.askCamera).toBe("now");
  });

  it("has it not asked about once the question is turned off, or a webcam has run", async () => {
    expect((await drawn({ webcam: webcam(null) })).askCamera).toBe("now");
    settings.state.view.webcam.ask_camera = false;
    expect((await drawn({})).askCamera).toBe("no");
    settings.state.view.webcam.ask_camera = true;
    expect((await drawn({})).askCamera).toBe("now");
    expect((await drawn({ webcam: webcam(true) })).askCamera).toBe("no");
    expect((await drawn({ webcam: webcam(false) })).askCamera).toBe("no");
  });

  it("lets the send-off show only in a shown window, with tracking not stopped and the tracker port not failing", async () => {
    expect((await drawn({})).sendOffNow).toBe(false);
    expect((await drawn({ tracker: tracker() })).sendOffNow).toBe(true);
    expect((await drawn({ shown: false })).sendOffNow).toBe(false);
    expect((await drawn({ shown: true, tracker: tracker({ stopped: true }) })).sendOffNow).toBe(false);
    expect((await drawn({ tracker: tracker({ error: { message: "port 4242 is in use" } }) })).sendOffNow).toBe(false);
    expect((await drawn({ tracker: tracker() })).sendOffNow).toBe(true);
  });
});

describe("a game whose Flatpak app hides HeadStart's folders", () => {
  const closed = { key: "enable.flatpak_closed", args: { app: "Steam" } } as unknown as GameRow["auto_note"];
  const button = (label: string) => [...container.querySelectorAll("button")].find((b) => b.textContent === label);
  /** The list as it is after the next look at what runs. */
  const running = async (...games: GameRow[]) => {
    ipcMock.listGames.mockResolvedValue(games);
    await pick({ pid: games[0]?.pid ?? 1, name: "F.E.A.R.", warn: null, error: null } as TrayAttach);
    await act(async () => showNewGames());
  };

  it("is asked about with HeadStart's plugin already in it, for a game that loads that itself", async () => {
    ipcMock.listGames.mockResolvedValue([{ ...fear, backend_loaded: true, auto_note: closed }]);
    await show();
    expect(button("Allow access")).toBeDefined();
  });

  it("is asked about on every page, and after Allow access the app's restart is asked for until a game loads", async () => {
    ipcMock.allowFlatpak.mockResolvedValue(undefined);
    ipcMock.listGames.mockResolvedValue([{ ...fear, auto_note: closed }]);
    await show();
    expect(container.textContent).toContain("The Games page");
    expect(container.textContent).toContain("Flatpak");
    expect(container.textContent).toContain("F.E.A.R.");
    await act(async () => trayTracker({ error: null } as unknown as TrayTracker));
    expect(container.textContent).toContain("The Tracker page");
    await act(async () => button("Allow access")!.click());
    expect(ipcMock.allowFlatpak).toHaveBeenCalledWith(4321);
    expect(container.textContent).toContain("start them again");
    // The game closed, then started again before its app was restarted.
    await running();
    expect(container.textContent).toContain("start them again");
    await running({ ...fear, pid: 5, auto_note: closed });
    expect(container.textContent).toContain("start them again");
    expect(button("Allow access")).toBeUndefined();
    await running({ ...fear, pid: 6, backend_loaded: true });
    expect(container.textContent).not.toContain("start them again");
    await running();
    expect(container.textContent).not.toContain("start them again");
  });

  it("says why access could not be allowed, and goes when dismissed until another game meets it", async () => {
    ipcMock.allowFlatpak.mockRejectedValue("no flatpak here");
    ipcMock.listGames.mockResolvedValue([{ ...fear, auto_note: closed }]);
    await show();
    await act(async () => button("Allow access")!.click());
    expect(container.textContent).toContain("no flatpak here");
    await act(async () => button("Dismiss")!.click());
    expect(container.textContent).not.toContain("Flatpak");
    await running({ ...fear, pid: 5, auto_note: closed });
    expect(container.textContent).toContain("Flatpak");
    expect(container.textContent).not.toContain("no flatpak here");
  });

  it("keeps the restart message away once dismissed, after the game closes too", async () => {
    ipcMock.allowFlatpak.mockResolvedValue(undefined);
    ipcMock.listGames.mockResolvedValue([{ ...fear, auto_note: closed }]);
    await show();
    await act(async () => button("Allow access")!.click());
    await act(async () => button("Dismiss")!.click());
    await running();
    expect(container.textContent).not.toContain("start them again");
  });

  it("is asked about when what turned the game on says more around the reason", async () => {
    ipcMock.listGames.mockResolvedValue([{ ...fear, auto_note: { key: "play.note_failed", args: { why: closed } } as unknown as GameRow["auto_note"] }]);
    await show();
    expect(button("Allow access")).toBeDefined();
  });

  it("asks about the next game when one is dismissed, and again when Turn on fails for a dismissed one", async () => {
    ipcMock.listGames.mockResolvedValue([
      { ...fear, auto_note: closed },
      { ...fear, pid: 5, auto_note: closed },
    ]);
    ipcMock.allowFlatpak.mockRejectedValue("no flatpak here");
    await show();
    await act(async () => button("Dismiss")!.click());
    await act(async () => button("Allow access")!.click());
    expect(ipcMock.allowFlatpak).toHaveBeenCalledWith(5);
    await act(async () => button("Dismiss")!.click());
    expect(button("Allow access")).toBeUndefined();
    const again = { pid: 4321, name: "F.E.A.R.", warn: null, error: closed } as TrayAttach;
    await pick(again);
    expect(button("Allow access")).toBeDefined();
    await act(async () => button("Dismiss")!.click());
    expect(button("Allow access")).toBeUndefined();
    await pick(again);
    expect(button("Allow access")).toBeDefined();
  });

  it("does not carry a failure over to the next game", async () => {
    ipcMock.allowFlatpak.mockRejectedValue("no flatpak here");
    ipcMock.listGames.mockResolvedValue([{ ...fear, auto_note: closed }]);
    await show();
    await act(async () => button("Allow access")!.click());
    expect(container.textContent).toContain("no flatpak here");
    await running({ ...fear, pid: 5, auto_note: closed });
    expect(button("Allow access")).toBeDefined();
    expect(container.textContent).not.toContain("no flatpak here");
  });

  it("does not ask for another restart while a game started since waits to be turned on", async () => {
    ipcMock.allowFlatpak.mockResolvedValue(undefined);
    ipcMock.listGames.mockResolvedValue([{ ...fear, auto_note: closed }]);
    await show();
    await act(async () => button("Allow access")!.click());
    await running({ ...fear, pid: 5 });
    expect(container.textContent).not.toContain("start them again");
    await running({ ...fear, pid: 5, auto_note: closed });
    expect(container.textContent).toContain("start them again");
  });

  it("is asked about when the tray could not turn a game on", async () => {
    ipcMock.listGames.mockResolvedValue([fear]);
    await show();
    expect(container.textContent).not.toContain("Flatpak");
    await pick({ pid: 4321, name: "F.E.A.R.", warn: null, error: closed } as TrayAttach);
    expect(container.textContent!.split("Flatpak")).toHaveLength(2);
    expect(button("Allow access")).toBeDefined();
  });
});

describe("a change the VR key could not make", () => {
  it("is said in the window: a settings file edited by hand as the page's notice, and anything else as why", async () => {
    noted.mockReset();
    ipcMock.listGames.mockResolvedValue([]);
    await act(async () => root.render(<App />));
    await act(async () => settingsRefused({ changed_outside: true, message: "settings.toml was edited" }));
    expect(noted).toHaveBeenCalledExactlyOnceWith("settings.toml was edited");
    expect(container.textContent).not.toContain("could not save");
    await act(async () => settingsRefused({ changed_outside: false, message: "Access is denied." }));
    expect(container.textContent).toContain("HeadStart could not save that setting.");
    expect(container.textContent).toContain("Access is denied.");
    expect(noted).toHaveBeenCalledOnce();
  });
});

describe("the games not known to work in 3D, once asked for", () => {
  const turn3d = (enabled: boolean) => {
    settings.state.view.stereo = { enabled };
    return show();
  };

  it("stay listed when another page has shown, and go again when 3D is turned off and on", async () => {
    ipcMock.listGames.mockResolvedValue([]);
    await turn3d(true);
    expect(listed.props!.everyGame).toBe(false);
    await act(async () => listed.props!.onEveryGame(true));
    expect(listed.props!.everyGame).toBe(true);
    await act(async () => rail.open!.settings());
    expect(container.textContent).not.toContain("The Games page");
    await act(async () => rail.open!.catalog());
    expect(listed.props!.everyGame).toBe(true);
    await turn3d(false);
    await turn3d(true);
    expect(listed.props!.everyGame).toBe(false);
  });
});
