// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { useSyncExternalStore } from "react";
import { problemOf, type Told } from "./i18n";
import { ipc, type SettingsEdit, type SettingsFailure, type SettingsState, type SettingsView } from "./ipc";

/** Headstart's settings as the page last heard them, shared by every component that shows one. */
interface Store {
  state: SettingsState | null;
  /** Why a change was refused because settings.toml was edited by hand, until it is loaded. */
  changedOutside: Told | null;
}

let store: Store = { state: null, changedOutside: null };
const listeners = new Set<() => void>();

function publish(next: Partial<Store>) {
  store = { ...store, ...next };
  listeners.forEach((l) => l());
}

function subscribe(l: () => void) {
  listeners.add(l);
  return () => listeners.delete(l);
}

export function useSettings(): Store {
  return useSyncExternalStore(subscribe, () => store);
}

export async function loadSettings(): Promise<void> {
  publish({ state: await ipc.settingsState() });
}

function isFailure(e: unknown): e is SettingsFailure {
  return typeof e === "object" && e !== null && "changed_outside" in e && "message" in e;
}

/** Changes go one at a time, in the order they were made, so a Reset pressed while an
 * edit is on its way lands after it. */
let queue: Promise<unknown> = Promise.resolve();

/** Makes one change. Rejects with the reason, a Told; a refusal because the file was
 * edited by hand also raises the page's notice. After any failure the settings are asked
 * for again, since part of a change (the write) may have gone through. */
export function changeSetting(edit: SettingsEdit): Promise<SettingsView> {
  const run = queue.then(async () => {
    try {
      const view = await ipc.changeSettings(edit);
      publish({ state: { state: "ready", view } });
      return view;
    } catch (e) {
      if (isFailure(e) && e.changed_outside) publish({ changedOutside: e.message });
      await ipc.settingsState().then(
        (state) => publish({ state }),
        () => undefined,
      );
      throw isFailure(e) ? e.message : problemOf(e);
    }
  });
  queue = run.catch(() => undefined);
  return run;
}

/** Loads settings.toml again: Try again on the error screen, and Load it after a hand edit. */
export async function reloadSettings(): Promise<void> {
  publish({ state: await ipc.reloadSettings(), changedOutside: null });
}

export async function startWithDefaults(): Promise<void> {
  publish({ state: await ipc.settingsStartWithDefaults(), changedOutside: null });
}

/** For tests. */
export function resetSettingsStore() {
  store = { state: null, changedOutside: null };
  queue = Promise.resolve();
}
