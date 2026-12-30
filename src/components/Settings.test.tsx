// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// @vitest-environment jsdom
import { act } from "react";
import { evenResponse } from "@/lib/testResponse";
import { stereoOff, vrOff } from "@/lib/testStereo";
import { createRoot, type Root } from "react-dom/client";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import type { CatalogBackend, DefaultsRow, DefaultsState } from "@/lib/ipc";

const ipcMock = vi.hoisted(() => ({
  defaultsState: vi.fn(),
  defaultsSetRows: vi.fn(),
  updateState: vi.fn(),
  packagesSize: vi.fn(),
  deletePackages: vi.fn(),
  openPath: vi.fn(),
  settingsState: vi.fn(),
  changeSettings: vi.fn(),
  boxArt: vi.fn(),
  downloadBoxArt: vi.fn(),
}));
vi.mock("@/lib/ipc", () => ({ ipc: ipcMock, boxArtUrl: (id: number | string, version: number) => `http://boxart.localhost/${id}?v=${version}` }));
const loadGenerated = vi.hoisted(() => vi.fn());
vi.mock("@/lib/boxart", async (actual) => ({ ...(await actual<typeof import("@/lib/boxart")>()), loadGenerated }));

import { setLanguage } from "@/lib/i18n";
import { OptionValue } from "./OptionValue";
import { Settings } from "./Settings";
import { loadSettings, resetSettingsStore } from "@/lib/settings";
import type { SettingsView } from "@/lib/ipc";
import { testWords } from "@/lib/testWords";
import { downloadArt, resetArtVersion } from "@/lib/useBoxArt";
import { resetDownloadNow } from "./HeadstartSettings";

(globalThis as { IS_REACT_ACT_ENVIRONMENT?: boolean }).IS_REACT_ACT_ENVIRONMENT = true;

let container: HTMLDivElement;
let root: Root;

beforeEach(() => {
  container = document.createElement("div");
  document.body.appendChild(container);
  root = createRoot(container);
  for (const f of Object.values(ipcMock)) f.mockReset();
  loadGenerated.mockReset();
  resetArtVersion();
  resetDownloadNow();
  resetSettingsStore();
  ipcMock.updateState.mockResolvedValue({ running: "0.1.0", phase: { state: "not_installed" }, content: { state: "settled" }, asks_password: false, problem: null });
  ipcMock.packagesSize.mockResolvedValue(0);
});

afterEach(() => {
  act(() => root.unmount());
  container.remove();
});

const METRES = { kind: "float", min: 0, max: 10 } as const;

const defaultsRow = (id: string, section: string, builtIn: string, codec: DefaultsRow["codec"] = { kind: "bool" }): DefaultsRow => ({
  id,
  section,
  key: id,
  codec,
  builtIn,
  help: "",
  ...testWords(id),
  read: null,
});

const absent = (lean = "0.25"): DefaultsState => ({
  kind: "absent",
  path: "Defaults.ini",
  keys: [{ name: "End", vk: 0x23 }],
  rows: [
    defaultsRow("UdpPort", "Network", "4242", { kind: "int", min: 1, max: 65535 }),
    defaultsRow("RotationEnabled", "General", "true"),
    defaultsRow("PositionEnabled", "Position", "true"),
    defaultsRow("TrueFreeLook", "Position", "false"),
    defaultsRow("FreeLookMarker", "Position", "false"),
    defaultsRow("StockSights", "Position", "false"),
    defaultsRow("PositionLimitX", "Position", lean, METRES),
    defaultsRow("RemoteSmoothing", "Smoothing", "0.15", { kind: "float", min: 0, max: 1 }),
    defaultsRow("Accela", "Smoothing", "0.75", { kind: "float", min: 0, max: 1 }),
    defaultsRow("CollisionReleaseSmoothing", "Position", "0.9", { kind: "float", min: 0, max: 1 }),
    defaultsRow("LightMultiplier", "Light", "1.5", { kind: "float", min: 0, max: 5 }),
  ],
});
const present = (lean?: string): DefaultsState => ({ ...absent(lean), kind: "present", identity: "f00d", notEdited: null } as DefaultsState);

async function show(state: DefaultsState) {
  ipcMock.defaultsState.mockResolvedValue(state);
  ipcMock.defaultsSetRows.mockResolvedValue({ outcome: { kind: "written" }, state });
  await act(async () => root.render(<Settings catalog={null} games={[]} />));
}

function radio(group: string, label: string): HTMLButtonElement {
  const g = container.querySelector(`[role="radiogroup"][aria-label="${group}"]`);
  if (!g) throw new Error(`no radio group "${group}"`);
  const r = [...g.querySelectorAll<HTMLButtonElement>('[role="radio"]')].find((x) => x.textContent === label);
  if (!r) throw new Error(`no "${label}" in "${group}"`);
  return r;
}

const checked = (el: HTMLElement) => el.getAttribute("aria-checked") === "true";

function input(label: string): HTMLInputElement {
  const found = container.querySelector<HTMLInputElement>(`input[aria-label="${label}"]`);
  if (!found) throw new Error(`no input "${label}"`);
  return found;
}

async function type(el: HTMLInputElement, text: string, done: "focusout" | "pointerup" | "keyup" = "focusout") {
  const setter = Object.getOwnPropertyDescriptor(HTMLInputElement.prototype, "value")!.set!;
  await act(async () => {
    setter.call(el, text);
    el.dispatchEvent(new Event("input", { bubbles: true }));
  });
  await act(async () => {
    el.dispatchEvent(done === "focusout" ? new FocusEvent("focusout", { bubbles: true }) : new Event(done, { bubbles: true }));
  });
}

const sent = vi.fn();

describe("Settings", () => {
  it("hides the rows HeadStart writes or its backends do not apply, and creates the file with the aim mode picked", async () => {
    await show(absent());
    for (const hidden of ["UdpPort", "RemoteSmoothing", "Accela"]) expect(container.textContent).not.toContain(hidden);
    expect(checked(radio("Aim mode", "Sights locked"))).toBe(true);
    expect(checked(radio("Tracking mode", "Rotation and position"))).toBe(true);
    await act(async () => radio("Aim mode", "True free look").click());
    expect(ipcMock.defaultsSetRows).toHaveBeenCalledWith(null, [{ kind: "aimMode", mode: "trueFreeLook" }]);
  });

  it("shows the saved notice by the row that changed", async () => {
    await show(absent());
    await act(async () => radio("Aim mode", "True free look").click());
    const rows = [...container.querySelectorAll("fieldset > div > div > div, fieldset details > div > div")];
    const saved = rows.filter((r) => r.textContent!.includes("Saved to Defaults.ini."));
    expect(saved).toHaveLength(1);
    expect(saved[0].querySelector('[role="radiogroup"][aria-label="Aim mode"]')).not.toBeNull();
  });

  it("refuses a number outside the schema's range and sends one inside it", async () => {
    await show(present());
    const box = input("Ease back from a wall");
    await type(box, "1.5");
    expect(container.textContent).toContain("Enter a number from 0 to 1.");
    expect(ipcMock.defaultsSetRows).not.toHaveBeenCalled();
    await type(box, "0.3");
    expect(ipcMock.defaultsSetRows).toHaveBeenCalledWith("f00d", [{ kind: "set", id: "CollisionReleaseSmoothing", value: { kind: "float", value: 0.3 } }]);
  });

  it("shows a lean of 0.25 m as 25 cm and writes centimetres as metres", async () => {
    await show(present("0.25"));
    expect(input("Lean left and right, cm").value).toBe("25");
    expect(input("Lean left and right").value).toBe("25");
    await type(input("Lean left and right, cm"), "32.5");
    expect(ipcMock.defaultsSetRows).toHaveBeenLastCalledWith("f00d", [{ kind: "set", id: "PositionLimitX", value: { kind: "float", value: 0.325 } }]);
  });

  it("shows a lean of 1.5 m as 150 cm with the slider at its end, and leaves it alone until the slider moves", async () => {
    await show(present("1.5"));
    expect(input("Lean left and right, cm").value).toBe("150");
    expect(input("Lean left and right").value).toBe("100");
    await act(async () => input("Lean left and right").dispatchEvent(new Event("pointerup", { bubbles: true })));
    expect(ipcMock.defaultsSetRows).not.toHaveBeenCalled();
    await type(input("Lean left and right"), "80", "pointerup");
    expect(ipcMock.defaultsSetRows).toHaveBeenCalledWith("f00d", [{ kind: "set", id: "PositionLimitX", value: { kind: "float", value: 0.8 } }]);
  });

  it("keeps the advanced rows under Advanced, which opens and closes", async () => {
    await show(present());
    const details = input("Ease back from a wall").closest("details")!;
    expect(details).not.toBeNull();
    expect(details.querySelector("summary")!.textContent).toBe("Advanced");
    expect(input("Lean left and right").closest("details")).toBeNull();
    expect(details.open).toBe(false);
    await act(async () => details.querySelector("summary")!.click());
    expect(details.open).toBe(true);
    await act(async () => details.querySelector("summary")!.click());
    expect(details.open).toBe(false);
  });

  it("puts a lean back and says why above the list when a write is refused", async () => {
    await show(present("0.25"));
    ipcMock.defaultsSetRows.mockResolvedValue({ outcome: { kind: "refused", message: "Defaults.ini is read only." }, state: present("0.25") });
    await type(input("Lean left and right"), "80", "pointerup");
    expect(ipcMock.defaultsSetRows).toHaveBeenCalledTimes(1);
    expect(input("Lean left and right").value).toBe("25");
    expect(input("Lean left and right, cm").value).toBe("25");
    const alert = container.querySelector('[role="alert"]')!;
    expect(alert.textContent).toBe("HeadStart could not save your change to Defaults.ini.Defaults.ini is read only.");
    expect(alert.closest("fieldset")).toBeNull();
  });

  it("shows and takes numbers with the language's decimal comma, and writes them with a point", async () => {
    setLanguage("de");
    try {
      await act(async () =>
        root.render(<OptionValue row={{ id: "CollisionReleaseSmoothing", group: "advanced", codec: { kind: "float", min: 0, max: 1 } }} label="x" value={{ kind: "float", value: 0.1234 }} keys={[]} revision={0} onSet={sent} />),
      );
      const box = container.querySelector<HTMLInputElement>("input")!;
      expect(box.value).toBe("0,1234");
      await type(box, "0,1234");
      expect(sent).not.toHaveBeenCalled();
      await type(box, "0,35");
      expect(sent).toHaveBeenLastCalledWith({ kind: "float", value: 0.35 });
      await type(box, "0.4");
      expect(sent).toHaveBeenLastCalledWith({ kind: "float", value: 0.4 });
    } finally {
      setLanguage("en");
    }
  });

  it("takes centimetres to a tenth and refuses finer ones rather than round them", async () => {
    await show(present("0.3"));
    await type(input("Lean left and right, cm"), "30.04");
    expect(container.textContent).toContain("Enter a number from 0 to 1000 with at most 1 decimal place.");
    expect(ipcMock.defaultsSetRows).not.toHaveBeenCalled();
  });

  it("shows the light as a multiple whose box takes any value in range", async () => {
    await show(present());
    expect(input("How far the light turns with your head, x").value).toBe("1.5");
    await type(input("How far the light turns with your head, x"), "1.33");
    expect(ipcMock.defaultsSetRows).toHaveBeenCalledWith("f00d", [{ kind: "set", id: "LightMultiplier", value: { kind: "float", value: 1.33 } }]);
  });

  it("names each row in words with its INI key beneath, and shows the file in Explorer", async () => {
    ipcMock.openPath.mockResolvedValue(undefined);
    await show(present());
    const label = [...container.querySelectorAll("div")].find((d) => d.textContent === "Lean left and right")!;
    expect(label.nextElementSibling!.textContent).toBe("PositionLimitX");
    expect(container.textContent).toContain("How far leaning left or right moves the view.");
    expect(container.textContent).toContain("RotationEnabled, PositionEnabled");
    expect(container.textContent).not.toContain("Written as");
    const showFile = [...container.querySelectorAll("button")].find((b) => b.textContent === "Show file")!;
    await act(async () => showFile.click());
    expect(ipcMock.openPath).toHaveBeenCalledWith("Defaults.ini");
  });
});

describe("the box art offer", () => {
  const view = (ask: boolean): SettingsView => ({
    language: "en",
    language_set: false,
    system_language: "en",
    auto_mode: true,
    recenter_key: "Delete",
    recenter_key_set: false,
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
    webcam: { camera: null, fov_deg: 56, fov_listed: null, smoothing: 0.75, moves: 0, move_filter: "one_euro", move_amount: 0.35, engine: "headlock", headlock_label: "Headlock", ask_camera: true, auto_start: true, send_port: null, camera_tilt: true, share: false, response: evenResponse(), set: { fov_deg: false, smoothing: false, moves: false, move_filter: false, move_amount: false, engine: false, ask_camera: false } },
    kept_old_mods: [],
    box_art: { ask, ask_set: !ask, offered: [620] },
    stereo: stereoOff(),
    vr: vrOff(),
    path: "settings.toml",
  });
  const toggle = () => container.querySelector<HTMLButtonElement>('[role="switch"][aria-labelledby="boxart-label"]')!;

  it("turns off with one setting and back on asking about every game again", async () => {
    ipcMock.settingsState.mockResolvedValue({ state: "ready", view: view(true) });
    await act(() => loadSettings());
    ipcMock.changeSettings.mockResolvedValue(view(false));
    await show(absent());
    expect(toggle().getAttribute("aria-checked")).toBe("true");
    await act(async () => toggle().click());
    expect(ipcMock.changeSettings).toHaveBeenLastCalledWith({ kind: "set", setting: { key: "box_art_ask", value: false } });
    expect(toggle().getAttribute("aria-checked")).toBe("false");
    ipcMock.changeSettings.mockResolvedValue(view(true));
    await act(async () => toggle().click());
    expect(ipcMock.changeSettings.mock.calls.slice(-2)).toEqual([
      [{ kind: "reset", key: { key: "box_art_offered" } }],
      [{ kind: "reset", key: { key: "box_art_ask" } }],
    ]);
  });

  const catalog: CatalogBackend[] = [
    {
      name: "unreal",
      label: "Unreal backend",
      games: [
        { name: "Thief", exes: ["Shipping-ThiefGame.exe"], java_mains: [], stores: { steam: 239160 } },
        { name: "ABZU", exes: ["AbzuGame-Win64-Shipping.exe"], java_mains: [], stores: { steam: 384190 } },
        { name: "Mixtape", exes: ["Mixtape.exe"], java_mains: [], stores: {} },
      ],
      others: [],
    },
  ];
  const now = () => [...container.querySelectorAll("button")].find((b) => b.textContent === "Download box art now")!;
  const showWith = async (c: CatalogBackend[] | null) => {
    ipcMock.settingsState.mockResolvedValue({ state: "ready", view: view(true) });
    ipcMock.changeSettings.mockResolvedValue(view(true));
    await act(() => loadSettings());
    ipcMock.defaultsState.mockResolvedValue(absent());
    await act(async () => root.render(<Settings catalog={c} games={[]} />));
  };
  const settle = async () => {
    for (let i = 0; i < 6; i++) await act(async () => {});
  };

  it("downloads box art now for every game with none or only Steam's stand-in, asked about before or not", async () => {
    ipcMock.boxArt.mockResolvedValue({ found: [239160], unavailable: [], problems: [] });
    loadGenerated.mockResolvedValue(true);
    ipcMock.downloadBoxArt.mockResolvedValue({ got: [239160], failed: ["Steam app 384190: Steam has no 600 x 900 box art for this game"] });
    await showWith(catalog);
    expect(ipcMock.boxArt).not.toHaveBeenCalled();
    await act(async () => now().click());
    await settle();
    expect(ipcMock.boxArt).toHaveBeenCalledWith([239160, 384190]);
    expect(loadGenerated).toHaveBeenCalledWith(expect.stringMatching(/^http:\/\/boxart\.localhost\/239160\?v=\d+$/));
    expect(ipcMock.changeSettings).toHaveBeenLastCalledWith({ kind: "set", setting: { key: "box_art_offered", value: [239160, 384190] } });
    expect(ipcMock.downloadBoxArt).toHaveBeenCalledWith([239160, 384190], expect.any(Function));
    const said = container.querySelector("[data-boxart-now]")!.textContent;
    expect(said).toContain("HeadStart downloaded box art for 1 game.Box art for 1 game did not download, so it keeps what it shows now:");
    expect(said).toContain("Steam app 384190: Steam has no 600 x 900 box art for this game");
    expect(now().disabled).toBe(false);
  });

  it("reads the art at a new address after a download, so the webview does not show the old picture", async () => {
    ipcMock.boxArt.mockResolvedValue({ found: [239160], unavailable: [], problems: [] });
    loadGenerated.mockResolvedValue(true);
    ipcMock.downloadBoxArt.mockResolvedValue({ got: [239160, 384190], failed: [] });
    await showWith(catalog);
    await act(async () => now().click());
    await settle();
    const first = loadGenerated.mock.calls.at(-1)![0] as string;
    loadGenerated.mockResolvedValue(false);
    await act(async () => now().click());
    await settle();
    expect(loadGenerated.mock.calls.at(-1)![0]).not.toBe(first);
  });

  it("keeps a download's result when Settings is left while it runs", async () => {
    ipcMock.boxArt.mockResolvedValue({ found: [], unavailable: [], problems: [] });
    let finish: (r: { got: number[]; failed: string[] }) => void = () => {};
    let told: (p: { done: number; total: number; failed: number }) => void = () => {};
    ipcMock.downloadBoxArt.mockImplementation((_ids: unknown, onProgress: typeof told) => {
      told = onProgress;
      return new Promise((r) => (finish = r));
    });
    await showWith(catalog);
    await act(async () => now().click());
    await settle();
    const said = () => container.querySelector("[data-boxart-now]")!.textContent;
    const bar = () => container.querySelector('[role="progressbar"]')!.getAttribute("aria-valuenow");
    expect(said()).toBe("Downloading box art: 0 of 2 games done.");
    expect(bar()).toBe("0");
    act(() => told({ done: 1, total: 2, failed: 1 }));
    expect(said()).toBe("Downloading box art: 1 of 2 games done, 1 did not download.");
    expect(bar()).toBe("1");
    act(() => root.unmount());
    await act(async () => finish({ got: [239160, 384190], failed: [] }));
    root = createRoot(container);
    await showWith(catalog);
    expect(container.querySelector("[data-boxart-now]")!.textContent).toBe("HeadStart downloaded box art for 2 games.");
    act(() => root.unmount());
    await act(() => new Promise((r) => setTimeout(r, 0)));
    root = createRoot(container);
    await showWith(catalog);
    expect(container.querySelector("[data-boxart-now]")).toBeNull();
  });

  it("shows how far a download the Games page started has got, and holds the button meanwhile", async () => {
    ipcMock.boxArt.mockResolvedValue({ found: [], unavailable: [], problems: [] });
    let finish: (r: { got: number[]; failed: string[] }) => void = () => {};
    let told: (p: { done: number; total: number; failed: number }) => void = () => {};
    ipcMock.downloadBoxArt.mockImplementation((_ids: unknown, onProgress: typeof told) => {
      told = onProgress;
      return new Promise((r) => (finish = r));
    });
    await showWith(catalog);
    let running: Promise<unknown> = Promise.resolve();
    await act(async () => {
      running = downloadArt([239160, 384190, 620]);
    });
    act(() => told({ done: 2, total: 3, failed: 0 }));
    expect(container.querySelector("[data-boxart-now]")!.textContent).toBe("Downloading box art: 2 of 3 games done.");
    expect(now().disabled).toBe(true);
    await act(async () => {
      finish({ got: [239160, 384190, 620], failed: [] });
      await running;
    });
    expect(container.querySelector("[data-boxart-now]")).toBeNull();
    expect(now().disabled).toBe(false);
  });

  it("takes the progress away when the download fails part way", async () => {
    ipcMock.boxArt.mockResolvedValue({ found: [], unavailable: [], problems: [] });
    let fail: (e: string) => void = () => {};
    let told: (p: { done: number; total: number; failed: number }) => void = () => {};
    ipcMock.downloadBoxArt.mockImplementation((_ids: unknown, onProgress: typeof told) => {
      told = onProgress;
      return new Promise((_r, j) => (fail = j));
    });
    await showWith(catalog);
    await act(async () => now().click());
    await settle();
    act(() => told({ done: 1, total: 2, failed: 0 }));
    await act(async () => fail("the box art folder is read only"));
    await settle();
    expect(container.querySelector('[role="progressbar"]')).toBeNull();
    expect(container.textContent).toContain("HeadStart could not download box art.the box art folder is read only");
  });

  it("keeps what it could not read when the download fails", async () => {
    ipcMock.boxArt.mockResolvedValue({ found: [239160], unavailable: [], problems: ["Steam app 384190: the folder is locked"] });
    loadGenerated.mockResolvedValue(true);
    ipcMock.downloadBoxArt.mockRejectedValue("the box art folder is read only");
    await showWith(catalog);
    await act(async () => now().click());
    await settle();
    expect(container.textContent).toContain("HeadStart could not download box art.the box art folder is read only");
    expect(container.textContent).toContain("Steam app 384190: the folder is locked");
    expect(now().disabled).toBe(false);
  });

  it("names the art it could not read rather than calling it fine", async () => {
    ipcMock.boxArt.mockResolvedValue({ found: [239160, 384190], unavailable: [], problems: ["Steam app 620: the folder is locked"] });
    loadGenerated.mockImplementation(async (url: string) => {
      if (url.includes("384190")) throw new Error("the picture did not decode");
      return false;
    });
    await showWith(catalog);
    await act(async () => now().click());
    await settle();
    expect(ipcMock.downloadBoxArt).not.toHaveBeenCalled();
    expect(container.querySelector("[data-boxart-now]")!.textContent).toBe("HeadStart found no box art to download.");
    expect(container.textContent).toContain("HeadStart could not read the box art on this PC for some games:");
    expect(container.textContent).toContain("Steam app 620: the folder is locked");
    expect(container.textContent).toContain("The box art for ABZU (Steam app 384190) could not be read.the picture did not decode");
  });

  it("says so when no game is missing box art, and reads afresh on the next press", async () => {
    ipcMock.boxArt.mockResolvedValue({ found: [239160, 384190], unavailable: [], problems: [] });
    loadGenerated.mockResolvedValue(false);
    await showWith(catalog);
    await act(async () => now().click());
    await settle();
    expect(ipcMock.downloadBoxArt).not.toHaveBeenCalled();
    expect(container.querySelector("[data-boxart-now]")!.textContent).toBe("No game is missing box art that HeadStart can download.");
    await act(async () => now().click());
    await settle();
    expect(ipcMock.boxArt).toHaveBeenCalledTimes(2);
  });

  it("finishes when no game has a store to download from", async () => {
    await showWith([{ ...catalog[0], games: [catalog[0].games[2]] }]);
    await act(async () => now().click());
    await settle();
    expect(ipcMock.boxArt).not.toHaveBeenCalled();
    expect(container.querySelector("[data-boxart-now]")!.textContent).toBe("No game is missing box art that HeadStart can download.");
    expect(now().disabled).toBe(false);
  });

  it("says why it could not look, and waits for the game profiles", async () => {
    ipcMock.boxArt.mockRejectedValue("listing C:\\Steam\\appcache: denied");
    await showWith(catalog);
    await act(async () => now().click());
    await settle();
    expect(container.textContent).toContain("HeadStart could not look for box art.listing C:\\Steam\\appcache: denied");
    act(() => root.unmount());
    root = createRoot(container);
    await showWith(null);
    expect(now().disabled).toBe(true);
    expect(container.textContent).toContain("Reading the game profiles.");
  });
});

describe("the downloaded head tracking", () => {
  const row = () => [...container.querySelectorAll("div")].find((d) => d.textContent === "Downloaded head tracking")!.parentElement!.parentElement!;
  const del = () => [...container.querySelectorAll("button")].find((b) => b.textContent === "Delete downloads")!;

  it("says how much is downloaded and deletes it all", async () => {
    ipcMock.defaultsState.mockResolvedValue(absent());
    ipcMock.packagesSize.mockResolvedValue(482 * 1024 * 1024);
    await act(async () => root.render(<Settings catalog={null} games={[]} />));
    expect(row().textContent).toContain("The downloads take 482 MB.");
    ipcMock.deletePackages.mockResolvedValue(undefined);
    ipcMock.packagesSize.mockResolvedValue(0);
    await act(async () => del().click());
    expect(ipcMock.deletePackages).toHaveBeenCalledTimes(1);
    expect(row().textContent).toContain("Deleted. Nothing is downloaded now.");
    expect(del().disabled).toBe(true);
  });

  it("has nothing to delete when nothing is downloaded, and says why a delete was refused", async () => {
    ipcMock.defaultsState.mockResolvedValue(absent());
    await act(async () => root.render(<Settings catalog={null} games={[]} />));
    expect(row().textContent).toContain("Nothing is downloaded.");
    expect(del().disabled).toBe(true);

    ipcMock.packagesSize.mockResolvedValue(3 * 1024 * 1024 * 1024);
    act(() => root.unmount());
    root = createRoot(container);
    await act(async () => root.render(<Settings catalog={null} games={[]} />));
    expect(row().textContent).toContain("The downloads take 3.0 GB.");
    ipcMock.deletePackages.mockRejectedValue("Head tracking is downloading. Try again once it has finished");
    await act(async () => del().click());
    expect(container.textContent).toContain("Head tracking is downloading. Try again once it has finished");
    expect(row().textContent).toContain("The downloads take 3.0 GB.");
    expect(del().disabled).toBe(false);
  });
});

describe("the webcam question", () => {
  const view = (ask: boolean): SettingsView => ({
    language: "en",
    language_set: false,
    system_language: "en",
    auto_mode: true,
    recenter_key: "Delete",
    recenter_key_set: false,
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
    webcam: {
      camera: null,
      fov_deg: 56,
      fov_listed: null,
      smoothing: 0.75,
      moves: 0,
      move_filter: "one_euro",
      move_amount: 0.35,
      engine: "headlock", headlock_label: "Headlock",
      ask_camera: ask,
      auto_start: true,
      send_port: null,
      camera_tilt: true,
      share: false,
      response: evenResponse(),
      set: { fov_deg: false, smoothing: false, moves: false, move_filter: false, move_amount: false, engine: false, ask_camera: !ask },
    },
    kept_old_mods: [],
    box_art: { ask: true, ask_set: false, offered: [] },
    stereo: stereoOff(),
    vr: vrOff(),
    path: "settings.toml",
  });
  const toggle = () => container.querySelector<HTMLButtonElement>('[role="switch"][aria-labelledby="askcamera-label"]')!;

  it("turns off with one setting and back on by resetting it", async () => {
    ipcMock.settingsState.mockResolvedValue({ state: "ready", view: view(true) });
    await act(() => loadSettings());
    ipcMock.changeSettings.mockResolvedValue(view(false));
    await show(absent());
    expect(toggle().getAttribute("aria-checked")).toBe("true");
    await act(async () => toggle().click());
    expect(ipcMock.changeSettings).toHaveBeenLastCalledWith({ kind: "set", setting: { key: "webcam_ask_camera", value: false } });
    expect(toggle().getAttribute("aria-checked")).toBe("false");
    ipcMock.changeSettings.mockResolvedValue(view(true));
    await act(async () => toggle().click());
    expect(ipcMock.changeSettings).toHaveBeenLastCalledWith({ kind: "reset", key: { key: "webcam_ask_camera" } });
    expect(toggle().getAttribute("aria-checked")).toBe("true");
  });

  it("has a switch that brings the firewall warning back once the player turned it off, and none before", async () => {
    const firewall = () => container.querySelector<HTMLButtonElement>('[role="switch"][aria-labelledby="firewall-label"]');
    ipcMock.settingsState.mockResolvedValue({ state: "ready", view: view(true) });
    await act(() => loadSettings());
    await show(absent());
    expect(firewall()).toBeNull();
    ipcMock.settingsState.mockResolvedValue({ state: "ready", view: { ...view(true), firewall_warning: false } });
    await act(() => loadSettings());
    expect(firewall()!.getAttribute("aria-checked")).toBe("false");
    ipcMock.changeSettings.mockResolvedValue(view(true));
    await act(async () => firewall()!.click());
    expect(ipcMock.changeSettings).toHaveBeenLastCalledWith({ kind: "reset", key: { key: "firewall_warning" } });
    expect(firewall()!.getAttribute("aria-checked")).toBe("true");
  });
});

describe("the games HeadStart does not warn about", () => {
  const view = (quiet: string[]): SettingsView => ({
    language: "en",
    language_set: false,
    system_language: "en",
    auto_mode: true,
    recenter_key: "Delete",
    recenter_key_set: false,
    one_game_list: false,
    newest_first: false,
    favourite_games: [],
    quiet_games: quiet,
    close_to_tray: true,
    update_automatically: true,
    test_updates: false,
    firewall_warning: true,
    tracker_port: 4242,
    tracker_port_set: false,
    tracker_smoothing: { players: [], amount: 0.15, set: { players: false, amount: false } },
    tracker_response: false,
    webcam: {
      camera: null,
      fov_deg: 56,
      fov_listed: null,
      smoothing: 0.75,
      moves: 0,
      move_filter: "one_euro",
      move_amount: 0.35,
      engine: "headlock", headlock_label: "Headlock",
      ask_camera: true,
      auto_start: true,
      send_port: null,
      camera_tilt: true,
      share: false,
      response: evenResponse(),
      set: { fov_deg: false, smoothing: false, moves: false, move_filter: false, move_amount: false, engine: false, ask_camera: false },
    },
    kept_old_mods: [],
    box_art: { ask: true, ask_set: false, offered: [] },
    stereo: stereoOff(),
    vr: vrOff(),
    path: "settings.toml",
  });
  const label = () => [...container.querySelectorAll("div")].find((d) => d.textContent === "Games HeadStart doesn't warn you about");

  it("lists each by name with a button that tells about it again, and goes once there are none", async () => {
    ipcMock.settingsState.mockResolvedValue({ state: "ready", view: view(["lithtech/F.E.A.R.", "unreal/Thief"]) });
    await act(() => loadSettings());
    await show(absent());
    expect(label()).toBeDefined();
    const again = container.querySelector<HTMLButtonElement>('button[aria-label="Tell me again about Thief"]')!;
    expect(again.textContent).toBe("Tell me again");
    expect(again.closest("li")?.textContent).toBe("ThiefTell me again");
    ipcMock.changeSettings.mockResolvedValue(view(["lithtech/F.E.A.R."]));
    await act(async () => again.click());
    expect(ipcMock.changeSettings).toHaveBeenLastCalledWith({ kind: "reset", key: { key: "quiet_game", game: "unreal/Thief" } });
    expect(container.querySelector('button[aria-label="Tell me again about Thief"]')).toBeNull();
    ipcMock.changeSettings.mockResolvedValue(view([]));
    await act(async () => container.querySelector<HTMLButtonElement>('button[aria-label="Tell me again about F.E.A.R."]')!.click());
    expect(label()).toBeUndefined();
  });
  it("names a game's Linux build message apart from Auto head tracking's, and turns that one back on", async () => {
    ipcMock.settingsState.mockResolvedValue({ state: "ready", view: view(["hpl/Amnesia", "linux:hpl/Amnesia"]) });
    await act(() => loadSettings());
    await show(absent());
    const items = [...container.querySelectorAll('ul[aria-labelledby="quiet-label"] li')].map((li) => li.textContent);
    expect(items).toEqual(["AmnesiaTell me again", "Amnesia (Linux version)Tell me again"]);
    ipcMock.changeSettings.mockResolvedValue(view(["hpl/Amnesia"]));
    await act(async () => container.querySelector<HTMLButtonElement>('button[aria-label="Tell me again about Amnesia (Linux version)"]')!.click());
    expect(ipcMock.changeSettings).toHaveBeenLastCalledWith({ kind: "reset", key: { key: "quiet_game", game: "linux:hpl/Amnesia" } });
  });
});

describe("the close button", () => {
  const view = (toTray: boolean): SettingsView => ({
    language: "en",
    language_set: false,
    system_language: "en",
    auto_mode: true,
    recenter_key: "Delete",
    recenter_key_set: false,
    one_game_list: false,
    newest_first: false,
    favourite_games: [],
    quiet_games: [],
    close_to_tray: toTray,
    update_automatically: true,
    test_updates: false,
    firewall_warning: true,
    tracker_port: 4242,
    tracker_port_set: false,
    tracker_smoothing: { players: [], amount: 0.15, set: { players: false, amount: false } },
    tracker_response: false,
    webcam: {
      camera: null,
      fov_deg: 56,
      fov_listed: null,
      smoothing: 0.75,
      moves: 0,
      move_filter: "one_euro",
      move_amount: 0.35,
      engine: "headlock", headlock_label: "Headlock",
      ask_camera: true,
      auto_start: true,
      send_port: null,
      camera_tilt: true,
      share: false,
      response: evenResponse(),
      set: { fov_deg: false, smoothing: false, moves: false, move_filter: false, move_amount: false, engine: false, ask_camera: false },
    },
    kept_old_mods: [],
    box_art: { ask: true, ask_set: false, offered: [] },
    stereo: stereoOff(),
    vr: vrOff(),
    path: "settings.toml",
  });
  const toggle = () => container.querySelector<HTMLButtonElement>('[role="switch"][aria-labelledby="closetotray-label"]')!;

  it("keeps HeadStart in the tray until turned off with one setting, and again once that is reset", async () => {
    ipcMock.settingsState.mockResolvedValue({ state: "ready", view: view(true) });
    await act(() => loadSettings());
    ipcMock.changeSettings.mockResolvedValue(view(false));
    await show(absent());
    expect(toggle().getAttribute("aria-checked")).toBe("true");
    await act(async () => toggle().click());
    expect(ipcMock.changeSettings).toHaveBeenLastCalledWith({ kind: "set", setting: { key: "close_to_tray", value: false } });
    expect(toggle().getAttribute("aria-checked")).toBe("false");
    ipcMock.changeSettings.mockResolvedValue(view(true));
    await act(async () => toggle().click());
    expect(ipcMock.changeSettings).toHaveBeenLastCalledWith({ kind: "reset", key: { key: "close_to_tray" } });
    expect(toggle().getAttribute("aria-checked")).toBe("true");
  });
});
