// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// @vitest-environment jsdom
import { act } from "react";
import { createRoot, type Root } from "react-dom/client";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import type { CameraInfo, SettingsView, TrackerView, WebcamView } from "@/lib/ipc";
import type { CameraAsk } from "@/lib/webcam";

const changeSetting = vi.hoisted(() => vi.fn());
vi.mock("@/lib/settings", () => ({ changeSetting }));
const ipc = vi.hoisted(() => ({ webcamCameras: vi.fn(), moveWebcam: vi.fn(), startWebcam: vi.fn(), stopWebcam: vi.fn() }));
vi.mock("@/lib/ipc", () => ({ ipc }));

import { setWebcamBusy } from "@/lib/webcamBusy";
import { RailCurves, RailPorts, RailWebcam, RailWebcamStart, RELIST_MS } from "./RailControls";

(globalThis as { IS_REACT_ACT_ENVIRONMENT?: boolean }).IS_REACT_ACT_ENVIRONMENT = true;

let container: HTMLDivElement;
let root: Root;

beforeEach(() => {
  container = document.createElement("div");
  document.body.appendChild(container);
  root = createRoot(container);
  changeSetting.mockReset();
  changeSetting.mockResolvedValue(undefined);
  ipc.webcamCameras.mockReset();
  ipc.moveWebcam.mockReset();
  ipc.startWebcam.mockReset();
  ipc.stopWebcam.mockReset();
});

afterEach(() => {
  act(() => root.unmount());
  container.remove();
});

const brio: CameraInfo = { id: "brio", name: "Logitech BRIO" };
const builtIn: CameraInfo = { id: "built-in", name: "Integrated Camera" };

/** A promise the test settles when it chooses. */
function held<T>() {
  let resolve!: (value: T) => void;
  let reject!: (reason: unknown) => void;
  const promise = new Promise<T>((res, rej) => {
    resolve = res;
    reject = rej;
  });
  return { promise, resolve, reject };
}

const type = (input: HTMLInputElement, text: string) =>
  act(async () => {
    Object.getOwnPropertyDescriptor(HTMLInputElement.prototype, "value")!.set!.call(input, text);
    input.dispatchEvent(new Event("input", { bubbles: true }));
  });
const press = (input: HTMLInputElement, key: string) => act(async () => void input.dispatchEvent(new KeyboardEvent("keydown", { key, bubbles: true })));
const leave = (input: HTMLInputElement) => act(async () => void input.dispatchEvent(new FocusEvent("focusout", { bubbles: true })));
const focusWindow = () => act(async () => void window.dispatchEvent(new Event("focus")));

describe("Start and Stop for the webcam in the rail", () => {
  const view = (camera: string | null, session: Partial<NonNullable<WebcamView["session"]>> | null = null) =>
    ({ settings: { camera }, session: session && { running: false, error: null, no_picture_s: null, tracker: null, ...session } }) as unknown as WebcamView;
  const onWebcam = vi.fn();
  const button = () => container.querySelector<HTMLButtonElement>("button");
  const show = (webcam: WebcamView) => act(async () => root.render(<RailWebcamStart webcam={webcam} onWebcam={onWebcam} />));
  const click = () => act(async () => button()!.click());

  beforeEach(() => {
    onWebcam.mockReset();
    ipc.webcamCameras.mockResolvedValue([brio, builtIn]);
  });

  it("starts the chosen webcam and hands on what it answers, without saving a camera", async () => {
    const started = view("built-in", { running: true });
    ipc.startWebcam.mockResolvedValue(started);
    await show(view("built-in"));
    expect(button()!.getAttribute("aria-label")).toBe("Start the webcam");
    await click();
    expect(ipc.startWebcam).toHaveBeenCalledWith("built-in");
    expect(onWebcam).toHaveBeenCalledWith(started);
    expect(changeSetting).not.toHaveBeenCalled();
  });

  it("starts the first webcam listed when none was chosen, as Auto webcam does", async () => {
    ipc.startWebcam.mockResolvedValue(view(null, { running: true }));
    await show(view(null));
    await click();
    expect(ipc.startWebcam).toHaveBeenCalledWith("brio");
  });

  it("starts the only webcam plugged in, chosen or not", async () => {
    ipc.webcamCameras.mockResolvedValue([builtIn]);
    ipc.startWebcam.mockResolvedValue(view(null, { running: true }));
    await show(view(null));
    await click();
    expect(ipc.startWebcam).toHaveBeenLastCalledWith("built-in");
    await show(view("built-in"));
    await click();
    expect(ipc.startWebcam).toHaveBeenLastCalledWith("built-in");
  });

  it("shows nothing to press while there is no webcam to start", async () => {
    await show(view("gone"));
    expect(button()).toBeNull();
    ipc.webcamCameras.mockResolvedValue([]);
    await focusWindow();
    await show(view(null));
    expect(button()).toBeNull();
  });

  it("stops a running webcam, even one whose camera is unplugged now", async () => {
    const stopped = view("gone");
    ipc.stopWebcam.mockResolvedValue(stopped);
    await show(view("gone", { running: true }));
    expect(button()!.getAttribute("aria-label")).toBe("Stop the webcam");
    await click();
    expect(ipc.stopWebcam).toHaveBeenCalled();
    expect(onWebcam).toHaveBeenCalledWith(stopped);
  });

  it("takes no press while any webcam action is out, and says why one failed", async () => {
    const starting = held<WebcamView>();
    ipc.startWebcam.mockReturnValue(starting.promise);
    await show(view("brio"));
    await click();
    expect(button()!.disabled).toBe(true);
    await act(async () => starting.reject("the camera is in use"));
    expect(button()!.disabled).toBe(false);
    expect(container.querySelector('[role="alert"]')!.textContent).toContain("HeadStart could not start the webcam.");
    expect(container.textContent).toContain("the camera is in use");
    expect(onWebcam).not.toHaveBeenCalled();
    await act(async () => setWebcamBusy(true));
    expect(button()!.disabled).toBe(true);
    await act(async () => setWebcamBusy(false));
  });

  it("drops a failed press's error once the webcam starts some other way", async () => {
    ipc.startWebcam.mockRejectedValue("the camera is in use");
    await show(view("brio"));
    await click();
    expect(container.querySelector('[role="alert"]')).not.toBeNull();
    await show(view("brio", { running: true }));
    expect(container.querySelector('[role="alert"]')).toBeNull();
  });
});

describe("the webcam in the rail", () => {
  const view = (camera: string | null, session: { running: boolean; error: string | null } | null = null) => ({ camera, session }) as WebcamView;
  const onWebcam = vi.fn();
  const select = () => container.querySelector<HTMLSelectElement>("#rail-webcam");
  const show = (saved: string | null, webcam: WebcamView | null = view(null)) =>
    act(async () => root.render(<RailWebcam saved={saved} webcam={webcam} onWebcam={onWebcam} ask="no" sendOff={null} />));
  const choose = (id: string) =>
    act(async () => {
      select()!.value = id;
      select()!.dispatchEvent(new Event("change", { bubbles: true }));
    });

  beforeEach(() => {
    onWebcam.mockReset();
    ipc.webcamCameras.mockResolvedValue([brio, builtIn]);
    ipc.moveWebcam.mockResolvedValue(view(null));
  });

  it("has a picker only while there is more than one camera to choose from, and names the only one", async () => {
    ipc.webcamCameras.mockResolvedValue([brio]);
    await show("brio");
    expect(select()).toBeNull();
    expect(container.textContent).toBe("WebcamLogitech BRIO");
    ipc.webcamCameras.mockResolvedValue([brio, builtIn]);
    await focusWindow();
    expect(select()!.value).toBe("brio");
    expect([...select()!.options].map((o) => o.textContent)).toEqual(["Logitech BRIO", "Integrated Camera"]);
    ipc.webcamCameras.mockResolvedValue([brio]);
    await focusWindow();
    expect(select()).toBeNull();
  });

  it("shows a webcam plugged in while the window is in front once its button is pressed", async () => {
    const again = () => container.querySelector<HTMLButtonElement>('button[aria-label="Look again"]')!;
    ipc.webcamCameras.mockResolvedValue([]);
    await show(null);
    expect(container.textContent).toBe("WebcamNo webcam found");
    ipc.webcamCameras.mockResolvedValue([brio]);
    await act(async () => again().click());
    expect(container.textContent).toBe("WebcamLogitech BRIO");
    ipc.webcamCameras.mockResolvedValue([brio, builtIn]);
    await act(async () => again().click());
    expect([...select()!.options].map((o) => o.textContent)).toContain("Integrated Camera");
    expect(again()).not.toBeNull();
  });

  it("offers to look again after a first listing that failed", async () => {
    ipc.webcamCameras.mockRejectedValue("Media Foundation said no");
    await show(null);
    const again = container.querySelector<HTMLButtonElement>('button[aria-label="Look again"]')!;
    const slow = held<CameraInfo[]>();
    ipc.webcamCameras.mockReturnValue(slow.promise);
    await act(async () => again.click());
    expect(container.textContent).toBe("WebcamLooking for cameras");
    expect(again.isConnected).toBe(true);
    await act(async () => slow.resolve([brio]));
    expect(container.textContent).toBe("WebcamLogitech BRIO");
  });

  it("lists the cameras once more when a webcam it has not listed starts", async () => {
    ipc.webcamCameras.mockResolvedValue([]);
    await show(null);
    const asked = ipc.webcamCameras.mock.calls.length;
    ipc.webcamCameras.mockResolvedValue([brio]);
    await show(null, view("brio", { running: true, error: null }));
    expect(container.textContent).toBe("WebcamLogitech BRIO");
    await show(null, view("gone", { running: true, error: null }));
    await show(null, view("gone", { running: true, error: null }));
    expect(ipc.webcamCameras.mock.calls.length).toBe(asked + 2);
  });

  it("does not say there is no webcam when the cameras could not be listed", async () => {
    ipc.webcamCameras.mockResolvedValue([]);
    await show(null);
    ipc.webcamCameras.mockRejectedValue("Media Foundation said no");
    await focusWindow();
    expect(container.textContent).toBe("WebcamHeadStart could not list the cameras.Media Foundation said no");
  });

  it("drops a listing that answers after a newer one", async () => {
    const slow = held<CameraInfo[]>();
    ipc.webcamCameras.mockReturnValue(slow.promise);
    await show("brio");
    ipc.webcamCameras.mockResolvedValue([brio, builtIn]);
    await focusWindow();
    await act(async () => slow.resolve([brio]));
    expect(select()).not.toBeNull();
  });

  it("saves the camera chosen, then asks for a running webcam to move to it", async () => {
    const moved = view("built-in", { running: true, error: null });
    ipc.moveWebcam.mockImplementation(async () => {
      expect(changeSetting).toHaveBeenCalledWith({ kind: "set", setting: { key: "webcam_camera", value: "built-in" } });
      return moved;
    });
    await show("brio");
    await choose("built-in");
    expect(ipc.moveWebcam).toHaveBeenCalledWith("built-in");
    expect(onWebcam).toHaveBeenCalledWith(moved);
  });

  it("takes no second choice while the first is being saved", async () => {
    const saving = held<void>();
    changeSetting.mockReturnValue(saving.promise);
    await show("brio");
    await choose("built-in");
    expect(select()!.disabled).toBe(true);
    await act(async () => saving.resolve());
    expect(select()!.disabled).toBe(false);
  });

  it("shows the camera a running webcam is on, whichever was saved", async () => {
    await show(null, view("built-in", { running: true, error: null }));
    expect(select()!.value).toBe("built-in");
    await show("brio", view("built-in", { running: true, error: null }));
    expect(select()!.value).toBe("built-in");
    await show("brio", view(null));
    expect(select()!.value).toBe("brio");
  });

  it("asks for a choice while the saved camera is none of those plugged in", async () => {
    await show(null);
    expect(select()!.selectedOptions[0].textContent).toBe("Choose a webcam");
    await show("unplugged");
    expect(select()!.selectedOptions[0].textContent).toBe("Choose a webcam");
    await show("unplugged", null);
    expect(select()!.selectedOptions[0].textContent).toBe("Choose a webcam");
  });

  it("says when the cameras could not be listed, and keeps the ones it had", async () => {
    ipc.webcamCameras.mockRejectedValue("Media Foundation said no");
    await show("brio");
    expect(container.textContent).toBe("WebcamHeadStart could not list the cameras.Media Foundation said no");
    ipc.webcamCameras.mockResolvedValue([brio, builtIn]);
    await focusWindow();
    expect(container.textContent).not.toContain("could not list");
    ipc.webcamCameras.mockRejectedValue("Media Foundation said no");
    await focusWindow();
    expect(container.textContent).toContain("could not list");
    expect(select()!.value).toBe("brio");
  });

  it("says why the camera was not saved, and moves nothing", async () => {
    changeSetting.mockRejectedValue("settings.toml is read-only");
    await show("brio");
    await choose("built-in");
    expect(container.querySelector('[role="alert"]')!.textContent).toContain("settings.toml is read-only");
    expect(ipc.moveWebcam).not.toHaveBeenCalled();
    expect(onWebcam).not.toHaveBeenCalled();
  });

  it("says why the webcam did not move", async () => {
    ipc.moveWebcam.mockRejectedValue("the webcam's models are missing");
    await show("brio");
    await choose("built-in");
    expect(container.querySelector('[role="alert"]')!.textContent).toBe("HeadStart could not switch to that webcam.the webcam's models are missing");
    expect(select()!.disabled).toBe(false);
  });

  it("says when the camera moved to would not open", async () => {
    const failed = view(null, { running: false, error: "Integrated Camera is in use by another app" });
    ipc.moveWebcam.mockResolvedValue(view("built-in", { running: true, error: null }));
    await show("brio", view("brio", { running: true, error: null }));
    await choose("built-in");
    expect(container.querySelector('[role="alert"]')).toBeNull();
    await show("built-in", failed);
    expect(container.querySelector('[role="alert"]')!.textContent).toBe("The webcam tracker stopped.Integrated Camera is in use by another app");
    await show("built-in", view("built-in", { running: true, error: null }));
    expect(container.querySelector('[role="alert"]')).toBeNull();
  });

  it("does not blame the camera chosen for a webcam that had stopped before", async () => {
    const failed = view(null, { running: false, error: "Logitech BRIO was unplugged" });
    ipc.moveWebcam.mockResolvedValue(failed);
    await show("brio", failed);
    await choose("built-in");
    await show("built-in", failed);
    expect(container.querySelector('[role="alert"]')).toBeNull();
  });
});

describe("the question beside the webcam in the rail", () => {
  const view = { camera: null, session: null } as WebcamView;
  const select = () => container.querySelector<HTMLSelectElement>("#rail-webcam");
  const show = (saved: string | null, ask: CameraAsk = "now") =>
    act(async () => root.render(<RailWebcam saved={saved} webcam={view} onWebcam={() => undefined} ask={ask} sendOff={null} />));
  const bubble = () => container.querySelector('[role="note"]');
  const button = (text: string) => [...container.querySelectorAll("button")].find((b) => b.textContent === text)!;

  beforeEach(() => {
    ipc.webcamCameras.mockResolvedValue([brio, builtIn]);
    ipc.moveWebcam.mockResolvedValue(view);
  });
  afterEach(() => void vi.useRealTimers());

  it("asks for a pick when several webcams are plugged in and none was chosen, and only when wanted", async () => {
    await show(null);
    expect(bubble()!.textContent).toContain("More than one webcam is plugged in. Pick the one to track with.");
    expect(select()!.getAttribute("aria-describedby")).toBe("rail-webcam-tip");
    for (const ask of ["later", "no"] as const) {
      await show(null, ask);
      expect(bubble()).toBeNull();
      expect(select()!.hasAttribute("aria-describedby")).toBe(false);
    }
    await show("brio");
    expect(bubble()).toBeNull();
  });

  it("does not ask about the only webcam, which needs no pick", async () => {
    ipc.webcamCameras.mockResolvedValue([brio]);
    await show(null);
    expect(bubble()).toBeNull();
    expect(select()).toBeNull();
  });

  it("goes once a webcam is picked", async () => {
    await show(null);
    await act(async () => {
      select()!.value = "built-in";
      select()!.dispatchEvent(new Event("change", { bubbles: true }));
    });
    expect(changeSetting).toHaveBeenCalledWith({ kind: "set", setting: { key: "webcam_camera", value: "built-in" } });
    await show("built-in");
    expect(bubble()).toBeNull();
  });

  it("is put off by Not now and by Escape, and stays off", async () => {
    await show(null);
    await act(async () => button("Not now").click());
    expect(bubble()).toBeNull();
    await show(null);
    expect(bubble()).toBeNull();
    act(() => root.unmount());
    root = createRoot(container);
    await show(null);
    await act(async () => void select()!.dispatchEvent(new KeyboardEvent("keydown", { key: "Escape", bubbles: true })));
    expect(bubble()).toBeNull();
    act(() => root.unmount());
    root = createRoot(container);
    await show(null);
    await act(async () => void button("Not now").dispatchEvent(new KeyboardEvent("keydown", { key: "Escape", bubbles: true })));
    expect(bubble()).toBeNull();
  });

  it("takes the picker away once the only webcam plugged in is the one picked", async () => {
    ipc.webcamCameras.mockResolvedValue([builtIn]);
    await show("brio");
    expect(select()).not.toBeNull();
    await show("built-in");
    expect(bubble()).toBeNull();
    expect(select()).toBeNull();
  });

  it("turns the question off in the settings with Don't ask again, and says why when that fails", async () => {
    changeSetting.mockRejectedValueOnce("settings.toml is read only");
    await show(null);
    await act(async () => button("Don't ask again").click());
    expect(changeSetting).toHaveBeenCalledWith({ kind: "set", setting: { key: "webcam_ask_camera", value: false } });
    expect(container.querySelector('[role="alert"]')!.textContent).toContain("settings.toml is read only");
    expect(bubble()).not.toBeNull();
  });

  it("offers the one webcam plugged in when the chosen one is not, and looks again until it is", async () => {
    vi.useFakeTimers();
    ipc.webcamCameras.mockResolvedValue([builtIn]);
    await show("brio");
    expect(bubble()!.textContent).toContain("HeadStart can't find the webcam you chose, so Auto webcam won't start it. Pick another here.");
    expect([...select()!.options].map((o) => o.textContent)).toEqual(["Choose a webcam", "Integrated Camera"]);
    const asked = ipc.webcamCameras.mock.calls.length;
    await act(async () => void vi.advanceTimersByTime(RELIST_MS));
    await act(async () => void vi.advanceTimersByTime(RELIST_MS));
    expect(ipc.webcamCameras.mock.calls.length).toBe(asked + 2);
    ipc.webcamCameras.mockResolvedValue([builtIn, brio]);
    await act(async () => void vi.advanceTimersByTime(RELIST_MS));
    expect(bubble()).toBeNull();
    expect(select()!.value).toBe("brio");
    const settled = ipc.webcamCameras.mock.calls.length;
    await act(async () => void vi.advanceTimersByTime(RELIST_MS * 3));
    expect(ipc.webcamCameras.mock.calls.length).toBe(settled);
  });

  it("stops looking again once the question is put off or not wanted", async () => {
    vi.useFakeTimers();
    ipc.webcamCameras.mockResolvedValue([builtIn]);
    await show("brio");
    await act(async () => button("Not now").click());
    const asked = ipc.webcamCameras.mock.calls.length;
    await act(async () => void vi.advanceTimersByTime(RELIST_MS * 3));
    expect(ipc.webcamCameras.mock.calls.length).toBe(asked);
    act(() => root.unmount());
    root = createRoot(container);
    await show("brio", "later");
    const quiet = ipc.webcamCameras.mock.calls.length;
    await act(async () => void vi.advanceTimersByTime(RELIST_MS * 3));
    expect(ipc.webcamCameras.mock.calls.length).toBe(quiet);
    expect(bubble()).toBeNull();
    expect(select()).not.toBeNull();
  });

  it("keeps a listing's error up while it looks again, and asks once at a time", async () => {
    vi.useFakeTimers();
    ipc.webcamCameras.mockResolvedValue([builtIn]);
    await show("brio");
    ipc.webcamCameras.mockRejectedValue("Media Foundation said no");
    await act(async () => void vi.advanceTimersByTime(RELIST_MS));
    expect(container.textContent).toContain("HeadStart could not list the cameras.Media Foundation said no");
    const slow = held<CameraInfo[]>();
    ipc.webcamCameras.mockReturnValue(slow.promise);
    await act(async () => void vi.advanceTimersByTime(RELIST_MS));
    expect(container.textContent).toContain("HeadStart could not list the cameras.Media Foundation said no");
    const asked = ipc.webcamCameras.mock.calls.length;
    await act(async () => void vi.advanceTimersByTime(RELIST_MS * 3));
    expect(ipc.webcamCameras.mock.calls.length).toBe(asked);
    await act(async () => slow.resolve([builtIn, brio]));
    expect(container.textContent).not.toContain("could not list");
    expect(bubble()).toBeNull();
  });

  it("does not look again for a listing that failed with no webcam to wait for", async () => {
    vi.useFakeTimers();
    ipc.webcamCameras.mockRejectedValue("Media Foundation said no");
    await show(null);
    expect(container.textContent).toContain("HeadStart could not list the cameras.Media Foundation said no");
    const asked = ipc.webcamCameras.mock.calls.length;
    await act(async () => void vi.advanceTimersByTime(RELIST_MS * 3));
    expect(ipc.webcamCameras.mock.calls.length).toBe(asked);
  });
});

describe("the send-off beside the webcam in the rail", () => {
  const view = { camera: null, session: null } as WebcamView;
  const select = () => container.querySelector<HTMLSelectElement>("#rail-webcam");
  const onRead = vi.fn();
  const owed = { autoInject: true, autoWebcam: true, onRead };
  const show = (saved: string | null, ask: CameraAsk = "now", sendOff: typeof owed | null = owed, webcam: WebcamView = view) =>
    act(async () => root.render(<RailWebcam saved={saved} webcam={webcam} onWebcam={() => undefined} ask={ask} sendOff={sendOff} />));
  const bubbles = () => [...container.querySelectorAll('[role="note"]')];
  const lines = () => bubbles().map((b) => b.querySelector("p")!.textContent);
  const button = (text: string) => [...container.querySelectorAll("button")].find((b) => b.textContent === text)!;
  const escape = (on: Element) => act(async () => void on.dispatchEvent(new KeyboardEvent("keydown", { key: "Escape", bubbles: true })));
  const GOOD = "You're good to go. Start a supported game and have fun!";
  const FIRST = "Auto webcam will use Logitech BRIO unless you pick another here. Start a supported game and have fun!";
  const NONE = "HeadStart can't find a webcam. Plug one in, or track with your phone or another tracker.";
  const UNPLUGGED = "Auto webcam can't start the webcam you chose. Plug it in or pick another here.";

  beforeEach(() => {
    onRead.mockReset();
    ipc.webcamCameras.mockResolvedValue([brio, builtIn]);
    ipc.moveWebcam.mockResolvedValue(view);
  });
  afterEach(() => void vi.useRealTimers());

  it("takes the question's place beside the picker once a webcam is picked", async () => {
    await show(null);
    expect(lines()).toEqual(["More than one webcam is plugged in. Pick the one to track with."]);
    await act(async () => {
      select()!.value = "built-in";
      select()!.dispatchEvent(new Event("change", { bubbles: true }));
    });
    await show("built-in");
    expect(lines()).toEqual([GOOD]);
    expect(select()!.closest("div.relative")!.contains(bubbles()[0])).toBe(true);
    expect(select()!.hasAttribute("aria-describedby")).toBe(false);
  });

  it("names the webcam Auto webcam will use once the question is put off, or is not asked", async () => {
    await show(null);
    await act(async () => button("Not now").click());
    expect(lines()).toEqual([FIRST]);
    act(() => root.unmount());
    root = createRoot(container);
    await show(null, "no");
    expect(lines()).toEqual([FIRST]);
  });

  it("waits for a question that is still to be asked, and gives way to one that is asked after all", async () => {
    await show(null, "later");
    expect(bubbles()).toEqual([]);
    await show("brio", "later");
    expect(lines()).toEqual([GOOD]);
    await show(null, "now");
    expect(lines()).toEqual(["More than one webcam is plugged in. Pick the one to track with."]);
    expect(onRead).not.toHaveBeenCalled();
  });

  it("waits for the cameras to be listed", async () => {
    const slow = held<CameraInfo[]>();
    ipc.webcamCameras.mockReturnValue(slow.promise);
    await show(null, "no");
    expect(bubbles()).toEqual([]);
    await act(async () => slow.resolve([brio]));
    expect(lines()).toEqual([GOOD]);
  });

  it("shows with no picker when one webcam is plugged in", async () => {
    ipc.webcamCameras.mockResolvedValue([brio]);
    await show(null);
    expect(select()).toBeNull();
    expect(lines()).toEqual([GOOD]);
  });

  it("says no webcam is found, and looks again until one is plugged in", async () => {
    vi.useFakeTimers();
    ipc.webcamCameras.mockResolvedValue([]);
    await show(null);
    expect(lines()).toEqual([NONE]);
    const asked = ipc.webcamCameras.mock.calls.length;
    await act(async () => void vi.advanceTimersByTime(RELIST_MS));
    expect(ipc.webcamCameras.mock.calls.length).toBe(asked + 1);
    ipc.webcamCameras.mockResolvedValue([brio]);
    await act(async () => void vi.advanceTimersByTime(RELIST_MS));
    expect(lines()).toEqual([GOOD]);
    const settled = ipc.webcamCameras.mock.calls.length;
    await act(async () => void vi.advanceTimersByTime(RELIST_MS * 3));
    expect(ipc.webcamCameras.mock.calls.length).toBe(settled);
  });

  it("says a chosen webcam that is not plugged in can't be started, once that question is put off, until it is plugged in", async () => {
    vi.useFakeTimers();
    ipc.webcamCameras.mockResolvedValue([builtIn]);
    await show("brio");
    expect(lines()).toEqual(["HeadStart can't find the webcam you chose, so Auto webcam won't start it. Pick another here."]);
    await act(async () => button("Not now").click());
    expect(lines()).toEqual([UNPLUGGED]);
    ipc.webcamCameras.mockResolvedValue([builtIn, brio]);
    await act(async () => void vi.advanceTimersByTime(RELIST_MS));
    expect(lines()).toEqual([GOOD]);
  });

  it("does not look again once it is read", async () => {
    vi.useFakeTimers();
    ipc.webcamCameras.mockResolvedValue([]);
    await show(null);
    await show(null, "now", null);
    const asked = ipc.webcamCameras.mock.calls.length;
    await act(async () => void vi.advanceTimersByTime(RELIST_MS * 3));
    expect(ipc.webcamCameras.mock.calls.length).toBe(asked);
  });

  it("is written for the switches as they stand, and for a webcam that is running", async () => {
    const byHand = "Before you play, start the webcam on the Tracker page or your own tracker. Then start a supported game and have fun!";
    await show("brio", "now", { ...owed, autoInject: false });
    expect(lines()).toEqual(["You're good to go. Start a game from the Games page and have fun!"]);
    await show("brio", "now", { ...owed, autoWebcam: false });
    expect(lines()).toEqual([byHand]);
    await show("brio", "now", { ...owed, autoWebcam: false }, { camera: "brio", session: { running: true, error: null } } as WebcamView);
    expect(lines()).toEqual([GOOD]);
    await show("brio", "now", { ...owed, autoWebcam: false }, { camera: null, session: { running: false, error: null } } as WebcamView);
    expect(lines()).toEqual([byHand]);
  });

  it("is read by Got it, and once by Escape in the bubble or on the picker", async () => {
    await show("brio");
    await act(async () => button("Got it").click());
    expect(onRead).toHaveBeenCalledTimes(1);
    await escape(select()!);
    expect(onRead).toHaveBeenCalledTimes(2);
    await escape(button("Got it"));
    expect(onRead).toHaveBeenCalledTimes(3);
    ipc.webcamCameras.mockResolvedValue([brio]);
    await focusWindow();
    expect(select()).toBeNull();
    await escape(button("Got it"));
    expect(onRead).toHaveBeenCalledTimes(4);
    await show("brio", "now", null);
    expect(bubbles()).toEqual([]);
  });

  it("takes the focus the bubble before it left with nothing, and leaves it on anything else", async () => {
    await show(null);
    button("Not now").focus();
    await act(async () => button("Not now").click());
    expect(document.activeElement).toBe(button("Got it"));
    act(() => root.unmount());
    root = createRoot(container);
    await show(null, "now", null);
    select()!.focus();
    await show(null, "no");
    expect(lines()).toEqual([FIRST]);
    expect(document.activeElement).toBe(select());
  });
});

describe("whose curves, in the rail", () => {
  const onPick = vi.fn();
  const show = (headstart: boolean) => act(async () => root.render(<RailCurves headstart={headstart} onPick={onPick} />));
  const group = () => container.querySelector('[role="radiogroup"]')!;
  const choices = () => [...container.querySelectorAll<HTMLButtonElement>('[role="radio"]')];
  const chosen = () => choices().filter((c) => c.getAttribute("aria-checked") === "true").map((c) => c.textContent);
  const described = () => group().getAttribute("aria-describedby")!.split(" ").map((id) => document.getElementById(id)!.textContent);
  const EVEN = "If your tracker has curves of its own, leave them even there, or the two add up.";

  beforeEach(() => onPick.mockReset());

  it("names both choices and which one is on, and asks for even curves in the tracker only under HeadStart's", async () => {
    await show(false);
    expect(group().getAttribute("aria-label")).toBe("Curves");
    expect(choices().map((c) => c.textContent)).toEqual(["Tracker", "HeadStart"]);
    expect(chosen()).toEqual(["Tracker"]);
    expect(described()).toEqual([expect.stringContaining("The webcam always uses HeadStart's.")]);
    expect(container.textContent).not.toContain(EVEN);
    await show(true);
    expect(chosen()).toEqual(["HeadStart"]);
    expect(described()).toEqual([expect.stringContaining("The webcam always uses HeadStart's."), EVEN]);
  });

  it("picks the other choice, and nothing for the one already on", async () => {
    await show(false);
    await act(async () => choices()[0].click());
    expect(onPick).not.toHaveBeenCalled();
    await act(async () => choices()[1].click());
    expect(onPick).toHaveBeenLastCalledWith(true);
    await show(true);
    await act(async () => choices()[0].click());
    expect(onPick).toHaveBeenLastCalledWith(false);
    expect(onPick).toHaveBeenCalledTimes(2);
  });
});

describe("the ports in the rail", () => {
  const settings = (over: { port?: number; portSet?: boolean; sendPort?: number | null } = {}) =>
    ({
      tracker_port: over.port ?? 4242,
      tracker_port_set: over.portSet ?? false,
      webcam: { send_port: over.sendPort ?? null },
    }) as SettingsView;
  const show = (s: SettingsView, tracker: TrackerView | null = null, webcam = false) => act(async () => root.render(<RailPorts settings={s} tracker={tracker} webcam={webcam} />));
  const input = () => container.querySelector<HTMLInputElement>("#rail-input-port")!;
  const output = () => container.querySelector<HTMLInputElement>("#rail-output-port")!;
  const reset = (what: string) => container.querySelector<HTMLButtonElement>(`button[aria-label="Reset the ${what} to default"]`);
  const save = (what: string) => container.querySelector<HTMLButtonElement>(`button[aria-label="Save the ${what}"]`);

  it("shows the port trackers send to and an empty sending port that stands for HeadStart", async () => {
    await show(settings());
    expect(input().value).toBe("4242");
    expect(output().value).toBe("");
    expect(output().placeholder).toBe("HeadStart");
    expect(container.querySelectorAll("button").length).toBe(0);
  });

  it("says under the listening port whether anything arrives on it, and when it opens while it is closed", async () => {
    const view: TrackerView = { port: 4242, error: null, stopped: false, for_page: false, idle: false, state: null, players: [], smoothing_error: null };
    const live = { live: true } as TrackerView["state"];
    const line = () => container.querySelector("#rail-listen-state");
    await show(settings());
    expect(line()).toBeNull();
    expect(container.querySelector("#rail-ports-label")!.textContent).toBe("Tracking data");
    await show(settings(), { ...view, idle: true });
    expect(line()!.textContent).toBe("Opens when a game has head tracking on");
    await show(settings(), view);
    expect(line()!.textContent).toBe("Waiting for tracker");
    await show(settings(), { ...view, state: live });
    expect(line()!.textContent).toBe("Tracker live");
    await show(settings(), { ...view, state: live }, true);
    expect(line()!.textContent).toBe("Webcam live");
    await show(settings(), view, true);
    expect(line()!.textContent).toBe("Waiting for webcam");
    await show(settings({ sendPort: 4243 }), view, true);
    expect(line()!.textContent).toBe("Waiting for tracker");
    expect(input().getAttribute("aria-describedby")).toBe("rail-input-port-desc rail-listen-state");
    expect(output().getAttribute("aria-describedby")).toBe("rail-output-port-desc");
    await show(settings(), { ...view, stopped: true });
    expect(line()!.textContent).toBe("Tracking stopped");
    await show(settings(), { ...view, error: { kind: "in_use", who: "unknown", owner: null, port: 4242, advice: "none" } as TrackerView["error"] });
    expect(line()!.textContent).toBe("Port in use");
    expect(line()!.className).toContain("text-fault");
  });

  it("saves the listening port on Enter and the sending port from its Save button", async () => {
    await show(settings());
    input().focus();
    await type(input(), "5000");
    expect(changeSetting).not.toHaveBeenCalled();
    await press(input(), "Enter");
    expect(changeSetting).toHaveBeenLastCalledWith({ kind: "set", setting: { key: "tracker_port", value: 5000 } });
    expect(document.activeElement).not.toBe(input());
    expect(save("sending port")).toBeNull();
    await type(output(), " 4300 ");
    await act(async () => save("sending port")!.click());
    expect(changeSetting).toHaveBeenLastCalledWith({ kind: "set", setting: { key: "webcam_send_port", value: 4300 } });
    expect(changeSetting).toHaveBeenCalledTimes(2);
  });

  it("saves nothing when the box is left, and keeps what was typed", async () => {
    await show(settings());
    await type(input(), "42");
    await leave(input());
    expect(changeSetting).not.toHaveBeenCalled();
    expect(input().value).toBe("42");
    expect(save("listening port")).not.toBeNull();
  });

  it("refuses what is not a port, and keeps it in the box to fix", async () => {
    await show(settings());
    for (const bad of ["", "0", "65529", "42.5", "abc", "5e3", "0x1F90", "-1"]) {
      await type(input(), bad);
      expect(container.querySelector("#rail-input-port-error")).toBeNull();
      await press(input(), "Enter");
      expect(container.querySelector("#rail-input-port-error")!.textContent).toBe("Use a port from 1 to 65528.");
      expect(input().value).toBe(bad);
      expect(input().getAttribute("aria-invalid")).toBe("true");
    }
    await type(output(), "65536");
    await press(output(), "Enter");
    expect(container.querySelector("#rail-output-port-error")!.textContent).toBe("Use a port from 1 to 65535.");
    expect(changeSetting).not.toHaveBeenCalled();
  });

  it("saves nothing for the port that is already there, however it is typed", async () => {
    await show(settings());
    for (const same of ["04242", " 4242 ", "4242"]) {
      await type(input(), same);
      expect(save("listening port")).toBeNull();
      await press(input(), "Enter");
      expect(input().value).toBe("4242");
    }
    await type(input(), "abc");
    await press(input(), "Enter");
    await type(input(), "4242");
    await press(input(), "Enter");
    expect(container.querySelector("#rail-input-port-error")).toBeNull();
    expect(changeSetting).not.toHaveBeenCalled();
  });

  it("puts back what was there on Escape", async () => {
    await show(settings());
    await type(input(), "99999");
    await press(input(), "Enter");
    await press(input(), "Escape");
    expect(input().value).toBe("4242");
    expect(container.querySelector("#rail-input-port-error")).toBeNull();
    expect(changeSetting).not.toHaveBeenCalled();
  });

  it("resets a port that was set, by its button or by emptying the sending port", async () => {
    await show(settings({ port: 5000, portSet: true, sendPort: 4300 }));
    await act(async () => reset("listening port")!.click());
    expect(changeSetting).toHaveBeenLastCalledWith({ kind: "reset", key: { key: "tracker_port" } });
    await act(async () => reset("sending port")!.click());
    expect(changeSetting).toHaveBeenLastCalledWith({ kind: "reset", key: { key: "webcam_send_port" } });
    await type(output(), "");
    expect(reset("sending port")).toBeNull();
    await press(output(), "Enter");
    expect(changeSetting).toHaveBeenCalledTimes(3);
    expect(changeSetting).toHaveBeenLastCalledWith({ kind: "reset", key: { key: "webcam_send_port" } });
  });

  it("saves once, and takes no typing, while a save is on its way", async () => {
    const saving = held<void>();
    changeSetting.mockReturnValue(saving.promise);
    await show(settings());
    await type(input(), "5000");
    await press(input(), "Enter");
    await press(input(), "Enter");
    await act(async () => save("listening port")!.click());
    expect(changeSetting).toHaveBeenCalledTimes(1);
    expect(input().readOnly).toBe(true);
    await act(async () => saving.resolve());
    expect(input().readOnly).toBe(false);
  });

  it("says why a port was not saved, and keeps what was typed", async () => {
    changeSetting.mockRejectedValue("settings.toml is read-only");
    await show(settings());
    await type(input(), "5000");
    await press(input(), "Enter");
    expect(container.querySelector("#rail-input-port-error")!.textContent).toContain("settings.toml is read-only");
    expect(input().value).toBe("5000");
    await leave(input());
    expect(changeSetting).toHaveBeenCalledTimes(1);
  });

  it("drops what was typed once the port changes elsewhere", async () => {
    await show(settings());
    await type(input(), "50");
    await show(settings({ port: 6000, portSet: true }));
    expect(input().value).toBe("6000");
    expect(save("listening port")).toBeNull();
  });

  it("warns when the webcam sends to one of HeadStart's own ports", async () => {
    await show(settings({ sendPort: 4300 }));
    expect(container.querySelector('[role="status"]')).toBeNull();
    await show(settings({ sendPort: 4244 }));
    expect(container.querySelector('[role="status"]')!.textContent).toBe("Port 4244 is one of HeadStart's own, so the webcam comes back in as player 3.");
  });
});
