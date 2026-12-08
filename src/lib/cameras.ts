// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { useSyncExternalStore } from "react";
import { problemOf, type Told } from "./i18n";
import { ipc, type CameraInfo } from "./ipc";

/** The cameras plugged in, as the window last listed them. The rail's picker and the Tracker
 * page's share one list, so the two never offer different cameras. */
interface Store {
  cameras: CameraInfo[] | null;
  error: Told | null;
}

const NOT_LISTED: Store = { cameras: null, error: null };
let store = NOT_LISTED;
/** Counts listings asked for: only the last one counts, as an earlier one may answer after it. */
let asked = 0;
/** The last listing asked for has not answered yet. */
let listing = false;
const listeners = new Set<() => void>();

function list(fresh: boolean) {
  const mine = ++asked;
  listing = true;
  const publish = (next: Store) => {
    if (mine !== asked) return;
    store = next;
    listeners.forEach((l) => l());
  };
  const answer = (next: Store) => {
    if (mine === asked) listing = false;
    publish(next);
  };
  if (fresh && store.error !== null) publish({ cameras: store.cameras, error: null });
  ipc.webcamCameras().then(
    (cameras) => answer({ cameras, error: null }),
    (e) => answer({ cameras: store.cameras, error: problemOf(e) }),
  );
}

/** Lists the cameras again. The last listing's error goes at once, so asking again after one
 * shows. */
export function listCameras() {
  list(true);
}

/** Lists the cameras again for a caller on a timer. The last listing's error stays up until
 * this one answers, so it does not blink, and nothing is asked while a listing is still out:
 * a newer listing drops the one before it, so a slow one asked again on every tick would
 * never answer. */
export function relistCameras() {
  if (!listing) list(false);
}

function subscribe(l: () => void) {
  if (listeners.size === 0) window.addEventListener("focus", listCameras);
  listeners.add(l);
  listCameras();
  return () => {
    listeners.delete(l);
    if (listeners.size > 0) return;
    window.removeEventListener("focus", listCameras);
    asked++;
    listing = false;
    store = NOT_LISTED;
  };
}

/** Lists the cameras when a picker first shows and again each time the window comes to the
 * front, since one may have been plugged in or pulled out while it was behind. */
export function useCameras(): Store {
  return useSyncExternalStore(subscribe, () => store);
}
