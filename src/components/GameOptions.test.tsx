// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// @vitest-environment jsdom
import { act } from "react";
import { createRoot, type Root } from "react-dom/client";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import type { Fallback, GameOptionRow, GameOptions as Options, Held } from "@/lib/ipc";

const ipcMock = vi.hoisted(() => ({
  gameSetRows: vi.fn(),
}));
vi.mock("@/lib/ipc", () => ({ ipc: ipcMock }));

import { GameOptions } from "./GameOptions";
import { testWords } from "@/lib/testWords";

(globalThis as { IS_REACT_ACT_ENVIRONMENT?: boolean }).IS_REACT_ACT_ENVIRONMENT = true;

let container: HTMLDivElement;
let root: Root;

beforeEach(() => {
  container = document.createElement("div");
  document.body.appendChild(container);
  root = createRoot(container);
  for (const f of Object.values(ipcMock)) f.mockReset();
});

afterEach(() => {
  act(() => root.unmount());
  container.remove();
});

const on = (value: boolean) => ({ kind: "bool" as const, value });
const missing: Held = { state: "missing" };

function row(id: string, section: string, held: Held, fallback: Fallback, own = false): GameOptionRow {
  return {
    id,
    section,
    key: id,
    codec: { kind: "bool" },
    help: "",
    ...testWords(id),
    held,
    value: held.state === "set" ? on(held.text === "true") : null,
    own,
    fallback,
    note: null,
  };
}

const defaults = (v: boolean): Fallback => ({ from: "defaults", text: String(v), value: on(v) });

function options(
  rows: GameOptionRow[],
  ads = true,
  firstPerson = false,
  gameFovOwnOnly: string | null = null,
  frameRateUnlock = false,
  fxaa = false,
  cutscenes = false,
  mirrors = false,
  widescreen = false,
): Options {
  return { path: "game.ini", identity: "abc123", notEdited: null, profile: null, ads, firstPerson, frameRateUnlock, fxaa, mirrors, widescreen, cutscenes, gameFovOwnOnly, rows, keys: [
    { name: "End", vk: 0x23 },
    { name: "F9", vk: 0x78 },
  ] };
}

const followingRows = () => [
  row("RotationEnabled", "General", missing, defaults(true)),
  row("PositionEnabled", "Position", missing, defaults(true)),
  row("TrueFreeLook", "Position", missing, defaults(true)),
  row("FreeLookMarker", "Position", missing, defaults(true)),
  row("StockSights", "Position", missing, defaults(false)),
  row("CollisionEnabled", "Position", missing, defaults(true)),
];

function render(node: React.ReactNode) {
  act(() => root.render(node));
}

function button(name: string): HTMLButtonElement {
  const found = [...container.querySelectorAll("button")].filter((b) => b.textContent === name);
  if (found.length === 0) throw new Error(`no button "${name}"`);
  return found[0];
}

function radio(group: string, label: string): HTMLButtonElement {
  const g = container.querySelector(`[role="radiogroup"][aria-label="${group}"]`);
  if (!g) throw new Error(`no radio group "${group}"`);
  const r = [...g.querySelectorAll<HTMLButtonElement>('[role="radio"]')].find((x) => x.textContent === label);
  if (!r) throw new Error(`no "${label}" in "${group}"`);
  return r;
}

const checked = (el: HTMLElement) => el.getAttribute("aria-checked") === "true";

async function click(el: HTMLElement) {
  await act(async () => el.click());
}

const lean = (held: Held): GameOptionRow => ({
  ...row("PositionLimitX", "Position", held, { from: "defaults", text: "0.3", value: { kind: "float", value: 0.3 } }),
  codec: { kind: "float", min: 0, max: 10 },
  value: held.state === "set" ? { kind: "float", value: Number(held.text) } : null,
});

const line = (label: string) => {
  const dt = [...container.querySelectorAll("dt")].find((d) => d.firstChild!.firstChild!.textContent === label || d.querySelector(".font-mono")!.textContent === label);
  if (!dt) throw new Error(`no row "${label}"`);
  return dt.parentElement!;
};

async function showAll() {
  await click(button("Show all settings"));
}

describe("a game's settings", () => {
  it("lists only what differs at first, with a count, and the rest under Show all settings", async () => {
    const rows = followingRows();
    rows[5] = row("CollisionEnabled", "Position", { state: "set", text: "false" }, defaults(true));
    const profiled: GameOptionRow = { ...lean(missing), own: true, fallback: { from: "profile", text: "0.2", value: { kind: "float", value: 0.2 } } };
    render(<GameOptions game={{ pid: 1 }} options={options([...rows, profiled])} onOptions={() => {}} />);
    expect(container.textContent).toContain("1 setting set for this game, 1 from the game's profile; the rest use your defaults.");
    expect(() => line("CollisionEnabled")).not.toThrow();
    expect(() => line("PositionLimitX")).not.toThrow();
    expect(() => line("Aim mode")).toThrow();
    expect(() => line("Tracking mode")).toThrow();
    await showAll();
    expect(() => line("Aim mode")).not.toThrow();
    expect(() => button("Show fewer settings")).not.toThrow();
    expect(() => line("Tracking mode")).not.toThrow();
  });

  it("says when a game uses your defaults for everything", () => {
    render(<GameOptions game={{ pid: 1 }} options={options([row("CollisionEnabled", "Position", missing, defaults(true))])} onOptions={() => {}} />);
    expect(container.textContent).toContain("Uses your defaults for everything.");
    expect(container.querySelectorAll("dt")).toHaveLength(0);
  });

  it("shows the control on the value a row follows, and a change makes it this game's own", async () => {
    const o = options(followingRows());
    ipcMock.gameSetRows.mockResolvedValue({ outcome: { kind: "written" }, options: o });
    const onOptions = vi.fn();
    render(<GameOptions game={{ pid: 3 }} options={o} onOptions={onOptions} />);
    await showAll();
    const collision = line("CollisionEnabled");
    const toggle = collision.querySelector<HTMLButtonElement>('[role="switch"]')!;
    expect(toggle.getAttribute("aria-checked")).toBe("true");
    expect(collision.querySelector('[aria-label="set for this game"]')).toBeNull();
    expect([...collision.querySelectorAll("button")]).toEqual([toggle]);
    await click(toggle);
    expect(ipcMock.gameSetRows).toHaveBeenLastCalledWith(3, "abc123", [{ kind: "set", id: "CollisionEnabled", value: on(false) }]);
    expect(onOptions).toHaveBeenCalledWith(o);
  });

  it("sends edits one at a time, each against the file the last one left, and keeps the form usable", async () => {
    const o = options(followingRows());
    let finish: (v: unknown) => void = () => {};
    ipcMock.gameSetRows.mockImplementationOnce(() => new Promise((resolve) => (finish = resolve)));
    ipcMock.gameSetRows.mockResolvedValue({ outcome: { kind: "written" }, options: { ...o, identity: "third" } });
    render(<GameOptions game={{ pid: 3 }} options={o} onOptions={() => {}} />);
    await showAll();
    const toggle = line("CollisionEnabled").querySelector<HTMLButtonElement>('[role="switch"]')!;
    await click(toggle);
    expect(toggle.closest("fieldset")!.disabled).toBe(false);
    await click(toggle);
    // The second waits for the first.
    expect(ipcMock.gameSetRows).toHaveBeenCalledTimes(1);
    // A read the page started before the write comes back late: its identity is not used.
    render(<GameOptions game={{ pid: 3 }} options={{ ...o, identity: "stale" }} onOptions={() => {}} />);
    await act(async () => {
      finish({ outcome: { kind: "written" }, options: { ...o, identity: "second" } });
    });
    expect(ipcMock.gameSetRows).toHaveBeenCalledTimes(2);
    expect(ipcMock.gameSetRows.mock.calls[1][1]).toBe("second");
  });

  it("marks a row this game sets and resets it to your default", async () => {
    const rows = followingRows();
    rows[5] = row("CollisionEnabled", "Position", { state: "set", text: "false" }, defaults(true));
    ipcMock.gameSetRows.mockResolvedValue({ outcome: { kind: "written" }, options: options(rows) });
    render(<GameOptions game={{ pid: 3 }} options={options(rows)} onOptions={() => {}} />);
    expect(line("CollisionEnabled").querySelector('[aria-label="set for this game"]')).not.toBeNull();
    await click(button("Reset to my default"));
    expect(ipcMock.gameSetRows).toHaveBeenLastCalledWith(3, "abc123", [{ kind: "useDefault", id: "CollisionEnabled" }]);
  });

  it("writes an aim mode picked for this game and resets all three rows to the player's default", async () => {
    const rows = followingRows();
    rows[2] = row("TrueFreeLook", "Position", { state: "set", text: "false" }, defaults(true));
    const o = options(rows);
    ipcMock.gameSetRows.mockResolvedValue({ outcome: { kind: "written" }, options: o });
    render(<GameOptions game={{ pid: 7 }} options={o} onOptions={() => {}} />);
    expect(checked(radio("Aim mode for this game", "Sights locked"))).toBe(true);
    await click(radio("Aim mode for this game", "Stock sights"));
    expect(ipcMock.gameSetRows).toHaveBeenLastCalledWith(7, "abc123", [{ kind: "aimMode", mode: "stockSights" }]);
    await click(button("Reset to my default"));
    expect(ipcMock.gameSetRows).toHaveBeenLastCalledWith(7, "abc123", [
      { kind: "useDefault", id: "TrueFreeLook" },
      { kind: "useDefault", id: "FreeLookMarker" },
      { kind: "useDefault", id: "StockSights" },
    ]);
  });

  it("shows the aim mode the player's defaults give, with no Reset while the game's file sets none", async () => {
    render(<GameOptions game={{ pid: 42 }} options={options(followingRows())} onOptions={() => {}} />);
    await showAll();
    const aim = line("Aim mode");
    expect(checked(radio("Aim mode for this game", "Free look with a marker"))).toBe(true);
    expect(aim.textContent).not.toContain("the game's own value");
    expect(aim.querySelector('[aria-label="set for this game"]')).toBeNull();
    expect([...aim.querySelectorAll("button")].some((b) => /Reset/.test(b.textContent ?? ""))).toBe(false);
  });

  it("always lists a row holding a value the backend refuses, with Reset", () => {
    const rows = [row("CollisionEnabled", "Position", { state: "invalid", text: "maybe", reason: "not true or false" }, defaults(true))];
    render(<GameOptions game={{ pid: 1 }} options={options(rows)} onOptions={() => {}} />);
    expect(line("CollisionEnabled").textContent).toContain(
      "The file holds CollisionEnabled=maybe, which the backend does not read, so it uses true.not true or false",
    );
    expect(() => button("Reset to my default")).not.toThrow();
  });

  it("shows a lean in centimetres", () => {
    render(<GameOptions game={{ pid: 1 }} options={options([lean({ state: "set", text: "0.25" })])} onOptions={() => {}} />);
    expect(container.querySelector<HTMLInputElement>('input[aria-label="Lean left and right for this game, cm"]')!.value).toBe("25");
  });

  it("says no row waits for the game to start: the backend takes every edit as it lands", async () => {
    const toggle: GameOptionRow = {
      ...row("ToggleKey", "Hotkeys", missing, { from: "defaults", text: "End", value: { kind: "hotkeys", value: [{ modifiers: [], key: "End" }] } }),
      codec: { kind: "hotkeys" },
    };
    const light: GameOptionRow = {
      ...row("LightMultiplier", "Light", missing, { from: "defaults", text: "1.5", value: { kind: "float", value: 1.5 } }),
      codec: { kind: "float", min: 0, max: 5 },
    };
    render(<GameOptions game={{ pid: 1 }} options={options([toggle, light, row("CollisionEnabled", "Position", missing, defaults(true))])} onOptions={() => {}} />);
    await showAll();
    for (const id of ["ToggleKey", "LightMultiplier", "CollisionEnabled"])
      expect(line(id).textContent).not.toMatch(/game starts|next start|restart/i);
  });

  it("shows no aim mode in a game without one", async () => {
    render(<GameOptions game={{ pid: 1 }} options={options(followingRows(), false)} onOptions={() => {}} />);
    await showAll();
    expect(container.textContent).not.toContain("Aim mode");
    expect(container.textContent).toContain("Tracking mode");
  });

  it("tells the player when the file changed under the view", async () => {
    const o = options(followingRows());
    ipcMock.gameSetRows.mockResolvedValue({ outcome: { kind: "changed", message: "The file changed." }, options: o });
    render(<GameOptions game={{ pid: 3 }} options={o} onOptions={() => {}} />);
    await showAll();
    await click(radio("Aim mode for this game", "Stock sights"));
    expect(container.querySelector('[role="alert"]')?.textContent).toContain("HeadStart has read it again");
  });

  it("lists every row from the start, Advanced open, with no button to show more, when asked for everything", () => {
    const smoothing: GameOptionRow = {
      ...row("CollisionReleaseSmoothing", "Position", missing, { from: "defaults", text: "0.9", value: { kind: "float", value: 0.9 } }),
      codec: { kind: "float", min: 0, max: 1 },
    };
    render(<GameOptions game={{ key: "unreal/Thief" }} options={options([...followingRows(), smoothing])} onOptions={() => {}} everything />);
    expect(() => line("Tracking mode")).not.toThrow();
    expect(() => line("Aim mode")).not.toThrow();
    expect(() => line("CollisionEnabled")).not.toThrow();
    expect(line("CollisionReleaseSmoothing").closest("details")).toBeNull();
    expect(() => button("Show all settings")).toThrow();
    expect(() => button("Show fewer settings")).toThrow();
  });

  it("keeps an Advanced row that differs in view when all settings are shown", async () => {
    const smoothing: GameOptionRow = {
      ...row("CollisionReleaseSmoothing", "Position", { state: "invalid", text: "lots", reason: "not a number" }, { from: "defaults", text: "0.9", value: { kind: "float", value: 0.9 } }),
      codec: { kind: "float", min: 0, max: 1 },
    };
    render(<GameOptions game={{ pid: 1 }} options={options([smoothing, row("CollisionEnabled", "Position", missing, defaults(true))])} onOptions={() => {}} />);
    await showAll();
    expect(line("CollisionReleaseSmoothing").closest("details")!.open).toBe(true);
  });

  it("shows the problem of a part of the aim mode the backend refuses", () => {
    const rows = followingRows();
    rows[4] = row("StockSights", "Position", { state: "invalid", text: "maybe", reason: "not true or false" }, defaults(false));
    render(<GameOptions game={{ pid: 1 }} options={options(rows)} onOptions={() => {}} />);
    expect(line("Aim mode").textContent).toContain("The file holds StockSights=maybe, which the backend does not read, so it uses false.not true or false");
  });

  it("says what a hotkey row naming a key code follows", async () => {
    const toggle: GameOptionRow = {
      ...row("ToggleKey", "Hotkeys", missing, { from: "defaults", text: "0x7B", value: null }),
      codec: { kind: "hotkeys" },
    };
    render(<GameOptions game={{ pid: 1 }} options={options([toggle])} onOptions={() => {}} />);
    await showAll();
    expect(line("ToggleKey").textContent).toContain("0x7Buses your defaults");
  });

  it("names where the file will go before it exists, and counts every listed row without 'the rest'", () => {
    const rows = [row("CollisionEnabled", "Position", { state: "set", text: "false" }, defaults(true))];
    render(<GameOptions game={{ pid: 1 }} options={{ ...options(rows), identity: null }} onOptions={() => {}} />);
    expect(container.textContent).toContain("HeadStart writes this game's settings to game.ini when you change one.");
    expect(container.textContent).toContain("1 setting set for this game.");
    expect(() => button("Show file")).toThrow();
  });

  it("offers only Show file for a file HeadStart does not edit", () => {
    render(<GameOptions game={{ pid: 3 }} options={{ ...options(followingRows()), notEdited: "The file has no ConfigFormat stamp." }} onOptions={() => {}} />);
    expect(container.textContent).toContain("The file has no ConfigFormat stamp.");
    expect([...container.querySelectorAll("button")].map((b) => b.textContent)).toEqual(["Show file"]);
  });

  const fov = (held: Held): GameOptionRow => ({
    ...row("GameFov", "View", held, { from: "defaults", text: "0.0", value: { kind: "float", value: 0 } }),
    codec: { kind: "float", min: 0, max: 140 },
    value: held.state === "set" ? { kind: "float", value: Number(held.text) } : null,
  });

  it("sets a field of view of the game's own from the switch, starting at 60 vertical", async () => {
    const o = options([fov({ state: "set", text: "0.0" })]);
    ipcMock.gameSetRows.mockResolvedValue({ outcome: { kind: "written" }, options: o });
    render(<GameOptions game={{ pid: 1 }} options={o} onOptions={() => {}} />);
    expect(line("GameFov").textContent).toContain("The game's own");
    await click(line("GameFov").querySelector<HTMLButtonElement>('button[role="switch"]')!);
    expect(ipcMock.gameSetRows).toHaveBeenCalledWith(1, "abc123", [{ kind: "set", id: "GameFov", value: { kind: "float", value: 60 } }]);
  });

  it("shows a set field of view in vertical degrees with its horizontal at 16:9", () => {
    render(<GameOptions game={{ pid: 1 }} options={options([fov({ state: "set", text: "60.0" })])} onOptions={() => {}} />);
    expect(line("GameFov").textContent).toContain("about 91° horizontal at 16:9");
    expect(line("GameFov").querySelector('input[type="range"]')).not.toBeNull();
  });

  it("lists the frame-rate unlock only in a game whose backend can unlock it", () => {
    const unlock = row("FrameRateUnlock", "View", { state: "set", text: "true" }, defaults(false));
    render(<GameOptions game={{ pid: 1 }} options={options([unlock], true, false, null, false)} onOptions={() => {}} />);
    expect(() => line("FrameRateUnlock")).toThrow();
    render(<GameOptions game={{ pid: 1 }} options={options([unlock], true, false, null, true)} onOptions={() => {}} />);
    expect(line("FrameRateUnlock").textContent).toContain("FrameRateUnlock");
  });

  it("lists FXAA only in a game whose backend can draw it", () => {
    const fxaa = row("Fxaa", "View", { state: "set", text: "true" }, defaults(false));
    render(<GameOptions game={{ pid: 1 }} options={options([fxaa], true, false, null, false, false)} onOptions={() => {}} />);
    expect(() => line("Fxaa")).toThrow();
    render(<GameOptions game={{ pid: 1 }} options={options([fxaa], true, false, null, false, true)} onOptions={() => {}} />);
    expect(line("Fxaa").textContent).toContain("Fxaa");
  });

  it("lists the side mirrors only in a game whose backend can draw them", () => {
    const mirrors = row("MirrorsEnabled", "View", { state: "set", text: "true" }, defaults(true));
    render(<GameOptions game={{ pid: 1 }} options={options([mirrors], true, false, null, false, false, false, false)} onOptions={() => {}} />);
    expect(() => line("MirrorsEnabled")).toThrow();
    render(<GameOptions game={{ pid: 1 }} options={options([mirrors], true, false, null, false, false, false, true)} onOptions={() => {}} />);
    expect(line("MirrorsEnabled").textContent).toContain("MirrorsEnabled");
  });

  it("lists filling wide screens only in a game whose profile names the game's own bars", () => {
    const widescreen = row("Widescreen", "View", { state: "set", text: "true" }, defaults(true));
    render(<GameOptions game={{ pid: 1 }} options={options([widescreen], true, false, null, false, false, false, false, false)} onOptions={() => {}} />);
    expect(() => line("Widescreen")).toThrow();
    render(<GameOptions game={{ pid: 1 }} options={options([widescreen], true, false, null, false, false, false, false, true)} onOptions={() => {}} />);
    expect(line("Widescreen").textContent).toContain("Widescreen");
  });

  it("lists cutscene tracking only in a game with a gate marked cutscene", () => {
    const cutscenes = row("CutsceneTracking", "View", { state: "set", text: "true" }, defaults(false));
    render(<GameOptions game={{ pid: 1 }} options={options([cutscenes], true, false, null, false, false, false)} onOptions={() => {}} />);
    expect(() => line("CutsceneTracking")).toThrow();
    render(<GameOptions game={{ pid: 1 }} options={options([cutscenes], true, false, null, false, false, true)} onOptions={() => {}} />);
    expect(line("CutsceneTracking").textContent).toContain("CutsceneTracking");
  });

  it("says a game whose backend cannot change it keeps its own field of view", async () => {
    render(<GameOptions game={{ pid: 1 }} options={options([fov({ state: "set", text: "80.0" })], true, false, "This engine draws at a fixed FOV.")} onOptions={() => {}} />);
    expect(line("GameFov").textContent).toContain("HeadStart leaves this game's field of view as the game sets it.This engine draws at a fixed FOV.");
    expect(line("GameFov").querySelector("input")).toBeNull();
  });
});
