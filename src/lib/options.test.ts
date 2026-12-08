// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { describe, expect, it } from "vitest";
import type { AimMode, DefaultsRow, Fallback, GameOptionRow, GameOptions, Held, Value } from "./ipc";
import { testWords } from "./testWords";
import {
  aimModeOf,
  aimModeRows,
  aimModes,
  anySetHere,
  builtInValue,
  defaultsAimMode,
  defaultsTrackingMode,
  followsText,
  gameAimMode,
  gameTrackingMode,
  gameValue,
  hotkeySummary,
  rowState,
  trackingModeOf,
  useDefaultEdits,
  resetLabel,
  leanMetres,
  optionHelp,
  optionLabel,
  rowsByGroup,
} from "./options";

const on = (value: boolean): Value => ({ kind: "bool", value });

function gameRow(id: string, held: Held, fallback: Fallback, extra: Partial<GameOptionRow> = {}): GameOptionRow {
  const value = held.state === "set" && fallback.value?.kind === "bool" ? on(held.text === "true") : null;
  return {
    id,
    section: "Position",
    key: id,
    codec: { kind: "bool" },
    help: "",
    ...testWords(id),
    held,
    value,
    own: false,
    fallback,
    note: null,
    ...extra,
  };
}

const fromDefaults = (v: boolean): Fallback => ({ from: "defaults", text: String(v), value: on(v) });
const missing: Held = { state: "missing" };
const set = (text: string): Held => ({ state: "set", text });

function options(rows: GameOptionRow[], ads = true, firstPerson = false): GameOptions {
  return { path: "C:\\g\\UniversalHeadTracking.game.ini", identity: null, notEdited: null, profile: null, ads, firstPerson, frameRateUnlock: false, fxaa: false, mirrors: false, widescreen: false, cutscenes: false, gameFovOwnOnly: null, rows, keys: [] };
}

function defaultsRow(id: string, builtIn: string, read: DefaultsRow["read"]): DefaultsRow {
  return { id, section: "Position", key: id, codec: { kind: "bool" }, builtIn, help: "", ...testWords(id), read };
}

describe("groups and units", () => {
  it("lists rows by group and refuses a group no page lists", () => {
    const by = rowsByGroup([{ id: "ToggleKey", group: "hotkeys" as const }, { id: "UdpPort", group: "hidden" as const }]);
    expect(by.get("hotkeys")!.map((r) => r.id)).toEqual(["ToggleKey"]);
    expect(() => rowsByGroup([{ id: "X", group: "extra" as unknown as "aim" }])).toThrow("X is in the group extra, which no page lists");
  });

  it("names a row and says what it does", () => {
    expect(optionLabel({ id: "PositionLimitX" })).toBe("Lean left and right");
    expect(optionHelp({ id: "PositionLimitX" })).toBe("How far leaning left or right moves the view.");
    expect(() => optionLabel({ id: "Nothing" })).toThrow("option.Nothing.label");
  });

  it("keeps centimetres from a page to a millimetre in metres", () => {
    expect(leanMetres(32.5)).toBe(0.325);
  });
});

describe("aim mode", () => {
  it("reads every combination of the three rows as the backend does", () => {
    const table: [boolean, boolean, boolean, AimMode][] = [
      [false, false, false, "sightsLocked"],
      [false, true, false, "sightsLocked"],
      [true, false, false, "trueFreeLook"],
      [true, true, false, "freeLookMarker"],
      [false, false, true, "stockSights"],
      [false, true, true, "stockSights"],
      [true, false, true, "stockSights"],
      [true, true, true, "stockSights"],
    ];
    for (const [t, f, s, mode] of table) expect(aimModeOf(t, f, s)).toBe(mode);
  });

  it("writes each mode as rows that read back as that mode", () => {
    expect(aimModeRows("sightsLocked")).toEqual([false, false, false]);
    expect(aimModeRows("freeLookMarker")).toEqual([true, true, false]);
    expect(aimModeRows("trueFreeLook")).toEqual([true, false, false]);
    expect(aimModeRows("stockSights")).toEqual([false, false, true]);
    for (const { mode } of aimModes()) expect(aimModeOf(...aimModeRows(mode))).toBe(mode);
  });

  it("offers the four modes under the labels the player sees, in hotkey order", () => {
    expect(aimModes().map((m) => m.label)).toEqual([
      "Sights locked",
      "Free look with a marker",
      "True free look",
      "Stock sights",
    ]);
  });

  it("reads Defaults.ini's aim mode from the accepted rows, the built-in where a row is refused", () => {
    const rows = [
      defaultsRow("TrueFreeLook", "false", { state: "accepted", line: 3, text: "true", value: on(true) }),
      defaultsRow("FreeLookMarker", "false", { state: "refused", line: 4, text: "yes", reason: "not a bool", builtIn: "false" }),
      defaultsRow("StockSights", "false", null),
    ];
    expect(defaultsAimMode(rows)).toBe("trueFreeLook");
  });

  it("reads a game's aim mode row by row from the file or the fallback", () => {
    const o = options([
      gameRow("TrueFreeLook", set("true"), fromDefaults(false)),
      gameRow("FreeLookMarker", missing, fromDefaults(true)),
      gameRow("StockSights", { state: "invalid", text: "2", reason: "not a bool" }, fromDefaults(false)),
    ]);
    expect(gameAimMode(o)).toBe("freeLookMarker");
  });
});

describe("tracking mode", () => {
  it("names the three modes and refuses both rows false", () => {
    expect(trackingModeOf(true, true)).toBe("both");
    expect(trackingModeOf(true, false)).toBe("rotation");
    expect(trackingModeOf(false, true)).toBe("position");
    expect(trackingModeOf(false, false)).toBeNull();
  });

  it("takes both rows from the fallback when a game's file turns both off, as the backend does", () => {
    const o = options([
      gameRow("RotationEnabled", set("false"), fromDefaults(true)),
      gameRow("PositionEnabled", set("false"), fromDefaults(false)),
    ]);
    expect(gameTrackingMode(o)).toBe("rotation");
  });

  it("takes the built-in pair when Defaults.ini turns both off", () => {
    const rows = [
      defaultsRow("RotationEnabled", "true", { state: "accepted", line: 1, text: "false", value: on(false) }),
      defaultsRow("PositionEnabled", "true", { state: "accepted", line: 2, text: "false", value: on(false) }),
    ];
    expect(defaultsTrackingMode(rows)).toBe("both");
  });
});

describe("a game's rows", () => {
  it("says where each row's value comes from", () => {
    const fallback = fromDefaults(true);
    expect(rowState(gameRow("CollisionEnabled", missing, fallback))).toEqual({ kind: "follows", fallback });
    expect(rowState(gameRow("CollisionEnabled", { state: "default" }, fallback))).toEqual({ kind: "follows", fallback });
    expect(rowState(gameRow("CollisionEnabled", set("false"), fallback))).toEqual({
      kind: "setHere",
      text: "false",
      value: on(false),
    });
    expect(rowState(gameRow("CollisionEnabled", { state: "invalid", text: "maybe", reason: "not a bool" }, fallback))).toEqual({
      kind: "invalid",
      text: "maybe",
      reason: "not a bool",
      fallback,
    });
  });

  it("runs on the file's value when set, else on the fallback, also when the file's value is refused", () => {
    expect(gameValue(gameRow("CollisionEnabled", set("false"), fromDefaults(true)))).toEqual(on(false));
    expect(gameValue(gameRow("CollisionEnabled", missing, fromDefaults(true)))).toEqual(on(true));
    expect(gameValue(gameRow("CollisionEnabled", { state: "invalid", text: "?", reason: "r" }, fromDefaults(true)))).toEqual(on(true));
  });

  it("words a row the profile defaults apart from one that follows Defaults.ini", () => {
    expect(followsText(false)).toBe("uses your defaults");
    expect(followsText(true)).toBe("the game's own value");
    expect(resetLabel(false)).toBe("Reset to my default");
    expect(resetLabel(true)).toBe("Reset to the game's value");
  });

  it("counts a row set to default as not set here", () => {
    const o = options([
      gameRow("RotationEnabled", { state: "default" }, fromDefaults(true)),
      gameRow("PositionEnabled", missing, fromDefaults(true)),
    ]);
    expect(anySetHere(o, ["RotationEnabled", "PositionEnabled"])).toBe(false);
    o.rows[1] = gameRow("PositionEnabled", set("false"), fromDefaults(true));
    expect(anySetHere(o, ["RotationEnabled", "PositionEnabled"])).toBe(true);
  });

  it("hands rows back by writing default to each", () => {
    expect(useDefaultEdits(["TrueFreeLook", "FreeLookMarker", "StockSights"])).toEqual([
      { kind: "useDefault", id: "TrueFreeLook" },
      { kind: "useDefault", id: "FreeLookMarker" },
      { kind: "useDefault", id: "StockSights" },
    ]);
  });
});

describe("hotkeys", () => {
  const hotkeys = (id: string, held: Held, fallback: Fallback, value: Value | null = null): GameOptionRow => ({
    id,
    section: "Hotkeys",
    key: id,
    codec: { kind: "hotkeys" },
    help: "",
    ...testWords(id),
    held,
    value,
    own: false,
    fallback,
    note: null,
  });
  const builtIn = (text: string, value: Value): Fallback => ({ from: "builtIn", text, value });
  const rows = [
    hotkeys("ToggleKey", set("F9"), builtIn("End", { kind: "hotkeys", value: [] }), {
      kind: "hotkeys",
      value: [{ modifiers: [], key: "F9" }],
    }),
    hotkeys("CycleTrackingModeKey", missing, builtIn("PageUp, Ctrl+Shift+G", {
      kind: "hotkeys",
      value: [
        { modifiers: [], key: "PageUp" },
        { modifiers: ["Ctrl", "Shift"], key: "G" },
      ],
    })),
    hotkeys("YawModeKey", set("0x7C"), builtIn("PageDown", { kind: "hotkeys", value: [{ modifiers: [], key: "PageDown" }] })),
    hotkeys("TrueFreeLookKey", set(""), builtIn("Insert", { kind: "hotkeys", value: [{ modifiers: [], key: "Insert" }] }), {
      kind: "hotkeys",
      value: [],
    }),
  ];

  it("lists the keys the backend runs on, a key code as the file writes it", () => {
    expect(hotkeySummary(options(rows)).map((h) => h.keys)).toEqual(["F9", "PageUp or Ctrl+Shift+G", "0x7C", "No keys"]);
  });

  it("leaves out the aim mode hotkey in a game with no aim mode", () => {
    expect(hotkeySummary(options(rows, false)).map((h) => h.id)).toEqual(["ToggleKey", "CycleTrackingModeKey", "YawModeKey"]);
  });

  it("lists the first person key only in a game with first person", () => {
    const firstPerson = hotkeys("FirstPersonKey", missing, builtIn("ScrollLock, Ctrl+Shift+B", {
      kind: "hotkeys",
      value: [
        { modifiers: [], key: "ScrollLock" },
        { modifiers: ["Ctrl", "Shift"], key: "B" },
      ],
    }));
    expect(hotkeySummary(options([...rows, firstPerson], false, true)).at(-1)).toEqual({
      id: "FirstPersonKey",
      keys: "ScrollLock or Ctrl+Shift+B",
      what: "Swoops the view to first person and back",
    });
    expect(hotkeySummary(options([...rows, firstPerson], false, false)).map((h) => h.id)).not.toContain("FirstPersonKey");
  });

  it("reads a built-in hotkey list from the schema's text", () => {
    const row: DefaultsRow = {
      id: "ToggleKey",
      section: "Hotkeys",
      key: "ToggleKey",
      codec: { kind: "hotkeys" },
      builtIn: "End, Ctrl+Shift+Y",
      help: "",
      ...testWords("ToggleKey"),
      read: null,
    };
    expect(builtInValue(row)).toEqual({
      kind: "hotkeys",
      value: [
        { modifiers: [], key: "End" },
        { modifiers: ["Ctrl", "Shift"], key: "Y" },
      ],
    });
  });
});
