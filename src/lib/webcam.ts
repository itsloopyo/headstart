// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { t } from "./i18n";
import type { CameraInfo, Rect, WebcamSession } from "./ipc";

interface PreviewFrame {
  width: number;
  height: number;
  /** Camera frame pixels per preview pixel. */
  scale: number;
  luma: Uint8Array;
}

/** webcam_preview's reply: width and height as u32, scale as f32, little-endian, then the luma. */
export function parsePreview(buffer: ArrayBuffer): PreviewFrame | null {
  if (buffer.byteLength === 0) return null;
  const view = new DataView(buffer);
  const width = view.getUint32(0, true);
  const height = view.getUint32(4, true);
  const scale = view.getFloat32(8, true);
  const luma = new Uint8Array(buffer, 12);
  if (luma.length !== width * height) {
    throw new Error(`webcam preview holds ${luma.length} pixels for a ${width}x${height} frame`);
  }
  return { width, height, scale, luma };
}

/** Grey RGBA for a canvas, mirrored so the player sees themselves as in a mirror. */
export function mirroredRgba(frame: PreviewFrame, out: Uint8ClampedArray) {
  const { width, height, luma } = frame;
  for (let y = 0; y < height; y++) {
    for (let x = 0; x < width; x++) {
      const v = luma[y * width + (width - 1 - x)];
      const o = (y * width + x) * 4;
      out[o] = v;
      out[o + 1] = v;
      out[o + 2] = v;
      out[o + 3] = 255;
    }
  }
}

/** A box in camera frame pixels, as drawn over the mirrored preview of `width` preview pixels. */
export function mirroredBox(rect: Rect, scale: number, width: number) {
  return {
    x: width - rect.right / scale,
    y: rect.top / scale,
    w: (rect.right - rect.left) / scale,
    h: (rect.bottom - rect.top) / scale,
  };
}

/** What the strip says about the webcam's centre, which it takes once the head holds still, or
 * null when there is nothing to say. */
export function centreLine(session: WebcamSession | null): string | null {
  if (!session?.running) return null;
  if (session.recenter_missed !== null) return t("webcam.recenter_missed");
  if (!session.centred) return t("webcam.centre_prompt");
  return null;
}

export type SessionState = "off" | "stopped" | "no_picture" | "starting" | "looking" | "tracking";

/** What the session is doing. */
export function sessionState(session: WebcamSession | null): SessionState {
  if (!session) return "off";
  if (session.error) return "stopped";
  if (!session.running) return "off";
  if (session.no_picture_s !== null) return "no_picture";
  if (!session.tracker) return "starting";
  if (!session.tracker.tracking) return "looking";
  return "tracking";
}

/** What the session is doing, in a few words. */
export const sessionLabel = (session: WebcamSession | null): string => t(`webcam.session.${sessionState(session)}`);

/** What the bubble beside the rail's webcam picker says when there is a webcam to pick: the
 * chosen one is not plugged in, or none was chosen and there are several. Null with one camera
 * and none chosen, as Auto webcam and the Tracker page use that one, and with no camera at all. */
export function cameraChoiceLine(cameras: CameraInfo[], saved: string | null): string | null {
  if (cameras.length === 0 || cameras.some((c) => c.id === saved)) return null;
  if (saved !== null) return t("webcam.choice.unplugged");
  return cameras.length > 1 ? t("webcam.choice.several") : null;
}

/** Whether the window asks about the webcam now, may yet ask in this run, or does not ask. It
 * does not once the player turned the question off or a webcam has run since Headstart started.
 * It waits while the window is hidden, on the Tracker page, which has a camera picker of its own,
 * until the webcam's state is known, and while another tracker is sending. */
export type CameraAsk = "now" | "later" | "no";

export function cameraAsk(w: { wanted: boolean; shown: boolean; trackerPage: boolean; webcamKnown: boolean; webcamRan: boolean; trackerLive: boolean }): CameraAsk {
  if (!w.wanted || w.webcamRan) return "no";
  return w.shown && !w.trackerPage && w.webcamKnown && !w.trackerLive ? "now" : "later";
}

/** The webcam Auto webcam would start, as `auto_camera` in src-tauri/src/webcam.rs picks it: the
 * one chosen while it is plugged in, and the first listed when none was chosen. */
export type WebcamToUse = { is: "chosen" } | { is: "first"; name: string } | { is: "unplugged" } | { is: "none" };

export function webcamToUse(cameras: CameraInfo[], saved: string | null): WebcamToUse {
  if (cameras.length === 0) return { is: "none" };
  if (saved !== null) return cameras.some((c) => c.id === saved) ? { is: "chosen" } : { is: "unplugged" };
  return cameras.length === 1 ? { is: "chosen" } : { is: "first", name: cameras[0].name };
}

/** What the send-off says: what is left for the player to do before a game has head tracking.
 * `autoWebcam` is whether Auto webcam would start the webcam, which it does not while switched
 * off or while the webcam sends to another app. With Auto head tracking off, only a game started from
 * the Games page gets head tracking by itself. "Here" is the rail's webcam picker, which is on
 * screen for every line that says it. No line says whether a tracker is sending: with Auto head tracking
 * on, Headstart only listens for one while a game or the Tracker page needs it. */
export function sendOffLine(w: { autoInject: boolean; autoWebcam: boolean; webcamRunning: boolean; webcam: WebcamToUse }): string {
  const from = w.autoInject ? "auto" : "games";
  if (w.webcam.is === "none") return t("webcam.send_off.none");
  if (!w.autoWebcam && !w.webcamRunning) return t(`webcam.send_off.by_hand.${from}`);
  if (w.autoWebcam && w.webcam.is === "first") return t(`webcam.send_off.first.${from}`, { camera: w.webcam.name });
  if (w.autoWebcam && w.webcam.is === "unplugged") return t("webcam.send_off.unplugged");
  return t(`webcam.send_off.good.${from}`);
}
