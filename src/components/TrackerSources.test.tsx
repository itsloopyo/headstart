// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// @vitest-environment jsdom
import { StrictMode, act } from "react";
import { evenResponse, evenView } from "@/lib/testResponse";
import { createRoot, type Root } from "react-dom/client";
import jsQR from "jsqr";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import type { TrackerView, WebcamView } from "@/lib/ipc";

const ipcMock = vi.hoisted(() => ({
  holdTrackerPort: vi.fn(),
  lanAddress: vi.fn(),
  firewallState: vi.fn(),
  allowThroughFirewall: vi.fn(),
  webcamCameras: vi.fn(),
  startWebcam: vi.fn(),
  webcamPreview: vi.fn(),
  retryTracker: vi.fn(),
  webcamState: vi.fn(),
  openHeadcamSite: vi.fn(),
  setUpSharedCamera: vi.fn(),
  webcamResponse: vi.fn(),
  responsePoses: vi.fn(),
}));
vi.mock("@/lib/ipc", () => ({ ipc: ipcMock }));
const windowState = vi.hoisted(() => ({ shown: true, error: null as string | null }));
vi.mock("@/lib/windowShown", () => ({ useWindowShown: () => ({ ...windowState }) }));
vi.mock("@/lib/settings", () => ({ changeSetting: vi.fn(), useSettings: () => ({ state: null }) }));

import { changeSetting } from "@/lib/settings";

import { TrackerSources } from "./TrackerSources";

(globalThis as { IS_REACT_ACT_ENVIRONMENT?: boolean }).IS_REACT_ACT_ENVIRONMENT = true;

let container: HTMLDivElement;
let root: Root;
const onWebcam = vi.fn();

beforeEach(() => {
  vi.useFakeTimers({ toFake: ["setInterval", "clearInterval", "setTimeout", "clearTimeout", "performance", "Date"] });
  container = document.createElement("div");
  document.body.appendChild(container);
  root = createRoot(container);
  for (const f of Object.values(ipcMock)) f.mockReset();
  onWebcam.mockReset();
  ipcMock.holdTrackerPort.mockResolvedValue(undefined);
  ipcMock.lanAddress.mockResolvedValue("192.168.1.2");
  ipcMock.firewallState.mockResolvedValue({ state: "open" });
  ipcMock.webcamCameras.mockResolvedValue([{ id: "cam1", name: "Cam" }]);
  // No frame yet: the preview asks and draws nothing.
  ipcMock.webcamPreview.mockResolvedValue(new ArrayBuffer(0));
  ipcMock.webcamResponse.mockResolvedValue(evenView());
  ipcMock.responsePoses.mockResolvedValue(null);
  windowState.shown = true;
});

afterEach(() => {
  act(() => root.unmount());
  container.remove();
  vi.useRealTimers();
});

const tracker = (packets: number, port = 4242): TrackerView => ({
  port,
  error: null,
  stopped: false,
  for_page: true,
  idle: false,
  state: { port, pose: null, packets, live: packets > 0, recenters: 0, short_datagrams: 0, source: packets > 0 ? "192.168.1.40:50122" : null, forward_ports: [] },
  players: [],
  smoothing_error: null,
});

async function show(
  t: TrackerView | null,
  webcam: WebcamView | null = null,
  onTracking: (on: boolean) => Promise<void> = async () => undefined,
  onPort: (port: number) => Promise<void> = async () => undefined,
) {
  await act(async () =>
    root.render(
      // As in development, every effect runs twice on mount.
      <StrictMode>
        <TrackerSources
          tracker={t}
          portSet={false}
          smoothing={{ players: [], amount: 0.15, set: { players: false, amount: false } }}
          trackerResponse={false}
          onPort={onPort}
          onResetPort={async () => undefined}
          onTracking={onTracking}
          webcam={webcam}
          onWebcam={(view) => onWebcam(view)}
        />
      </StrictMode>,
    ),
  );
}

const arrival = () => container.querySelector('#connection-title')!.closest("section")!.querySelector('[role="status"]')!.textContent;

async function wait(ms: number) {
  await act(async () => void vi.advanceTimersByTime(ms));
}

describe("the Tracker page", () => {
  it("asks for the port every 2 seconds while it shows and stops when it goes", async () => {
    await show(tracker(0));
    // Twice on mount, as StrictMode runs the effect twice.
    expect(ipcMock.holdTrackerPort).toHaveBeenCalledTimes(2);
    await wait(4000);
    expect(ipcMock.holdTrackerPort).toHaveBeenCalledTimes(4);
    act(() => root.unmount());
    root = createRoot(container);
    await wait(4000);
    expect(ipcMock.holdTrackerPort).toHaveBeenCalledTimes(4);
  });

  it("does not ask for the port while the window is hidden", async () => {
    windowState.shown = false;
    await show(tracker(0));
    await wait(4000);
    expect(ipcMock.holdTrackerPort).not.toHaveBeenCalled();
  });

  it("says when it cannot keep the port open, and clears it once it can", async () => {
    ipcMock.holdTrackerPort.mockRejectedValue("HeadStart's settings could not be read.");
    await show(tracker(0));
    expect(container.textContent).toContain("HeadStart could not keep the tracker port open for this page.HeadStart's settings could not be read.");
    ipcMock.holdTrackerPort.mockResolvedValue(undefined);
    await wait(2000);
    expect(container.textContent).not.toContain("could not keep the tracker port open");
  });

  it("counts the packets a second from what arrived between two counts", async () => {
    await show(tracker(0));
    expect(arrival()).toBe("Nothing has arrived yet.");
    await show(tracker(100));
    expect(arrival()).toBe("Receiving packets from 192.168.1.40.");
    await wait(1000);
    await show(tracker(130));
    await wait(1000);
    expect(arrival()).toBe("Receiving 30 packets a second from 192.168.1.40.");
    await show({ ...tracker(130), state: { ...tracker(130).state!, live: false } });
    await wait(1000);
    expect(arrival()).toBe("Nothing is arriving now; the last packets came from 192.168.1.40.");
  });

  it("takes no rate from two counts a moment apart, as an effect run twice gives", async () => {
    await show(tracker(100));
    expect(arrival()).toBe("Receiving packets from 192.168.1.40.");
    await show(tracker(100));
    await wait(1000);
    await show(tracker(130));
    await wait(1000);
    expect(arrival()).toBe("Receiving 30 packets a second from 192.168.1.40.");
  });

  it("takes no rate from the packets that came while the window was off screen", async () => {
    await show(tracker(100));
    await show(tracker(100));
    await wait(1000);
    await show(tracker(130));
    await wait(1000);
    expect(arrival()).toBe("Receiving 30 packets a second from 192.168.1.40.");
    // Off screen nothing asks for the tracker's state, so the page keeps the one it had.
    await wait(5000);
    await show(tracker(280));
    await wait(1000);
    expect(arrival()).toBe("Receiving packets from 192.168.1.40.");
    await show(tracker(310));
    await wait(1000);
    expect(arrival()).toBe("Receiving 30 packets a second from 192.168.1.40.");
  });

  it("starts the count again when the port reopens on another port or the same one", async () => {
    await show(tracker(500));
    await show(tracker(500));
    await wait(1000);
    await show(tracker(20, 5000));
    await wait(1000);
    expect(arrival()).toBe("Receiving packets from 192.168.1.40.");
    await show(tracker(20, 5000));
    await wait(1000);
    await show(tracker(5, 5000));
    await wait(1000);
    expect(arrival()).toBe("Receiving packets from 192.168.1.40.");
  });

  it("says Auto head tracking opened the port for this page", async () => {
    await show(tracker(0));
    expect(container.textContent).toContain("Auto head tracking has UDP port 4242 open because you're on this page");
    await show({ ...tracker(0), for_page: false });
    expect(container.textContent).not.toContain("Auto head tracking has UDP port");
    await show({ ...tracker(0), error: { port: 4242, kind: "in_use", owner: null, who: "unknown", advice: "close_or_change", detail: "os error 10048" } });
    expect(container.textContent).not.toContain("Auto head tracking has UDP port");
  });

  it("copies this PC's address and says so, or says why it could not", async () => {
    const writeText = vi.fn().mockResolvedValue(undefined);
    Object.defineProperty(navigator, "clipboard", { value: { writeText }, configurable: true });
    await show(tracker(0));
    const copy = () => [...container.querySelectorAll("button")].find((b) => b.textContent === "Copy address" || b.textContent === "Copied")!;
    expect(container.querySelectorAll("code")[0].textContent).toBe("192.168.1.2");
    await act(async () => copy().click());
    try {
      expect(writeText).toHaveBeenCalledWith("192.168.1.2");
      expect(copy().textContent).toBe("Copied");
      await wait(1500);
      await act(async () => copy().click());
      await wait(1500);
      expect(copy().textContent).toBe("Copied");
      await wait(500);
      expect(copy().textContent).toBe("Copy address");
      writeText.mockRejectedValueOnce("NotAllowedError");
      await act(async () => copy().click());
      expect(container.textContent).toContain("HeadStart could not copy the address.NotAllowedError");
      await act(async () => copy().click());
      expect(container.textContent).not.toContain("HeadStart could not copy the address");
    } finally {
      Reflect.deleteProperty(navigator, "clipboard");
    }
  });

  it("changes the port from the OpenTrack card, outside Advanced settings", async () => {
    const onPort = vi.fn(async () => undefined);
    await show(tracker(0), null, undefined, onPort);
    const input = container.querySelector<HTMLInputElement>("#opentrack-port")!;
    expect(advanced().contains(input)).toBe(false);
    expect(input.value).toBe("4242");
    const type = async (text: string) => {
      await act(async () => {
        Object.getOwnPropertyDescriptor(HTMLInputElement.prototype, "value")!.set!.call(input, text);
        input.dispatchEvent(new Event("input", { bubbles: true }));
      });
      await act(async () => input.form!.dispatchEvent(new Event("submit", { bubbles: true, cancelable: true })));
    };
    await type("70000");
    expect(container.querySelector("#opentrack-port-error")!.textContent).toBe("Use a port from 1 to 65528. Players two to eight use the seven ports after it");
    expect(onPort).not.toHaveBeenCalled();
    await type("5000");
    expect(onPort).toHaveBeenCalledWith(5000);
    expect(container.querySelector("#opentrack-port-error")).toBeNull();
    // Saved, so what was typed is done with: the field shows the port Headstart has.
    expect(input.value).toBe("4242");
    await show(tracker(0, 5000), null, undefined, onPort);
    expect(input.value).toBe("5000");
    expect(container.textContent).toContain("send to 127.0.0.1 on port 5000");
  });

  it("drops what was typed in one port field when the other changes the port", async () => {
    await show(tracker(0));
    const other = container.querySelector<HTMLInputElement>("#tracker-port")!;
    await act(async () => {
      Object.getOwnPropertyDescriptor(HTMLInputElement.prototype, "value")!.set!.call(other, "99999");
      other.dispatchEvent(new Event("input", { bubbles: true }));
    });
    await act(async () => other.form!.dispatchEvent(new Event("submit", { bubbles: true, cancelable: true })));
    expect(container.querySelector("#tracker-port-error")).not.toBeNull();
    await show(tracker(0, 5000));
    expect(other.value).toBe("5000");
    expect(container.querySelector("#tracker-port-error")).toBeNull();
    expect(container.querySelector<HTMLInputElement>("#opentrack-port")!.value).toBe("5000");
  });

  const code = () => container.querySelector('svg[role="img"]');
  const codeSize = () => Number(code()!.getAttribute("viewBox")!.split(" ")[2]);
  const darkModules = () => [...code()!.querySelector("path")!.getAttribute("d")!.matchAll(/M(\d+),(\d+)h1v1h-1z/g)].map(([, x, y]) => [Number(x), Number(y)]);

  /** What a scanner reads from the QR code as the page draws it, each module 4 pixels wide:
   * the path's modules in its fill, over the rect's fill where the rect covers. */
  const scanned = () => {
    const scale = 4;
    const side = codeSize() * scale;
    const shade = (fill: string | null) => ({ "#fff": 255, "#000": 0 })[fill!]!;
    const rect = code()!.querySelector("rect")!;
    const ink = shade(code()!.querySelector("path")!.getAttribute("fill"));
    // Where nothing is drawn the window's dark panel shows through.
    const pixels = new Uint8ClampedArray(side * side * 4).fill(30);
    const paint = (x: number, y: number, w: number, h: number, value: number) => {
      for (let py = y * scale; py < (y + h) * scale; py++) pixels.fill(value, (py * side + x * scale) * 4, (py * side + (x + w) * scale) * 4);
    };
    paint(0, 0, Number(rect.getAttribute("width")), Number(rect.getAttribute("height")), shade(rect.getAttribute("fill")));
    for (const [x, y] of darkModules()) paint(x, y, 1, 1, ink);
    return jsQR(pixels, side, side)?.data;
  };

  it("shows a QR code that scans as the headcam:// link Headcam takes, and follows the port", async () => {
    await show(tracker(0));
    expect(code()!.getAttribute("aria-label")).toBe("QR code for headcam://192.168.1.2?tracking=4242");
    expect(scanned()).toBe("headcam://192.168.1.2?tracking=4242");
    expect(container.textContent).toContain("tap Scan QR Code in its Connection settings");
    await show(tracker(0, 65528));
    expect(scanned()).toBe("headcam://192.168.1.2?tracking=65528");
    expect(container.querySelectorAll('svg[role="img"]').length).toBe(1);
  });

  it("shows no QR code until the port is known, as scanning one sets the phone's port", async () => {
    await show(null);
    expect(container.textContent).toContain("192.168.1.2");
    expect(code()).toBeNull();
    expect(container.textContent).not.toContain("Scan QR Code");
    await show(tracker(0, 5000));
    expect(scanned()).toBe("headcam://192.168.1.2?tracking=5000");
  });

  it("leaves four modules of white on every side of the QR code", async () => {
    await show(tracker(0));
    const size = codeSize();
    const at = darkModules().flat();
    expect(Math.min(...at)).toBe(4);
    expect(Math.max(...at)).toBe(size - 5);
    const rect = code()!.querySelector("rect")!;
    expect([rect.getAttribute("width"), rect.getAttribute("height"), rect.getAttribute("fill")]).toEqual([String(size), String(size), "#fff"]);
  });

  it("says why this PC's address could not be found, and still names 127.0.0.1 and the port", async () => {
    ipcMock.lanAddress.mockRejectedValue("this PC has no route to a network: os error 10051");
    await show(tracker(0));
    expect(container.textContent).toContain("HeadStart could not find this PC's network address.this PC has no route to a network: os error 10051");
    expect(container.textContent).toContain("send to 127.0.0.1 on port 4242");
    expect(code()).toBeNull();
    expect(container.textContent).not.toContain("Scan QR Code");
  });

  it("opens headcam.app, or says why it could not", async () => {
    ipcMock.openHeadcamSite.mockRejectedValueOnce("no browser is set to open links");
    await show(tracker(0));
    const open = () => [...container.querySelectorAll("button")].find((b) => b.textContent === "Open headcam.app")!;
    await act(async () => open().click());
    expect(container.querySelector('[role="alert"]')!.textContent).toBe("HeadStart could not open headcam.app in your browser.no browser is set to open links");
    ipcMock.openHeadcamSite.mockResolvedValue(undefined);
    await act(async () => open().click());
    expect(ipcMock.openHeadcamSite).toHaveBeenCalledTimes(2);
    expect(container.querySelector('[role="alert"]')).toBeNull();
  });

  it("asks for the webcam's picture only while the window is on screen", async () => {
    const webcam = {
      settings: { camera: "cam1", fov_deg: 56, fov_listed: null, smoothing: 0.75, moves: 0, move_filter: "one_euro", move_amount: 0.35, engine: "headlock", headlock_label: "Headlock", ask_camera: true, auto_start: true, send_port: null, share: false, response: evenResponse(), set: { fov_deg: false, smoothing: false, moves: false, move_filter: false, move_amount: false, engine: false, ask_camera: false } },
      session: { running: true, camera: "Cam", format: null, tracker: null, exposure: null, focus: null, sender: null, error: null, no_picture_s: null },
      share: { state: "off" },
    } as unknown as WebcamView;
    await show(tracker(0), webcam);
    await wait(660);
    const shownAsks = ipcMock.webcamPreview.mock.calls.length;
    expect(shownAsks).toBeGreaterThanOrEqual(9);
    windowState.shown = false;
    await show(tracker(0), webcam);
    await wait(2000);
    expect(ipcMock.webcamPreview.mock.calls.length).toBe(shownAsks);
  });

  const button = (text: string) => [...container.querySelectorAll("button")].find((b) => b.textContent === text);
  const advanced = () => container.querySelector("details")!;
  const idle = {
    settings: { camera: null, fov_deg: 56, fov_listed: null, smoothing: 0.75, moves: 0, move_filter: "one_euro", move_amount: 0.35, engine: "headlock", headlock_label: "Headlock", ask_camera: true, auto_start: true, send_port: null, share: false, response: evenResponse(), set: { fov_deg: false, smoothing: false, moves: false, move_filter: false, move_amount: false, engine: false, ask_camera: false } },
    session: null,
    auto: null,
    feeds_headstart: false,
    camera: null,
    share: { state: "off" },
  } as unknown as WebcamView;

  it("names the camera's listed field of view under the field, and shows a half degree as one", async () => {
    await show(tracker(0), { ...idle, settings: { ...idle.settings, fov_deg: 68.5, fov_listed: { product: "Microsoft LifeCam HD-3000", fov_deg: 68.5 } } } as WebcamView);
    expect(container.textContent).toContain("The Microsoft LifeCam HD-3000 is listed at 68.5°.");
    expect(container.textContent).toContain("68.5°");
    await show(tracker(0), idle);
    expect(container.textContent).not.toContain("is listed at");
  });

  it("shows the field of view a running session measured, until the player sets one", async () => {
    const session = { running: true, fov_deg: 81.4, fov_measured: true, share: "off" } as unknown as WebcamView["session"];
    await show(tracker(0), { ...idle, session } as WebcamView);
    expect(container.textContent).toContain("HeadStart measured about 81° from the picture.");
    const own = { ...idle.settings, fov_deg: 60, set: { ...idle.settings.set, fov_deg: true } };
    await show(tracker(0), { ...idle, settings: own, session } as WebcamView);
    expect(container.textContent).toContain("60°");
    expect(container.textContent).not.toContain("measured about");
  });

  it("says what Auto webcam did with the webcam, or why it stopped", async () => {
    await show(tracker(0), { ...idle, auto: "The webcam stopped: another tracker was sending to HeadStart" });
    expect(container.textContent).toContain("The webcam stopped: another tracker was sending to HeadStart");
  });

  it("turns the webcam starting by itself off and back on", async () => {
    const toggle = () => container.querySelector<HTMLButtonElement>('[role="switch"][aria-labelledby="webcam-auto-start-label"]')!;
    const off = { ...idle, settings: { ...idle.settings, auto_start: false } } as WebcamView;
    ipcMock.webcamState.mockResolvedValue(off);
    await show(tracker(0), idle);
    expect(toggle().getAttribute("aria-checked")).toBe("true");
    expect(advanced().contains(toggle())).toBe(false);
    vi.mocked(changeSetting).mockClear();
    await act(async () => toggle().click());
    expect(changeSetting).toHaveBeenLastCalledWith({ kind: "set", setting: { key: "webcam_auto_start", value: false } });
    expect(onWebcam).toHaveBeenLastCalledWith(off);
    await show(tracker(0), off);
    expect(toggle().getAttribute("aria-checked")).toBe("false");
    await act(async () => toggle().click());
    expect(changeSetting).toHaveBeenLastCalledWith({ kind: "reset", key: { key: "webcam_auto_start" } });
  });

  it("says why the webcam will not start by itself while the switch is on", async () => {
    await show(tracker(0), idle);
    expect(container.textContent).not.toContain("only starts when you press Start");
    await show(tracker(0), { ...idle, settings: { ...idle.settings, auto_start: false, send_port: 5000 } } as WebcamView);
    expect(container.textContent).not.toContain("only starts when you press Start");
    await show(tracker(0), { ...idle, settings: { ...idle.settings, send_port: 5000 } } as WebcamView);
    expect(container.textContent).toContain("The webcam sends to port 5000, so it only starts when you press Start.");
    await show(tracker(0), { ...idle, settings: { ...idle.settings, send_port: 4242 } } as WebcamView);
    expect(container.textContent).not.toContain("only starts when you press Start");
  });

  const shareSwitch = () => container.querySelector<HTMLButtonElement>('[role="switch"][aria-labelledby="webcam-share-label"]')!;
  const sharing = (share: WebcamView["share"]) => ({ ...idle, settings: { ...idle.settings, share: true }, share }) as WebcamView;

  it("sets HeadStart Camera up before it saves that the webcam is shared", async () => {
    const order: string[] = [];
    ipcMock.setUpSharedCamera.mockImplementation(async () => void order.push("set up"));
    vi.mocked(changeSetting).mockImplementation(async () => {
      order.push("saved");
      return null as never;
    });
    const on = sharing({ state: "waiting" });
    ipcMock.webcamState.mockResolvedValue(on);
    await show(tracker(0), idle);
    expect(shareSwitch().getAttribute("aria-checked")).toBe("false");
    expect(container.textContent).toContain("The first time you turn this on, your system asks for permission");
    expect(ipcMock.setUpSharedCamera).not.toHaveBeenCalled();
    await act(async () => shareSwitch().click());
    expect(order).toEqual(["set up", "saved"]);
    expect(changeSetting).toHaveBeenLastCalledWith({ kind: "set", setting: { key: "webcam_share", value: true } });
    expect(onWebcam).toHaveBeenLastCalledWith(on);
    await show(tracker(0), on);
    expect(shareSwitch().getAttribute("aria-checked")).toBe("true");
    expect(container.textContent).toContain("Other apps can show it once the webcam is running.");
    ipcMock.setUpSharedCamera.mockClear();
    await act(async () => shareSwitch().click());
    expect(changeSetting).toHaveBeenLastCalledWith({ kind: "reset", key: { key: "webcam_share" } });
    expect(ipcMock.setUpSharedCamera).not.toHaveBeenCalled();
    vi.mocked(changeSetting).mockReset();
  });

  it("leaves the webcam unshared and says why when HeadStart Camera cannot be set up", async () => {
    vi.mocked(changeSetting).mockClear();
    ipcMock.setUpSharedCamera.mockRejectedValue({ key: "webcam.share.error.old_windows" });
    await show(tracker(0), idle);
    await act(async () => shareSwitch().click());
    expect(changeSetting).not.toHaveBeenCalled();
    expect(container.querySelector('[role="alert"]')!.textContent).toBe(
      "HeadStart could not share the camera.Sharing the camera needs Windows 11, and this PC has an older Windows.",
    );
  });

  it("says why other apps stopped getting the webcam, with a button that tries again", async () => {
    await show(tracker(0), sharing({ state: "viewing" }));
    expect(container.textContent).toContain("Another app is showing HeadStart Camera.");
    await show(tracker(0), sharing({ state: "failed", reason: { key: "webcam.share.error.not_set_up" } as never }));
    expect(container.querySelector('[role="alert"]')!.textContent).toContain("HeadStart Camera isn't set up on this computer.");
    const ready = sharing({ state: "ready" });
    ipcMock.setUpSharedCamera.mockResolvedValue(ready);
    await act(async () => button("Try again")!.click());
    expect(onWebcam).toHaveBeenLastCalledWith(ready);
  });

  it("offers Steady and Headlock among the smoothing filters and saves the one picked", async () => {
    await show(tracker(0), { ...idle, settings: { ...idle.settings, engine: "accela" } } as WebcamView);
    const filters = [...container.querySelectorAll<HTMLButtonElement>('[aria-label="Smoothing filter"] [role="radio"]')];
    expect(filters.map((b) => b.textContent)).toEqual(["Steady", "Headlock", "Accela", "One Euro", "Off"]);
    for (const [label, value] of [["Steady", "steady"], ["Headlock", "headlock"]] as const) {
      vi.mocked(changeSetting).mockClear();
      await act(async () => filters.find((b) => b.textContent === label)!.click());
      expect(vi.mocked(changeSetting).mock.calls).toEqual([[{ kind: "set", setting: { key: "webcam_smoothing_engine", value } }]]);
    }
  });

  it("gives Steady no smoothing amount", async () => {
    const amounts = () => container.textContent!.split("Smoothing amount").length - 1;
    await show(tracker(0), { ...idle, settings: { ...idle.settings, engine: "accela" } } as WebcamView);
    const withAmount = amounts();
    await show(tracker(0), { ...idle, settings: { ...idle.settings, engine: "steady" } } as WebcamView);
    expect(amounts()).toBe(withAmount - 1);
  });

  it("offers move smoothing only with Headlock", async () => {
    await show(tracker(0), idle);
    const filters = () => [...container.querySelectorAll<HTMLButtonElement>('[aria-label="Move smoothing"] [role="radio"]')];
    expect(filters().map((b) => b.textContent)).toEqual(["One Euro", "Accela", "Off"]);
    expect(container.textContent).toContain("Steady other directions");
    await show(tracker(0), { ...idle, settings: { ...idle.settings, engine: "accela" } } as WebcamView);
    expect(filters()).toEqual([]);
    expect(container.textContent).not.toContain("Move smoothing");
    expect(container.textContent).not.toContain("Steady other directions");
  });

  it("saves the move smoothing filter picked, and shows its amount unless it is off", async () => {
    await show(tracker(0), idle);
    expect(container.textContent).toContain("Move smoothing amount");
    for (const [label, value] of [["Accela", "accela"], ["Off", "off"]] as const) {
      vi.mocked(changeSetting).mockClear();
      const pick = [...container.querySelectorAll<HTMLButtonElement>('[aria-label="Move smoothing"] [role="radio"]')].find((b) => b.textContent === label)!;
      await act(async () => pick.click());
      expect(vi.mocked(changeSetting).mock.calls).toEqual([[{ kind: "set", setting: { key: "webcam_smoothing_move_filter", value } }]]);
    }
    await show(tracker(0), { ...idle, settings: { ...idle.settings, move_filter: "off" } } as WebcamView);
    expect(container.textContent).not.toContain("Move smoothing amount");
  });

  it("sends the webcam to another app's port, refuses one out of range, and puts HeadStart back", async () => {
    await show(tracker(0), idle);
    const input = container.querySelector<HTMLInputElement>("#webcam-send-port")!;
    expect(input.value).toBe("");
    expect(input.placeholder).toBe("HeadStart (4242)");
    expect(container.textContent).toContain("Leave this empty unless you want the webcam's tracking to go to another app on this PC");
    const type = async (text: string) => {
      await act(async () => {
        Object.getOwnPropertyDescriptor(HTMLInputElement.prototype, "value")!.set!.call(input, text);
        input.dispatchEvent(new Event("input", { bubbles: true }));
      });
      await act(async () => input.dispatchEvent(new KeyboardEvent("keydown", { key: "Enter", bubbles: true })));
    };
    await type("70000");
    expect(container.querySelector('[role="alert"]')?.textContent).toContain("Use a port from 1 to 65535");
    vi.mocked(changeSetting).mockClear();
    const sending = { ...idle, settings: { ...idle.settings, send_port: 4242 } } as WebcamView;
    ipcMock.webcamState.mockResolvedValue(sending);
    await type("4242");
    expect(changeSetting).toHaveBeenCalledWith({ kind: "set", setting: { key: "webcam_send_port", value: 4242 } });
    await show(tracker(0), sending);
    expect(container.textContent).toContain("Port 4242 is one of HeadStart's own ports, so the webcam's tracking comes back into HeadStart as player 1, and another app may not get it.");
    expect(container.textContent).toContain("If the app has to use port 4242, change HeadStart's port first, in the OpenTrack compatible tracker section below.");
    await show(tracker(0, 4300), sending);
    expect(container.textContent).toContain("The webcam's tracking goes to UDP port 4242 on this PC, not to HeadStart.");
    expect(container.textContent).not.toContain("one of HeadStart's own ports");
    await show(tracker(0), sending);
    await act(async () => container.querySelector<HTMLButtonElement>('[aria-label^="Reset “Send to another app"]')!.click());
    expect(changeSetting).toHaveBeenCalledWith({ kind: "reset", key: { key: "webcam_send_port" } });
  });

  it("keeps a typed webcam port in the box when saving it is refused", async () => {
    await show(tracker(0), idle);
    const input = container.querySelector<HTMLInputElement>("#webcam-send-port")!;
    vi.mocked(changeSetting).mockRejectedValueOnce("settings.toml is read-only");
    await act(async () => {
      Object.getOwnPropertyDescriptor(HTMLInputElement.prototype, "value")!.set!.call(input, "5000");
      input.dispatchEvent(new Event("input", { bubbles: true }));
    });
    await act(async () => input.dispatchEvent(new KeyboardEvent("keydown", { key: "Enter", bubbles: true })));
    expect(container.textContent).toContain("settings.toml is read-only");
    expect(input.value).toBe("5000");
  });

  it("tells the player whose tracker is sending which curves to pick to see it, and says to start tracking while none is", async () => {
    const card = () => container.querySelector("#webcam-response-sensitivity")!.closest("section")!.textContent;
    await show(tracker(0), idle);
    expect(card()).toContain("Start tracking to see your head on the curve.");
    await show(tracker(5), idle);
    expect(card()).toContain('Set "Curves" at the left of the window to HeadStart to see your tracker on the curve.');
  });

  it("keeps the port, players and webcam settings under a closed Advanced settings", async () => {
    await show(tracker(0), idle);
    expect(advanced().open).toBe(false);
    expect(advanced().contains(container.querySelector("#connection-title"))).toBe(true);
    expect(advanced().contains(container.querySelector("#tracker-port"))).toBe(true);
    expect(advanced().textContent).toContain("Webcam settings");
    expect(advanced().contains(button("Start")!)).toBe(false);
    expect(advanced().contains(container.querySelector("#webcam-send-port"))).toBe(false);
  });

  it("shows Webcam passthrough on the webcam's card, outside Advanced settings", async () => {
    await show(tracker(0), idle);
    expect(container.querySelector("#webcam-share-label")!.textContent).toBe("Webcam passthrough");
    expect(container.querySelectorAll('[aria-labelledby="webcam-share-label"]')).toHaveLength(1);
    expect(advanced().contains(shareSwitch())).toBe(false);
  });

  it("shows one camera by name and a picker only for more than one", async () => {
    await show(tracker(0), idle);
    expect(container.querySelector("#webcam-camera")).toBeNull();
    expect(container.textContent).toContain("Cam");
    ipcMock.webcamCameras.mockResolvedValue([
      { id: "cam1", name: "Cam" },
      { id: "cam2", name: "Other" },
    ]);
    act(() => root.unmount());
    root = createRoot(container);
    await show(tracker(0), idle);
    expect(container.querySelector("#webcam-camera")).not.toBeNull();
  });

  it("offers the camera saved while the card shows, and starts the one picked after it", async () => {
    const two = [
      { id: "cam1", name: "Cam" },
      { id: "cam2", name: "Other" },
    ];
    ipcMock.webcamCameras.mockResolvedValue(two);
    const picker = () => container.querySelector<HTMLSelectElement>("#webcam-camera")!;
    const saved = (camera: string | null) => ({ ...idle, settings: { ...idle.settings, camera } }) as WebcamView;
    await show(tracker(0), idle);
    expect(picker().value).toBe("cam1");
    await show(tracker(0), saved("cam2"));
    expect(picker().value).toBe("cam2");
    const pick = (id: string) =>
      act(async () => {
        picker().value = id;
        picker().dispatchEvent(new Event("change", { bubbles: true }));
      });
    await pick("cam1");
    await show(tracker(0), saved("cam2"));
    expect(picker().value).toBe("cam1");
    await act(async () => button("Start")!.click());
    expect(changeSetting).toHaveBeenLastCalledWith({ kind: "set", setting: { key: "webcam_camera", value: "cam1" } });
    expect(ipcMock.startWebcam).toHaveBeenCalledWith("cam1");
    await show(tracker(0), saved("cam1"));
    await pick("cam2");
    await show(tracker(0), saved("unplugged"));
    expect(picker().value).toBe("cam1");
  });

  it("looks for cameras again on Look again and when the window comes to the front", async () => {
    await show(tracker(0), idle);
    expect(container.querySelector("#webcam-camera")).toBeNull();
    const two = [
      { id: "cam1", name: "Cam" },
      { id: "cam2", name: "Other" },
    ];
    ipcMock.webcamCameras.mockResolvedValue(two);
    await act(async () => button("Look again")!.click());
    expect(container.querySelector("#webcam-camera")).not.toBeNull();
    ipcMock.webcamCameras.mockResolvedValue([two[0]]);
    await act(async () => void window.dispatchEvent(new Event("focus")));
    expect(container.querySelector("#webcam-camera")).toBeNull();
    ipcMock.webcamCameras.mockRejectedValue("Media Foundation said no");
    await act(async () => button("Look again")!.click());
    expect(container.textContent).toContain("HeadStart could not list the cameras.Media Foundation said no");
    let answer!: (found: { id: string; name: string }[]) => void;
    ipcMock.webcamCameras.mockReturnValue(new Promise((resolve) => (answer = resolve)));
    await act(async () => button("Look again")!.click());
    expect(container.textContent).not.toContain("could not list");
    await act(async () => answer(two));
    expect(container.querySelector("#webcam-camera")).not.toBeNull();
  });

  it("offers Start tracking outside Advanced settings while tracking is stopped", async () => {
    const onTracking = vi.fn(async () => undefined);
    await show({ ...tracker(0), stopped: true, state: null }, null, onTracking);
    const start = [...container.querySelectorAll("button")].find((b) => b.textContent === "Start tracking" && !advanced().contains(b))!;
    await act(async () => start.click());
    expect(onTracking).toHaveBeenCalledWith(true);
  });

  it("opens Advanced settings on a port error, where the port can be changed, and tries again from the bar", async () => {
    ipcMock.retryTracker.mockResolvedValue(undefined);
    const error = { port: 4242, kind: "in_use", owner: null, who: "unknown", advice: "close_or_change", detail: "os error 10048" };
    await show({ ...tracker(0), error } as TrackerView);
    expect(advanced().open).toBe(true);
    expect(container.textContent).toContain("change the port under Advanced settings below");
    const again = [...container.querySelectorAll("button")].find((b) => b.textContent === "Try again" && !advanced().contains(b))!;
    await act(async () => again.click());
    expect(ipcMock.retryTracker).toHaveBeenCalled();
  });
});
