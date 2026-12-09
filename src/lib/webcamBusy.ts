// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { useSyncExternalStore } from "react";

// One webcam action at a time across the window: the rail's Start and Stop, the Tracker page's
// card and settings, and the rail's camera picker. Two starts at once would each end the other's
// session, and a pick saved while a start is out is not the camera the start opens.
let busy = false;
const listeners = new Set<() => void>();

export function setWebcamBusy(on: boolean) {
  busy = on;
  for (const l of listeners) l();
}

function subscribe(l: () => void) {
  listeners.add(l);
  return () => listeners.delete(l);
}

export function useWebcamBusy(): boolean {
  return useSyncExternalStore(subscribe, () => busy);
}
