// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// @vitest-environment jsdom
import { act } from "react";
import { createRoot, type Root } from "react-dom/client";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import type { Axis, ResponseEdit, ResponseView, ResponsePoses, WebcamView } from "@/lib/ipc";
import { evenResponse, evenView } from "@/lib/testResponse";

const ipcMock = vi.hoisted(() => ({ webcamResponse: vi.fn(), responsePoses: vi.fn(), webcamState: vi.fn() }));
vi.mock("@/lib/ipc", () => ({ ipc: ipcMock }));
vi.mock("@/lib/windowShown", () => ({ useWindowShown: () => ({ shown: true, error: null }) }));
vi.mock("@/lib/settings", () => ({ changeSetting: vi.fn(), editResponse: vi.fn() }));

import { changeSetting, editResponse } from "@/lib/settings";
import { WebcamResponse } from "./WebcamResponse";

(globalThis as { IS_REACT_ACT_ENVIRONMENT?: boolean }).IS_REACT_ACT_ENVIRONMENT = true;

let container: HTMLDivElement;
let root: Root;
const onWebcam = vi.fn();
/** What the runtime is taken to say of each axis, which an edit's answer replaces. */
let views: Partial<Record<Axis, ResponseView>>;

const idle = { settings: { response: evenResponse() }, session: null } as unknown as WebcamView;
const running = { ...idle, session: { running: true, tracker: { tracking: true } } } as unknown as WebcamView;

const moving = (): ResponseView => ({ ...evenView(), limits: { input: 20, output: 60, single_point_min: 5, measure_min: 2 }, neg: side([[10, 10]], true), pos: side([[10, 10]], true) });

function side(handles: [number, number][], even = false): ResponseView["pos"] {
  return { even, handles: handles.map(([x, y]) => ({ x, y })), points: even ? 0 : handles.length, can_add: handles.length < 5, can_remove: !even && handles.length > 1 };
}

function poses(axis: Axis, head: number, sent: number): ResponsePoses {
  const none = { yaw: 0, pitch: 0, roll: 0, x: 0, y: 0, z: 0 };
  return { head: { ...none, [axis]: head }, sent: { ...none, [axis]: sent } };
}

beforeEach(() => {
  container = document.createElement("div");
  document.body.appendChild(container);
  root = createRoot(container);
  views = {};
  onWebcam.mockReset();
  ipcMock.webcamResponse.mockReset().mockImplementation(async (axis: Axis) => views[axis] ?? (axis === "x" || axis === "y" || axis === "z" ? moving() : evenView()));
  ipcMock.responsePoses.mockReset().mockResolvedValue(null);
  ipcMock.webcamState.mockReset().mockResolvedValue(idle);
  vi.mocked(changeSetting).mockReset().mockResolvedValue({} as never);
  vi.mocked(editResponse).mockReset();
  Element.prototype.setPointerCapture = vi.fn();
});

afterEach(() => {
  act(() => root.unmount());
  container.remove();
});

/** The answer the next edit gets: the axis as the runtime leaves it, and the point to select. */
function answers(response: ResponseView, select: number | null = null) {
  vi.mocked(editResponse).mockResolvedValueOnce({ settings: {} as never, response, select });
}

const show = (webcam: WebcamView = idle, open = true, others = false, otherLive = false) =>
  act(async () => root.render(<WebcamResponse webcam={webcam} onWebcam={onWebcam} busy={false} open={open} others={others} otherLive={otherLive} />));
const button = (text: string) => [...document.querySelectorAll("button")].find((b) => b.textContent === text)!;
const press = (text: string) => act(async () => button(text).click());
const edits = () => vi.mocked(editResponse).mock.calls.map(([axis, edit]) => [axis, edit] as [Axis, ResponseEdit]);
const text = () => container.textContent ?? "";
const handles = () => [...container.querySelectorAll("[data-handle]")].map((h) => `${h.getAttribute("data-handle")}${h.hasAttribute("data-chosen") ? " chosen" : ""}`);

async function slide(id: string, value: number) {
  const input = container.querySelector<HTMLInputElement>(`#${id}`)!;
  await act(async () => {
    Object.getOwnPropertyDescriptor(HTMLInputElement.prototype, "value")!.set!.call(input, String(value));
    input.dispatchEvent(new Event("input", { bubbles: true }));
  });
}

describe("the Tracking response card", () => {
  it("draws the axis as the runtime gives it, with other trackers left alone", async () => {
    await show();
    expect(ipcMock.webcamResponse).toHaveBeenLastCalledWith("yaw");
    expect(container.querySelector("[data-curve]")!.getAttribute("d")!.split("L")).toHaveLength(97);
    expect(handles()).toEqual(["neg 0 chosen", "pos 0 chosen"]);
    expect(container.querySelector("[data-live]")).toBeNull();
    expect(text()).toContain("Also shapes what player 1's tracker sends to HeadStart, such as Headcam or OpenTrack.");
    expect(container.querySelector('svg[role="img"]')!.getAttribute("aria-label")).toBe("Even: the game turns 1x as far as your head at every angle.");
    expect(text()).toContain("0 points");
  });

  it("names each side by the way the head goes on that axis", async () => {
    await show();
    const captions = () => [...container.querySelectorAll("svg[role=img] + div span")].map((s) => s.textContent);
    expect(captions()).toEqual(["Left", "Right"]);
    for (const [axis, names] of [["Pitch", ["Down", "Up"]], ["Roll", ["Left", "Right"]], ["X", ["Left", "Right"]], ["Y", ["Down", "Up"]], ["Z", ["Back", "Forward"]]] as const) {
      await press(axis);
      expect(captions()).toEqual(names);
    }
  });

  it("says what is set in each state", async () => {
    await show();
    expect(text()).toContain("Even: the game turns 1x as far as your head at every angle.");
    views.pitch = { ...evenView(), sensitivity: 1.5, neg: side([[30, 90]]), pos: side([[30, 90]]) };
    await press("Pitch");
    expect(text()).toContain("Small moves turn the game 1.5x, so the centre stays steady. Turn your head 30° either way and you look 90° in game.");
    views.roll = { ...evenView(), linked: false, neg: side([[20, 40]]), pos: side([[30, 30]], true) };
    await press("Roll");
    expect(text()).toContain("Small moves turn the game 1x. Left: even. Right: 20° of head gives 40° in game.");
    await press("X");
    expect(text()).toContain("Even: the game moves 1x as far as your head at every distance.");
    views.z = { ...moving(), linked: false, neg: side([[12, 30]]), pos: side([[8, 4.5]]) };
    await press("Z");
    expect(text()).toContain("Small moves move the game 1x. Back: 8 cm of head gives 4.5 cm in game. Forward: 12 cm of head gives 30 cm in game.");
  });

  it("sends each slider's value as the runtime's edit and draws what comes back", async () => {
    await show();
    answers({ ...evenView(), neg: side([[20, 30]]), pos: side([[20, 30]]) });
    await slide("webcam-response-head", 20);
    expect(edits()).toEqual([["yaw", { kind: "set_reach", side: "neg", x: 20 }]]);
    expect(text()).toContain("Turn your head 20° either way and you look 30° in game.");
    expect(text()).toContain("1 point");
    answers({ ...evenView(), neg: side([[20, 120]]), pos: side([[20, 120]]) });
    await slide("webcam-response-game", 120);
    expect(edits()[1]).toEqual(["yaw", { kind: "set_look", side: "neg", shown: 120 }]);
    expect(text()).toContain("Turn your head 20° either way and you look 120° in game.");
  });

  it("stores the sensitivity as a setting of the axis", async () => {
    await show();
    await press("Roll");
    await slide("webcam-response-sensitivity", 2.5);
    expect(changeSetting).toHaveBeenLastCalledWith({ kind: "set", setting: { key: "webcam_response_sensitivity", value: { axis: "roll", value: 2.5 } } });
    expect(onWebcam).toHaveBeenLastCalledWith(idle);
    expect(button("Reset to default")).toBeUndefined();
    views.roll = { ...evenView(), sensitivity: 2.5, sensitivity_set: true };
    await press("Yaw");
    await press("Roll");
    await press("Reset to default");
    expect(changeSetting).toHaveBeenLastCalledWith({ kind: "reset", key: { key: "webcam_response_sensitivity", axis: "roll" } });
  });

  it("parts the two ways with Same both ways off, and then changes the side that is picked", async () => {
    await show();
    await press("Pitch");
    const toggle = () => container.querySelector<HTMLButtonElement>('[role="switch"]')!;
    expect(toggle().getAttribute("aria-checked")).toBe("true");
    expect(container.querySelector('[aria-label="Side to change"]')).toBeNull();
    const apart = { ...evenView(), linked: false, neg: side([[30, 90]]), pos: side([[30, 90]]) };
    answers(apart);
    await act(async () => toggle().click());
    expect(edits()).toEqual([["pitch", { kind: "set_linked", linked: false }]]);
    expect(toggle().getAttribute("aria-checked")).toBe("false");
    expect(handles()).toEqual(["neg 0 chosen", "pos 0"]);
    await press("Up");
    expect(handles()).toEqual(["neg 0", "pos 0 chosen"]);
    answers({ ...apart, pos: side([[30, 150]]) });
    await press("Look 150°");
    expect(edits()[1]).toEqual(["pitch", { kind: "look_preset", side: "pos", look: 150 }]);
    expect(text()).toContain("Down: 30° of head gives 90° in game. Up: 30° of head gives 150° in game.");
  });

  it("adds a point and selects it, and removes the selected one", async () => {
    await show();
    expect(button("Remove point").disabled).toBe(true);
    const two = { ...evenView(), neg: side([[15, 15], [30, 30]]), pos: side([[15, 15], [30, 30]]) };
    answers(two, 0);
    await press("Add a point");
    expect(edits()).toEqual([["yaw", { kind: "add_point", side: "neg" }]]);
    expect(handles()).toEqual(["neg 0 chosen", "neg 1", "pos 0 chosen", "pos 1"]);
    expect(text()).toContain("2 points");
    answers({ ...evenView(), neg: side([[30, 30]]), pos: side([[30, 30]]) }, 0);
    await press("Remove point");
    expect(edits()[1]).toEqual(["yaw", { kind: "remove_point", side: "neg", index: 0 }]);
    expect(handles()).toEqual(["neg 0 chosen", "pos 0 chosen"]);
    expect(button("Remove point").disabled).toBe(true);
    const full = side([[5, 5], [12, 12], [20, 20], [30, 30], [45, 45]]);
    views.pitch = { ...evenView(), neg: full, pos: full };
    await press("Pitch");
    expect(button("Add a point").disabled).toBe(true);
    expect(handles().filter((h) => h.endsWith("chosen"))).toEqual(["neg 4 chosen", "pos 4 chosen"]);
  });

  it("clears the side with Even, and offers the looks only where the head turns", async () => {
    views.yaw = { ...evenView(), neg: side([[30, 90]]), pos: side([[30, 90]]) };
    await show();
    answers(evenView());
    // The side's own Even, not the preset of that name.
    await act(async () => [...container.querySelectorAll<HTMLButtonElement>("button:not([role])")].find((b) => b.textContent === "Even")!.click());
    expect(edits()).toEqual([["yaw", { kind: "even", side: "neg" }]]);
    expect(text()).toContain("Even: the game turns 1x as far as your head at every angle.");
    expect(text()).toContain("0 points");
    answers({ ...evenView(), neg: side([[30, 90]]), pos: side([[30, 90]]) });
    await press("Look 90°");
    expect(edits()[1]).toEqual(["yaw", { kind: "look_preset", side: "neg", look: 90 }]);
    await press("Y");
    expect(button("Even")).toBeDefined();
    expect(button("Look 90°")).toBeUndefined();
    expect(text()).toContain("How far you move your head");
    expect(text()).toContain("How far you move in game");
  });

  it("selects the side of a handle that is pressed and moves it where it is dragged", async () => {
    const apart = { ...evenView(), linked: false, neg: side([[30, 30]]), pos: side([[30, 90]]) };
    views.pitch = apart;
    await show();
    await press("Pitch");
    const graph = container.querySelector<SVGSVGElement>('svg[role="img"]')!;
    graph.getBoundingClientRect = () => ({ left: 0, top: 0, width: 560, height: 240 }) as DOMRect;
    const handle = container.querySelector('[data-handle="pos 0"]')!;
    answers({ ...apart, pos: side([[22.5, 90]]) });
    await act(async () => {
      handle.dispatchEvent(new MouseEvent("pointerdown", { bubbles: true }));
      handle.dispatchEvent(new MouseEvent("pointermove", { bubbles: true, clientX: 420, clientY: 113 }));
    });
    expect(handles()).toEqual(["neg 0", "pos 0 chosen"]);
    expect(edits()).toEqual([["pitch", { kind: "move_point", side: "pos", index: 0, x: 22.5, shown_y: 90 }]]);
    await act(async () => void handle.dispatchEvent(new MouseEvent("pointerup", { bubbles: true })));
    await act(async () => void handle.dispatchEvent(new MouseEvent("pointermove", { bubbles: true, clientX: 300, clientY: 50 })));
    expect(edits()).toHaveLength(1);
  });

  it("shows where the head is on the curve while the webcam tracks, and how to see it while it does not", async () => {
    await show();
    expect(text()).toContain("Start tracking to see your head on the curve.");
    expect(button("Measure").disabled).toBe(true);
    expect(ipcMock.responsePoses).not.toHaveBeenCalled();
    views.pitch = { ...evenView(), neg: side([[30, 90]]), pos: side([[30, 90]]) };
    ipcMock.responsePoses.mockResolvedValue(poses("pitch", -12, -31.2));
    await show(running);
    await press("Pitch");
    expect(text()).toContain("Your head12° down");
    expect(text()).toContain("In game31° down");
    expect(text()).toContain("2.6x at this angle");
    expect(text()).not.toContain("Start tracking");
    const dot = container.querySelector("[data-live]")!;
    expect(Number(dot.getAttribute("cx"))).toBeLessThan(292);
    expect(button("Measure").disabled).toBe(false);
    ipcMock.responsePoses.mockResolvedValue(poses("pitch", 0.4, 0.4));
    await act(async () => new Promise((done) => setTimeout(done, 100)));
    expect(text()).toContain("Looking straight ahead");
  });

  it("draws nothing over the axis now shown when an edit to the one left behind answers late, and asks for no poses while folded away", async () => {
    let answer: (edited: Awaited<ReturnType<typeof editResponse>>) => void = () => undefined;
    vi.mocked(editResponse).mockReturnValueOnce(new Promise((done) => (answer = done)));
    await show();
    await press("Look 90°");
    await press("Pitch");
    await act(async () => answer({ settings: {} as never, response: { ...evenView(), neg: side([[30, 90]]), pos: side([[30, 90]]) }, select: 3 }));
    expect(text()).toContain("Even: the game turns 1x as far as your head at every angle.");
    expect(handles()).toEqual(["neg 0 chosen", "pos 0 chosen"]);
    await show(running, false);
    expect(ipcMock.responsePoses).not.toHaveBeenCalled();
  });

  it("turns the response on for other trackers, and then shows and measures the head of one with no webcam running", async () => {
    await show();
    const onOthers = () => container.querySelector<HTMLButtonElement>('[aria-labelledby="webcam-response-others"]')!;
    expect(text()).toContain("Use on other trackers too");
    expect(onOthers().getAttribute("aria-checked")).toBe("false");
    await show(idle, true, false, true);
    expect(text()).toContain('Turn on "Use on other trackers too" below to see your tracker on the curve.');
    await act(async () => onOthers().click());
    expect(vi.mocked(changeSetting).mock.calls).toEqual([[{ kind: "set", setting: { key: "tracker_response", value: true } }]]);
    expect(ipcMock.responsePoses).not.toHaveBeenCalled();
    ipcMock.responsePoses.mockResolvedValue(poses("yaw", 20, 60));
    await show(idle, true, true);
    expect(onOthers().getAttribute("aria-checked")).toBe("true");
    expect(text()).not.toContain("Start tracking");
    expect(container.querySelector("[data-live]")).not.toBeNull();
    expect(button("Measure").disabled).toBe(false);
  });

  it("measures how far the head goes each way and uses it both ways or each way", async () => {
    ipcMock.responsePoses.mockResolvedValue(poses("pitch", -3, -3));
    await show(running);
    await press("Pitch");
    await press("Measure");
    const dialog = () => document.querySelector('[role="dialog"]');
    expect(dialog()!.textContent).toContain("Look down, then up");
    expect(dialog()!.textContent).toContain("Go as far as is comfortable while you can still read your screen. The furthest point on each side is kept.");
    const head = async (at: number) => {
      ipcMock.responsePoses.mockResolvedValue(poses("pitch", at, at));
      await act(async () => new Promise((done) => setTimeout(done, 100)));
    };
    await head(-18.4);
    expect(button("Use 18° down, 0° up").disabled).toBe(true);
    expect(button("Use 0° both ways").disabled).toBe(true);
    await head(24.6);
    await head(3);
    expect(button("Use 18° down, 25° up").disabled).toBe(false);
    answers({ ...evenView(), neg: side([[18, 18]]), pos: side([[18, 18]]) });
    await press("Use 18° both ways");
    expect(edits()).toEqual([["pitch", { kind: "measure_both", neg: 18, pos: 25 }]]);
    expect(dialog()).toBeNull();

    await press("Measure");
    await head(-9);
    await head(7);
    await press("Start again");
    expect(button("Use 0° both ways").disabled).toBe(true);
    await head(-9);
    await head(7);
    answers({ ...evenView(), linked: false, neg: side([[9, 9]]), pos: side([[7, 7]]) });
    await press("Use 9° down, 7° up");
    expect(edits()[1]).toEqual(["pitch", { kind: "measure_each", neg: 9, pos: 7 }]);
    await press("Measure");
    await press("Cancel");
    expect(dialog()).toBeNull();
    expect(edits()).toHaveLength(2);
  });

  it("lists the runtime's presets with the one that is set selected, and sets all six axes with a press", async () => {
    views.yaw = { ...evenView(), neg: side([[15, 15], [30, 30]]), pos: side([[15, 15], [30, 30]]) };
    await show();
    await act(async () => void container.querySelector('[data-handle="neg 0"]')!.dispatchEvent(new MouseEvent("pointerdown", { bubbles: true })));
    expect(handles()).toEqual(["neg 0 chosen", "neg 1", "pos 0 chosen", "pos 1"]);
    const presets = () => [...container.querySelectorAll('[aria-label="Preset"] [role="radio"]')].map((r) => `${r.textContent}${r.getAttribute("aria-checked") === "true" ? " set" : ""}`);
    expect(presets()).toEqual(["Even set", "Cockpit", "Look behind"]);
    expect(text()).toContain("Every axis turns and moves the game as far as your head.");
    expect(text()).not.toContain("Custom");
    const cockpit = { ...evenView(), preset: "cockpit", neg: side([[14, 20], [28, 100]]), pos: side([[14, 20], [28, 100]]), can_reset_axis: true, can_reset_all: true };
    answers(cockpit);
    await act(async () => container.querySelectorAll<HTMLButtonElement>('[aria-label="Preset"] [role="radio"]')[1].click());
    expect(edits()).toEqual([["yaw", { kind: "apply_preset", preset: "cockpit" }]]);
    expect(changeSetting).not.toHaveBeenCalled();
    expect(presets()).toEqual(["Even", "Cockpit set", "Look behind"]);
    expect(text()).toContain("For flying and driving from a seat: a comfortable head turn looks out of the side window.");
    expect(handles()).toEqual(["neg 0", "neg 1 chosen", "pos 0", "pos 1 chosen"]);
    views.pitch = { ...evenView(), preset: "look-behind" };
    await press("Pitch");
    expect(presets()).toEqual(["Even", "Cockpit", "Look behind set"]);
    expect(text()).toContain("For combat flying: a comfortable head turn looks straight behind you.");
  });

  it("says Custom, with no preset selected, for curves that are no preset", async () => {
    views.yaw = { ...evenView(), preset: null, neg: side([[30, 75]]), pos: side([[30, 75]]) };
    await show();
    expect([...container.querySelectorAll('[aria-label="Preset"] [aria-checked="true"]')]).toEqual([]);
    expect(text()).toContain("Custom");
    expect(text()).toContain("Your own curves.");
    expect(button("Custom")).toBeUndefined();
  });

  it("resets this axis or all of them, and offers neither where nothing is set", async () => {
    await show();
    expect(button("Reset this axis").disabled).toBe(true);
    expect(button("Reset all axes").disabled).toBe(true);
    views.pitch = { ...evenView(), can_reset_all: true };
    await press("Pitch");
    expect(button("Reset this axis").disabled).toBe(true);
    expect(button("Reset all axes").disabled).toBe(false);
    views.roll = { ...evenView(), sensitivity: 2, sensitivity_set: true, neg: side([[30, 180]]), pos: side([[30, 180]]), preset: null, can_reset_axis: true, can_reset_all: true };
    await press("Roll");
    answers({ ...evenView(), can_reset_all: true });
    await press("Reset this axis");
    expect(edits()).toEqual([["roll", { kind: "reset_axis" }]]);
    expect(text()).toContain("Even: the game turns 1x as far as your head at every angle.");
    expect(button("Reset this axis").disabled).toBe(true);
    answers(evenView());
    await press("Reset all axes");
    expect(edits()[1]).toEqual(["roll", { kind: "reset_all" }]);
    expect(button("Reset all axes").disabled).toBe(true);
  });

  it("draws the axis again when another axis of the response changes, as the preset is said of all six", async () => {
    await show();
    expect(ipcMock.webcamResponse).toHaveBeenCalledTimes(1);
    views.yaw = { ...evenView(), preset: null, can_reset_all: true };
    const response = { ...evenResponse(), z: { sensitivity: 2, sensitivity_set: true, curve: { linked: true, pos: [], neg: [] } } };
    await show({ ...idle, settings: { response } } as unknown as WebcamView);
    expect(ipcMock.webcamResponse).toHaveBeenCalledTimes(2);
    expect(text()).toContain("Custom");
    expect(button("Reset all axes").disabled).toBe(false);
  });

  it("says why a preset was not saved and leaves the one that was set", async () => {
    await show();
    vi.mocked(editResponse).mockRejectedValueOnce("settings.toml could not be written");
    await act(async () => container.querySelectorAll<HTMLButtonElement>('[aria-label="Preset"] [role="radio"]')[1].click());
    expect(container.querySelector('[role="alert"]')!.textContent).toContain("settings.toml could not be written");
    expect(container.querySelector('[aria-label="Preset"] [aria-checked="true"]')!.textContent).toBe("Even");
  });

  it("says why an edit was not saved and leaves the axis as it was drawn", async () => {
    await show();
    vi.mocked(editResponse).mockRejectedValueOnce("settings.toml could not be written");
    await press("Look 90°");
    expect(container.querySelector('[role="alert"]')!.textContent).toContain("settings.toml could not be written");
    expect(text()).toContain("Even: the game turns 1x as far as your head at every angle.");
  });
});
