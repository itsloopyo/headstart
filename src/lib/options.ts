// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { listText, t, type Key, type Told } from "./i18n";
import type {
  AimMode,
  Binding,
  DefaultsRow,
  Fallback,
  GameEdit,
  GameOptionRow,
  GameOptions,
  OptionGroup,
  TrackingMode,
  Value,
} from "./ipc";

export const ROTATION = "RotationEnabled";
export const POSITION = "PositionEnabled";
export const TRUE_FREE_LOOK = "TrueFreeLook";
export const FREE_LOOK_MARKER = "FreeLookMarker";
export const STOCK_SIGHTS = "StockSights";
export const AIM_MODE_KEY = "TrueFreeLookKey";
export const FIRST_PERSON_KEY = "FirstPersonKey";
export const FRAME_RATE_UNLOCK = "FrameRateUnlock";
export const FXAA = "Fxaa";
export const MIRRORS_ENABLED = "MirrorsEnabled";
export const WIDESCREEN = "Widescreen";
export const CUTSCENE_TRACKING = "CutsceneTracking";
export const GAME_FOV = "GameFov";
/** GameFov's value for the game's own field of view. */
export const GAME_FOV_OWN = 0;
/** Where the slider starts when the player sets a field of view of their own: about 91 degrees
 * horizontal on a 16:9 screen. */
export const GAME_FOV_START = 60;
/** The slider's range, vertical degrees. The row takes 0 to 140; below 20 is a telescope. */
export const GAME_FOV_MIN = 20;
export const GAME_FOV_MAX = 140;

/** A vertical field of view in degrees as the horizontal one on a screen `aspect` wide. */
export function horizontalFov(verticalDeg: number, aspect: number): number {
  const half = (verticalDeg * Math.PI) / 360;
  return (Math.atan(Math.tan(half) * aspect) * 360) / Math.PI;
}
export const AIM_ROWS = [TRUE_FREE_LOOK, FREE_LOOK_MARKER, STOCK_SIGHTS] as const;
export const MODE_ROWS = [ROTATION, POSITION] as const;
export const MODIFIERS = ["Ctrl", "Shift", "Alt"] as const;

/** The groups a page lists, in order. Advanced comes last, collapsed. */
const GROUPS = ["tracking", "aim", "leaning", "light", "view", "hotkeys", "advanced"] as const;

export function groups(): { group: Exclude<OptionGroup, "hidden">; title: string }[] {
  return GROUPS.map((group) => ({ group, title: t(`option.group.${group}`) }));
}

/** A row in the player's words. Headstart names the rows a page lists by themselves; the rows of
 * the tracking mode and the aim mode have no words of their own. */
export function optionLabel(row: { id: string }): string {
  return t(`option.${row.id}.label` as Key);
}

/** What a row does, in the player's words. */
export function optionHelp(row: { id: string }): string {
  return t(`option.${row.id}.help` as Key);
}

/** The rows a page lists under each group. A row in a group no page lists, other than hidden, is
 * a programming error. */
export function rowsByGroup<T extends { id: string; group: OptionGroup }>(rows: T[]): Map<OptionGroup, T[]> {
  const by = new Map<OptionGroup, T[]>();
  for (const row of rows) {
    if (row.group !== "hidden" && !GROUPS.includes(row.group)) throw new Error(`${row.id} is in the group ${row.group}, which no page lists`);
    by.set(row.group, [...(by.get(row.group) ?? []), row]);
  }
  return by;
}

/** A lean in metres as the centimetres a page shows, to a tenth. */
export function leanCm(metres: number): number {
  return Math.round(metres * 1000) / 10;
}

/** Centimetres from a page as the metres Defaults.ini holds, to a millimetre. */
export function leanMetres(cm: number): number {
  return Math.round(cm * 10) / 1000;
}

export function trackingModes(): { mode: TrackingMode; label: string }[] {
  return [
    { mode: "both", label: t("option.tracking_mode.both") },
    { mode: "rotation", label: t("option.tracking_mode.rotation") },
    { mode: "position", label: t("option.tracking_mode.position") },
  ];
}

/** In the order the aim mode hotkey steps through them. */
export function aimModes(): { mode: AimMode; label: string; help: string }[] {
  return [
    { mode: "sightsLocked", label: t("option.aim_mode.sights_locked.label"), help: t("option.aim_mode.sights_locked.help") },
    { mode: "freeLookMarker", label: t("option.aim_mode.free_look_marker.label"), help: t("option.aim_mode.free_look_marker.help") },
    { mode: "trueFreeLook", label: t("option.aim_mode.true_free_look.label"), help: t("option.aim_mode.true_free_look.help") },
    { mode: "stockSights", label: t("option.aim_mode.stock_sights.label"), help: t("option.aim_mode.stock_sights.help") },
  ];
}

/**
 * The aim mode a backend reads from the three rows. StockSights wins over the other two, and
 * FreeLookMarker without TrueFreeLook is sights locked, so every set of values is a mode.
 */
export function aimModeOf(trueFreeLook: boolean, freeLookMarker: boolean, stockSights: boolean): AimMode {
  if (stockSights) return "stockSights";
  if (!trueFreeLook) return "sightsLocked";
  return freeLookMarker ? "freeLookMarker" : "trueFreeLook";
}

/** The three rows an aim mode is written as, in AIM_ROWS order. */
export function aimModeRows(mode: AimMode): [boolean, boolean, boolean] {
  switch (mode) {
    case "sightsLocked":
      return [false, false, false];
    case "freeLookMarker":
      return [true, true, false];
    case "trueFreeLook":
      return [true, false, false];
    case "stockSights":
      return [false, false, true];
  }
}

/** Null when both rows are false, which is no tracking mode. */
export function trackingModeOf(rotation: boolean, position: boolean): TrackingMode | null {
  if (rotation && position) return "both";
  if (rotation) return "rotation";
  if (position) return "position";
  return null;
}

export function bindingText(binding: Binding): string {
  return [...binding.modifiers, binding.key].join("+");
}

function hotkeysText(bindings: Binding[]): string {
  return bindings.length === 0 ? t("hotkey.none") : listText(bindings.map(bindingText), "disjunction");
}

function bool(value: Value | null, id: string): boolean {
  if (value?.kind !== "bool") throw new Error(`${id} has no true or false value`);
  return value.value;
}

/** A Defaults.ini row's built-in value, from the text the schema gives it. */
export function builtInValue(row: DefaultsRow): Value {
  switch (row.codec.kind) {
    case "bool":
      return { kind: "bool", value: row.builtIn === "true" };
    case "int":
      return { kind: "int", value: Number(row.builtIn) };
    case "float":
      return { kind: "float", value: Number(row.builtIn) };
    case "hotkeys":
      return {
        kind: "hotkeys",
        value: row.builtIn
          .split(",")
          .map((item) => item.trim().split("+"))
          .filter((parts) => parts[0] !== "")
          .map((parts) => ({ modifiers: parts.slice(0, -1), key: parts[parts.length - 1] })),
      };
    case "players":
      return {
        kind: "players",
        value: row.builtIn
          .split(",")
          .map((item) => item.trim())
          .filter((item) => item !== "")
          .map(Number),
      };
  }
}

/** What a game that takes this row from Defaults.ini uses: the file's value, else the built-in. */
export function defaultsValue(row: DefaultsRow): Value {
  return row.read?.state === "accepted" ? row.read.value : builtInValue(row);
}

/** The keys each in-game key's row holds. */
export function hotkeyRows(rows: DefaultsRow[]): { id: string; bindings: Binding[] }[] {
  return rows
    .filter((r) => r.codec.kind === "hotkeys")
    .flatMap((r) => {
      const value = defaultsValue(r);
      return value.kind === "hotkeys" ? [{ id: r.id, bindings: value.value }] : [];
    });
}

export function defaultsRow(rows: DefaultsRow[], id: string): DefaultsRow {
  const row = rows.find((r) => r.id === id);
  if (!row) throw new Error(`HeadStart's backend sent no ${id} row`);
  return row;
}

export function defaultsTrackingMode(rows: DefaultsRow[]): TrackingMode {
  const [r, p] = MODE_ROWS.map((id) => bool(defaultsValue(defaultsRow(rows, id)), id));
  const mode = trackingModeOf(r, p);
  if (mode) return mode;
  const [br, bp] = MODE_ROWS.map((id) => bool(builtInValue(defaultsRow(rows, id)), id));
  const builtIn = trackingModeOf(br, bp);
  if (!builtIn) throw new Error("the built-in tracking mode rows are both false");
  return builtIn;
}

export function defaultsAimMode(rows: DefaultsRow[]): AimMode {
  const [t, f, s] = AIM_ROWS.map((id) => bool(defaultsValue(defaultsRow(rows, id)), id));
  return aimModeOf(t, f, s);
}

/** Where one row of a game's file stands. */
type RowState =
  /** The file sets it. `value` is null for a hotkey naming a key code. */
  | { kind: "setHere"; text: string; value: Value | null }
  /** The file holds a value the backend refuses, so the backend takes the fallback. */
  | { kind: "invalid"; text: string; reason: Told; fallback: Fallback }
  /** Missing or `default`: the row takes the fallback. */
  | { kind: "follows"; fallback: Fallback };

export function rowState(row: GameOptionRow): RowState {
  switch (row.held.state) {
    case "set":
      return { kind: "setHere", text: row.held.text, value: row.value };
    case "invalid":
      return { kind: "invalid", text: row.held.text, reason: row.held.reason, fallback: row.fallback };
    case "missing":
    case "default":
      return { kind: "follows", fallback: row.fallback };
  }
}

/** The value the backend runs on. Null for a hotkey row set to a key code. */
export function gameValue(row: GameOptionRow): Value | null {
  return row.held.state === "set" ? row.value : row.fallback.value;
}

/** What a row that follows its fallback follows, `own` when the profile gives it a value. */
export function followsText(own: boolean): string {
  return own ? t("option.follows.game") : t("option.follows.defaults");
}

/** The button that hands a row this game sets back to what it follows. */
export function resetLabel(own: boolean): string {
  return own ? t("option.reset.game") : t("option.reset.defaults");
}

export function gameRow(options: GameOptions, id: string): GameOptionRow {
  const row = options.rows.find((r) => r.id === id);
  if (!row) throw new Error(`HeadStart's backend sent no ${id} row`);
  return row;
}

/**
 * The tracking mode the backend runs on. When both rows come out false it takes both from
 * their fallbacks, as the backend does.
 */
export function gameTrackingMode(options: GameOptions): TrackingMode {
  const rows = MODE_ROWS.map((id) => gameRow(options, id));
  const mode = trackingModeOf(bool(gameValue(rows[0]), ROTATION), bool(gameValue(rows[1]), POSITION));
  if (mode) return mode;
  const fallback = trackingModeOf(bool(rows[0].fallback.value, ROTATION), bool(rows[1].fallback.value, POSITION));
  if (!fallback) throw new Error("both tracking mode rows fall back to false");
  return fallback;
}

export function gameAimMode(options: GameOptions): AimMode {
  const [t, f, s] = AIM_ROWS.map((id) => bool(gameValue(gameRow(options, id)), id));
  return aimModeOf(t, f, s);
}

/** Whether the game's file sets any of these rows, rather than leaving all of them to fall back. */
export function anySetHere(options: GameOptions, ids: readonly string[]): boolean {
  return ids.some((id) => gameRow(options, id).held.state !== "missing" && gameRow(options, id).held.state !== "default");
}

export function useDefaultEdits(ids: readonly string[]): GameEdit[] {
  return ids.map((id) => ({ kind: "useDefault", id }));
}

/** The hotkeys the backend runs on in this game, with what each does. */
export function hotkeySummary(options: GameOptions): { id: string; keys: string; what: string }[] {
  const rows: [string, string][] = [
    ["ToggleKey", t("hotkey.does.ToggleKey")],
    ["CycleTrackingModeKey", t("hotkey.does.CycleTrackingModeKey")],
    ["YawModeKey", t("hotkey.does.YawModeKey")],
  ];
  if (options.ads) rows.push([AIM_MODE_KEY, t("hotkey.does.TrueFreeLookKey")]);
  if (options.firstPerson) rows.push([FIRST_PERSON_KEY, t("hotkey.does.FirstPersonKey")]);
  return rows.map(([id, what]) => {
    const row = gameRow(options, id);
    const value = gameValue(row);
    const keys =
      value?.kind === "hotkeys"
        ? hotkeysText(value.value)
        : row.held.state === "set"
          ? row.held.text
          : row.fallback.text;
    return { id, keys, what };
  });
}
