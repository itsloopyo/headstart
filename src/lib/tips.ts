// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { useSyncExternalStore } from "react";
import { onWindows } from "./system";

/** The bubbles the first time Headstart opens, in the order they show. VR is on Windows alone. */
const TOUR = ["inject", "webcam", "stereo", "vr", "recenter", "udp", "games"] as const;
export type Tip = (typeof TOUR)[number];

/** Kept in the window's own storage rather than settings.toml: a tip seen again costs nothing,
 * and a new settings key would need a settings version an older installed Headstart refuses.
 * Each key marks its own bubbles read, so a player who read the older bubbles still sees the ones
 * added after. */
export const TIPS_READ = "auto-tips-read";
export const STEREO_TIP_READ = "stereo-tip-read";
export const VR_TIP_READ = "vr-tip-read";
export const TRACKER_TIPS_READ = "tracker-tips-read";
export const GAMES_TIP_READ = "games-tip-read";
const READ_BY: Record<Tip, string> = { inject: TIPS_READ, webcam: TIPS_READ, stereo: STEREO_TIP_READ, vr: VR_TIP_READ, recenter: TRACKER_TIPS_READ, udp: TRACKER_TIPS_READ, games: GAMES_TIP_READ };
/** Marks the send-off read: the bubble after the tour and the webcam question that says what is
 * left to do before playing. */
export const SEND_OFF_READ = "send-off-read";

interface Tour {
  /** The bubbles this player is shown, the ones not read when the window opened. */
  shown: Tip[];
  /** Where in `shown` the player is; past the end once all are read. */
  at: number;
  /** The send-off is still to be read. */
  sendOff: boolean;
}

let tour: Tour | null = null;
const listeners = new Set<() => void>();
const subscribe = (f: () => void) => {
  listeners.add(f);
  return () => listeners.delete(f);
};
const read = () => {
  tour ??= { shown: TOUR.filter((t) => !localStorage.getItem(READ_BY[t]) && (t !== "vr" || onWindows())), at: 0, sendOff: !localStorage.getItem(SEND_OFF_READ) };
  return tour;
};
const go = (next: Tour) => {
  tour = next;
  for (const f of listeners) f();
};
const markRead = (tips: readonly Tip[]) => {
  for (const t of tips) localStorage.setItem(READ_BY[t], "1");
};

/** Starts the tour again from what the window's storage says, for tests. */
export function resetTips() {
  tour = null;
}

export interface TipState {
  /** The bubble showing, null once the player has read them all. */
  tip: Tip | null;
  /** Its place among the bubbles this player is shown, from 1. */
  step: number;
  count: number;
  next: () => void;
  skip: () => void;
  /** The send-off is owed: every bubble is read, or skipped, and it is not. */
  sendOff: boolean;
  readSendOff: () => void;
}

/** The first-start bubble showing now, shared by every part of the window that shows one. */
export function useTip(): TipState {
  const t = useSyncExternalStore(subscribe, read);
  const tip = t.shown[t.at] ?? null;
  return {
    tip,
    step: t.at + 1,
    count: t.shown.length,
    next: () => {
      if (tip === null) return;
      // A key is set once the last of its bubbles is passed, so a window closed part way shows
      // every bubble under a key whose last bubble was not passed again.
      const after = TOUR.slice(TOUR.indexOf(tip) + 1);
      if (!after.some((a) => READ_BY[a] === READ_BY[tip])) markRead([tip]);
      go({ ...t, at: t.at + 1 });
    },
    skip: () => {
      markRead(t.shown);
      go({ ...t, at: t.shown.length });
    },
    sendOff: tip === null && t.sendOff,
    readSendOff: () => {
      localStorage.setItem(SEND_OFF_READ, "1");
      go({ ...t, sendOff: false });
    },
  };
}
