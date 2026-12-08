// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { useSyncExternalStore } from "react";
import { problemOf, type Told } from "./i18n";
import { ipc, type DefaultsState } from "./ipc";

/** Defaults.ini as the window last read or wrote it, shared by the Settings page and the rail's
 * recenter key, which needs its key names and checks its keys for a clash. */
interface Store {
  state: DefaultsState | null;
  error: Told | null;
}

let store: Store = { state: null, error: null };
/** Counts reads asked for and states published, so a read that comes back after a newer one,
 * or after a write, is dropped. */
let version = 0;
const listeners = new Set<() => void>();

function publish(next: Store) {
  store = next;
  listeners.forEach((l) => l());
}

function subscribe(l: () => void) {
  listeners.add(l);
  return () => listeners.delete(l);
}

export function useDefaults(): Store {
  return useSyncExternalStore(subscribe, () => store);
}

/** Reads Defaults.ini again, as the rail does when it first shows and whenever the window comes
 * back to the front, since the file may have been edited by hand meanwhile. */
export function loadDefaults() {
  const asked = ++version;
  ipc.defaultsState().then(
    (state) => asked === version && publish({ state, error: null }),
    (e) => asked === version && publish({ state: store.state, error: problemOf(e) }),
  );
}

/** What the Settings page's own read or write of Defaults.ini found. */
export function publishDefaults(state: DefaultsState) {
  version++;
  publish({ state, error: null });
}

/** For tests. */
export function resetDefaultsStore() {
  store = { state: null, error: null };
  version = 0;
}
