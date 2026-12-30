// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { describe, expect, it } from "vitest";
import { cameraAsk, cameraChoiceLine, centreLine, mirroredBox, mirroredRgba, parsePreview, sendOffLine, sessionLabel, webcamToUse } from "./webcam";
import type { WebcamSession } from "./ipc";

function previewBytes(width: number, height: number, scale: number, luma: number[]) {
  const buffer = new ArrayBuffer(12 + luma.length);
  const view = new DataView(buffer);
  view.setUint32(0, width, true);
  view.setUint32(4, height, true);
  view.setFloat32(8, scale, true);
  new Uint8Array(buffer, 12).set(luma);
  return buffer;
}

describe("parsePreview", () => {
  it("reads the header and the pixels", () => {
    const p = parsePreview(previewBytes(3, 2, 4, [1, 2, 3, 4, 5, 6]));
    expect(p).not.toBeNull();
    expect(p!.width).toBe(3);
    expect(p!.height).toBe(2);
    expect(p!.scale).toBe(4);
    expect([...p!.luma]).toEqual([1, 2, 3, 4, 5, 6]);
  });

  it("is null before the first frame", () => {
    expect(parsePreview(new ArrayBuffer(0))).toBeNull();
  });

  it("throws when the pixel count does not match the size", () => {
    expect(() => parsePreview(previewBytes(3, 2, 1, [1, 2, 3]))).toThrow(/3 pixels for a 3x2 frame/);
  });
});

describe("mirroring", () => {
  it("flips each row of the picture", () => {
    const p = parsePreview(previewBytes(3, 1, 1, [10, 20, 30]))!;
    const out = new Uint8ClampedArray(12);
    mirroredRgba(p, out);
    expect([...out]).toEqual([30, 30, 30, 255, 20, 20, 20, 255, 10, 10, 10, 255]);
  });

  it("puts a box on the side the picture shows it", () => {
    // A box at the left of a 640 wide frame is at the right of a 160 wide mirrored preview.
    const box = mirroredBox({ left: 0, top: 40, right: 80, bottom: 120 }, 4, 160);
    expect(box).toEqual({ x: 140, y: 10, w: 20, h: 20 });
  });
});

describe("sessionLabel", () => {
  const session = (s: Partial<WebcamSession>): WebcamSession => ({
    running: true,
    camera: "Cam",
    format: null,
    exposure: null,
    focus: null,
    tracker: null,
    sender: null,
    centred: false,
    last_recenter: null,
    recenter_missed: null,
    no_picture_s: null,
    fov_deg: 72,
    fov_measured: false,
    camera_tilt: null,
    error: null,
    ...s,
  });
  const tracker = (tracking: boolean) => ({
    tracking,
    frame_width: 640,
    frame_height: 480,
    roi: null,
    localizer: null,
    localizer_score: 0,
    head: null,
    rate_hz: 30,
    pace_hz: 30,
    pose_ms: 5,
    localizer_ms: 10,
    latency_p50_ms: 20,
    latency_p95_ms: 30,
  });

  it("follows the session", () => {
    expect(sessionLabel(null)).toBe("Off");
    expect(sessionLabel(session({}))).toBe("Starting the camera");
    expect(sessionLabel(session({ no_picture_s: 3 }))).toBe("No picture");
    expect(sessionLabel(session({ tracker: tracker(true), no_picture_s: 3 }))).toBe("No picture");
    expect(sessionLabel(session({ tracker: tracker(false) }))).toBe("Looking for your head");
    expect(sessionLabel(session({ tracker: tracker(true) }))).toBe("Tracking");
    expect(sessionLabel(session({ running: false, error: "camera gone" }))).toBe("Stopped");
  });

  it("asks the player to look at the screen until the webcam has a centre, and says when a press missed", () => {
    expect(centreLine(session({}))).toBe("Look at the screen with your head level and hold still");
    expect(centreLine(session({ centred: true }))).toBeNull();
    expect(centreLine(session({ centred: true, recenter_missed: 9000 }))).toBe("Recenter missed: the webcam can't see your face");
    expect(centreLine(session({ running: false }))).toBeNull();
    expect(centreLine(null)).toBeNull();
  });
});

describe("cameraChoiceLine", () => {
  const c920 = { id: "usb#1", name: "Logitech C920" };
  const builtIn = { id: "usb#2", name: "Integrated Camera" };

  it("asks to pick a webcam when none was chosen and several are plugged in", () => {
    expect(cameraChoiceLine([c920, builtIn], null)).toBe("More than one webcam is plugged in. Pick the one to track with.");
  });

  it("says nothing about the only camera, which is used without a choice", () => {
    expect(cameraChoiceLine([c920], null)).toBeNull();
  });

  it("says Auto webcam will not start the chosen webcam when it is not found, with one camera or several", () => {
    const line = "HeadStart can't find the webcam you chose, so Auto webcam won't start it. Pick another here.";
    expect(cameraChoiceLine([c920, builtIn], "usb#9")).toBe(line);
    expect(cameraChoiceLine([c920], "usb#9")).toBe(line);
  });

  it("says nothing when the chosen webcam is plugged in", () => {
    expect(cameraChoiceLine([c920, builtIn], "usb#2")).toBeNull();
  });

  it("says nothing when no camera is plugged in", () => {
    expect(cameraChoiceLine([], null)).toBeNull();
    expect(cameraChoiceLine([], "usb#1")).toBeNull();
  });
});

describe("cameraAsk", () => {
  const asks = { wanted: true, shown: true, trackerPage: false, webcamKnown: true, webcamRan: false, trackerLive: false };

  it("asks now in a shown window off the Tracker page, once the webcam is known and no tracker sends", () => {
    expect(cameraAsk(asks)).toBe("now");
  });

  it("may ask later while the window is hidden, on the Tracker page, before the webcam is known, or while a tracker sends", () => {
    expect(cameraAsk({ ...asks, shown: false })).toBe("later");
    expect(cameraAsk({ ...asks, trackerPage: true })).toBe("later");
    expect(cameraAsk({ ...asks, webcamKnown: false })).toBe("later");
    expect(cameraAsk({ ...asks, trackerLive: true })).toBe("later");
  });

  it("does not ask once the question is turned off or a webcam ran, wherever the window is", () => {
    for (const where of [{}, { shown: false }, { trackerPage: true }, { webcamKnown: false }, { trackerLive: true }]) {
      expect(cameraAsk({ ...asks, ...where, wanted: false })).toBe("no");
      expect(cameraAsk({ ...asks, ...where, webcamRan: true })).toBe("no");
    }
  });
});

describe("webcamToUse", () => {
  const c920 = { id: "usb#1", name: "Logitech C920" };
  const builtIn = { id: "usb#2", name: "Integrated Camera" };

  it("is the chosen webcam while it is plugged in, and the only one plugged in when none was chosen", () => {
    expect(webcamToUse([c920, builtIn], "usb#2")).toEqual({ is: "chosen" });
    expect(webcamToUse([builtIn], "usb#2")).toEqual({ is: "chosen" });
    expect(webcamToUse([c920], null)).toEqual({ is: "chosen" });
  });

  it("is the first listed, by name, when none was chosen among several", () => {
    expect(webcamToUse([c920, builtIn], null)).toEqual({ is: "first", name: "Logitech C920" });
    expect(webcamToUse([builtIn, c920], null)).toEqual({ is: "first", name: "Integrated Camera" });
  });

  it("is unplugged when the chosen webcam is not among those found, and none when nothing is found", () => {
    expect(webcamToUse([c920, builtIn], "usb#9")).toEqual({ is: "unplugged" });
    expect(webcamToUse([c920], "usb#9")).toEqual({ is: "unplugged" });
    expect(webcamToUse([], null)).toEqual({ is: "none" });
    expect(webcamToUse([], "usb#1")).toEqual({ is: "none" });
  });
});

describe("sendOffLine", () => {
  const both = { autoInject: true, autoWebcam: true, webcamRunning: false, webcam: { is: "chosen" } as const };
  const first = { is: "first", name: "Logitech C920" } as const;
  const GOOD = "You're good to go. Start a supported game and have fun!";
  const BY_HAND = "Before you play, start the webcam on the Tracker page or your own tracker. Then start a supported game and have fun!";
  const FROM_GAMES = "a game from the Games page and have fun!";

  it("says to start a game and have fun when both switches are on and the webcam is settled", () => {
    expect(sendOffLine(both)).toBe(GOOD);
    expect(sendOffLine({ ...both, webcamRunning: true })).toBe(GOOD);
  });

  it("says to start the game from the Games page when Auto head tracking is off", () => {
    expect(sendOffLine({ ...both, autoInject: false })).toBe(`You're good to go. Start ${FROM_GAMES}`);
  });

  it("says to start the webcam or a tracker first when Auto webcam will not, whichever webcam is plugged in", () => {
    for (const webcam of [{ is: "chosen" }, first, { is: "unplugged" }] as const) {
      expect(sendOffLine({ ...both, autoWebcam: false, webcam })).toBe(BY_HAND);
    }
    expect(sendOffLine({ ...both, autoInject: false, autoWebcam: false })).toBe(
      `Before you play, start the webcam on the Tracker page or your own tracker. Then start ${FROM_GAMES}`,
    );
  });

  it("does not say to start a webcam that is running", () => {
    for (const webcam of [{ is: "chosen" }, first, { is: "unplugged" }] as const) {
      expect(sendOffLine({ ...both, autoWebcam: false, webcamRunning: true, webcam })).toBe(GOOD);
    }
  });

  it("names the webcam Auto webcam will use when none was picked among several", () => {
    const line = "Auto webcam will use Logitech C920 unless you pick another here.";
    expect(sendOffLine({ ...both, webcam: first })).toBe(`${line} Start a supported game and have fun!`);
    expect(sendOffLine({ ...both, webcamRunning: true, webcam: first })).toBe(`${line} Start a supported game and have fun!`);
    expect(sendOffLine({ ...both, autoInject: false, webcam: first })).toBe(`${line} Start ${FROM_GAMES}`);
  });

  it("says only what to fix when Auto webcam can't start the chosen webcam, or no webcam is found", () => {
    for (const autoInject of [true, false]) {
      expect(sendOffLine({ ...both, autoInject, webcam: { is: "unplugged" } })).toBe("Auto webcam can't start the webcam you chose. Plug it in or pick another here.");
      for (const autoWebcam of [true, false]) {
        expect(sendOffLine({ ...both, autoInject, autoWebcam, webcam: { is: "none" } })).toBe(
          "HeadStart can't find a webcam. Plug one in, or track with your phone or another tracker.",
        );
      }
    }
  });

  it("keeps every line to two sentences", () => {
    for (const autoInject of [true, false])
      for (const autoWebcam of [true, false])
        for (const webcamRunning of [true, false])
          for (const webcam of [{ is: "chosen" }, first, { is: "unplugged" }, { is: "none" }] as const) {
            const line = sendOffLine({ autoInject, autoWebcam, webcamRunning, webcam });
            expect(line.match(/[.!](?= |$)/g)!.length, line).toBe(2);
          }
  });
});
