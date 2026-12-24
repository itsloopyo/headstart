// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { t, type Key } from "./i18n";
import type { Binding } from "./ipc";
import { bindingText } from "./options";

/** Reads the text of a key of HeadStart's own, the in-game keys' list syntax ("Home, Ctrl+Shift+R"). */
export function parseKeyText(text: string): Binding[] {
  return text
    .split(",")
    .map((item) => item.trim())
    .filter((item) => item !== "")
    .map((item) => {
      const parts = item.split("+").map((p) => p.trim());
      return { modifiers: parts.slice(0, -1), key: parts[parts.length - 1] };
    });
}

/** The text settings.toml holds for a list of bindings. */
export function keyText(bindings: Binding[]): string {
  return bindings.map(bindingText).join(", ");
}

/**
 * Whether a binding whose key just went down fires with `held` modifiers, core's BindingFires
 * (key_binding_registration.h), as the recenter key poll reads it: a bare key fires unless Ctrl
 * and Shift are both held, and a chord fires while every modifier it names is held.
 */
export function fires(binding: string[], held: string[]): boolean {
  if (binding.length === 0) return !(held.includes("Ctrl") && held.includes("Shift"));
  return binding.every((m) => held.includes(m));
}

/** Whether one press can fire both: the same key, and either one's modifiers fire the other. */
export function clashes(a: Binding, b: Binding): boolean {
  return a.key === b.key && (fires(a.modifiers, b.modifiers) || fires(b.modifiers, a.modifiers));
}

/** What the clash warning says of each in-game key row, by where the key is set: every canonical
 * hotkey row. */
const CLASH: Record<string, { defaults: Key; game: Key }> = {
  ToggleKey: { defaults: "recenter.clash.defaults.ToggleKey", game: "recenter.clash.game.ToggleKey" },
  CycleTrackingModeKey: { defaults: "recenter.clash.defaults.CycleTrackingModeKey", game: "recenter.clash.game.CycleTrackingModeKey" },
  YawModeKey: { defaults: "recenter.clash.defaults.YawModeKey", game: "recenter.clash.game.YawModeKey" },
  TrueFreeLookKey: { defaults: "recenter.clash.defaults.TrueFreeLookKey", game: "recenter.clash.game.TrueFreeLookKey" },
  FirstPersonKey: { defaults: "recenter.clash.defaults.FirstPersonKey", game: "recenter.clash.game.FirstPersonKey" },
};

/** A key row one of HeadStart's own keys clashes with: the row's id and its binding that clashes. */
interface Clash {
  id: string;
  binding: Binding;
}

/** The first row whose keys a press of one of `own` also fires. */
export function findClash(own: Binding[], rows: { id: string; bindings: Binding[] }[]): Clash | null {
  for (const row of rows) {
    const binding = row.bindings.find((b) => own.some((o) => clashes(o, b)));
    if (binding) return { id: row.id, binding };
  }
  return null;
}

/** The warning of a key in Defaults.ini, or one a game sets itself, that fires with the recenter key. */
export function clashText(clash: Clash, where: "defaults" | "game"): string {
  const keys = CLASH[clash.id];
  if (!keys) throw new Error(`no words for what ${clash.id} does`);
  return t(keys[where], { key: bindingText(clash.binding) });
}
