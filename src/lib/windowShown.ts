// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { useSyncExternalStore } from "react";
import { getCurrentWindow } from "@tauri-apps/api/window";
import { problemOf, type Told } from "./i18n";

/**
 * Whether Headstart's window is on screen: visible (not in the tray) and not minimised. Read from
 * the window itself whenever it is resized, gains or loses the focus, or the page's visibility
 * changes, and every second besides: hiding the window to the tray sends none of those in time.
 */
type State = { shown: boolean; error: Told | null };

/** How often the window is asked again with no event. */
const RECHECK_MS = 1000;

let state: State = { shown: true, error: null };
/** Why the window's events could not be heard; it stays, as they stay unheard. */
let listenError: Told | null = null;
const listeners = new Set<() => void>();
let started = false;
/** The latest check's number: an older one that answers later is dropped. */
let latest = 0;
let recheck: ReturnType<typeof setInterval> | null = null;
/** Checks not yet answered: the timer waits for them, so a slow answer is not always replaced. */
let pending = 0;
let onVisibility: (() => void) | null = null;

function set(shown: boolean, checkError: Told | null) {
  const next = { shown, error: listenError ?? checkError };
  if (next.shown === state.shown && next.error === state.error) return;
  state = next;
  listeners.forEach((l) => l());
}

async function check() {
  const n = ++latest;
  const pageVisible = document.visibilityState === "visible";
  const w = getCurrentWindow();
  pending++;
  try {
    const [minimized, visible] = await Promise.all([w.isMinimized(), w.isVisible()]);
    if (n === latest) set(visible && !minimized && pageVisible, null);
  } catch (e) {
    // The pose and the webcam keep updating, as for a window on screen; the rail says why.
    if (n === latest) set(true, problemOf(e));
  } finally {
    pending--;
  }
}

function start() {
  if (started) return;
  started = true;
  const w = getCurrentWindow();
  const again = () => void check();
  onVisibility = again;
  document.addEventListener("visibilitychange", again);
  recheck = setInterval(() => {
    if (pending === 0) again();
  }, RECHECK_MS);
  Promise.all([w.onResized(again), w.onFocusChanged(again)]).then(again, (e) => {
    listenError = problemOf(e);
    again();
  });
}

function subscribe(listener: () => void) {
  start();
  listeners.add(listener);
  return () => {
    listeners.delete(listener);
  };
}

export function useWindowShown(): State {
  return useSyncExternalStore(subscribe, () => state);
}

/** For tests: forgets the window's state, listeners and timers. */
export function resetWindowShown() {
  state = { shown: true, error: null };
  listenError = null;
  listeners.clear();
  started = false;
  // Not set back to 0, so a check still waiting from before cannot pass for a newer one.
  latest++;
  pending = 0;
  if (recheck !== null) clearInterval(recheck);
  recheck = null;
  if (onVisibility) document.removeEventListener("visibilitychange", onVisibility);
  onVisibility = null;
}
