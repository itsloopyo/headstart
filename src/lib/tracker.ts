// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { t } from "./i18n";
import type { GameRow, PortError, ReceiverState, TrackerView } from "./ipc";

const PORT_STATE = { in_use: "port_in_use", refused: "port_refused", other: "port_failed" } as const;

function trackerState(tracker: TrackerView, webcam: boolean) {
  if (tracker.stopped) return "stopped";
  if (tracker.idle) return "idle";
  if (tracker.error) return PORT_STATE[tracker.error.kind];
  if (tracker.state?.live) return webcam ? "webcam_live" : "tracker_live";
  return webcam ? "waiting_webcam" : "waiting_tracker";
}

/** The tracker's state in a few words, as the title bar's pill and the tray icon give it. */
export const trackerLabel = (tracker: TrackerView, webcam: boolean): string => t(`tracker.state.${trackerState(tracker, webcam)}`);

/** Whether anything reaches the port trackers send to, under that port in the rail. `webcam`: the
 * webcam feeds HeadStart. */
export const listenLabel = (tracker: TrackerView, webcam: boolean): string =>
  trackerState(tracker, webcam) === "idle" ? t("connection.players.idle") : trackerLabel(tracker, webcam);

function portProblem({ kind, who, owner, port }: PortError): string {
  if (kind === "other") return t("port.other", { port: String(port) });
  return t(`port.${kind}.${who}`, { port: String(port), pid: String(owner?.pid), exe: String(owner?.exe) });
}

/**
 * A port error in a sentence or two. The advice is for where it shows: "here" is the Tracker
 * page, where the port is changed and Try again is, "warning" is the one across the other pages,
 * which has Try again and points at the rail's port, and "elsewhere" points to the Tracker page.
 */
export function portErrorText(error: PortError, where: "here" | "warning" | "elsewhere"): string {
  const first = portProblem(error);
  if (error.advice === "none") return first;
  return t("text.sentences", { first, second: t(`port.advice.${error.advice}.${where}`, where === "warning" ? { input: t("railctl.input.label") } : {}) });
}

/** A game with a head tracking mod of its own has the port, and no game of HeadStart's needs it:
 * that game tracks as it should, so the player has nothing to put right. */
export function heldByAnotherMod(error: PortError, games: GameRow[]): boolean {
  const holder = games.find((g) => g.pid === error.owner?.pid);
  return holder !== undefined && (holder.installed_mod !== null || holder.info !== null) && !games.some((g) => g.backend_loaded);
}

/** A sender's address without its port, which changes from run to run; this PC's own is named. */
export function senderName(source: string): string {
  const colon = source.lastIndexOf(":");
  if (colon < 0) throw new Error(`the tracker reported a sender with no port: ${source}`);
  const host = source.slice(0, colon).replace(/^\[(.*)\]$/, "$1");
  return host === "127.0.0.1" || host === "::1" ? t("tracker.sender.this_pc", { address: host }) : host;
}

/**
 * What reaches the tracker port, for the Tracker page. `rate` is packets a second since the
 * page's last count, null until it has counted twice.
 */
export function arrivalText(state: ReceiverState, rate: number | null): string {
  if (state.packets === 0) return t("tracker.arrival.none");
  if (state.source === null) throw new Error(`the tracker counted ${state.packets} packets with no sender`);
  const sender = senderName(state.source);
  const count = rate === null ? null : Math.round(rate);
  if (count) return t("tracker.arrival.rate", { count, sender });
  if (!state.live) return t("tracker.arrival.stopped", { sender });
  return t(count === null ? "tracker.arrival.receiving" : "tracker.arrival.under_one", { sender });
}
