// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// @vitest-environment jsdom
import { act } from "react";
import { createRoot, type Root } from "react-dom/client";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import type { PortError, TrackerSmoothing, TrackerView } from "@/lib/ipc";
import { TrackerChip } from "./TrackerChip";
import { Connection } from "./Connection";

const changeSetting = vi.hoisted(() => vi.fn());
vi.mock("@/lib/settings", () => ({ changeSetting }));
const retryTracker = vi.hoisted(() => vi.fn());
vi.mock("@/lib/ipc", () => ({ ipc: { retryTracker } }));

(globalThis as { IS_REACT_ACT_ENVIRONMENT?: boolean }).IS_REACT_ACT_ENVIRONMENT = true;

let container: HTMLDivElement;
let root: Root;

beforeEach(() => {
  container = document.createElement("div");
  document.body.appendChild(container);
  root = createRoot(container);
});

afterEach(() => {
  act(() => root.unmount());
  container.remove();
});

const base: TrackerView = { port: 4242, error: null, stopped: false, for_page: false, idle: false, state: null, players: [], smoothing_error: null };
const receiving = (live: boolean) => ({
  port: 4242,
  pose: null,
  packets: 10,
  live,
  recenters: 0,
  short_datagrams: 0,
  source: "192.168.1.30:51000",
  forward_ports: [],
});
const held = (port: number): PortError => ({
  port,
  kind: "in_use",
  owner: { pid: 812, exe: "opentrack.exe" },
  who: "program",
  advice: "close_or_change",
  detail: "Only one usage of each socket address is normally permitted. (os error 10048)",
});
const unsmoothed: TrackerSmoothing = { players: [], amount: 0.15, set: { players: false, amount: false } };

describe("the title bar's tracker status", () => {
  it.each([
    ["Tracking stopped", { ...base, stopped: true }, false],
    ["Waiting for a game", { ...base, idle: true }, false],
    ["Port in use", { ...base, error: held(4242) }, false],
    ["Tracker live", { ...base, state: receiving(true) }, false],
    ["Webcam live", { ...base, state: receiving(true) }, true],
    ["Waiting for tracker", { ...base, state: receiving(false) }, false],
    ["Waiting for webcam", base, true],
  ] as const)("reads %s", (label, tracker, webcam) => {
    act(() => root.render(<TrackerChip tracker={tracker} webcam={webcam} onOpen={vi.fn()} />));
    expect(container.textContent).toBe(label);
  });

  it("says what holds the port and what to do in its title, once", () => {
    act(() => root.render(<TrackerChip tracker={{ ...base, error: held(4242) }} webcam={false} onOpen={vi.fn()} />));
    const pill = container.querySelector("button")!;
    const said =
      "opentrack.exe (PID 812) is using UDP port 4242. Close it and press Try again on the Tracker page, or change the port there and in your tracker. Open the Tracker page.";
    expect(pill.title).toBe(said);
    expect(pill.getAttribute("aria-label")).toBe(`Port in use. ${said}`);
  });

  it.each([
    ["live", { ...base, state: receiving(true) }],
    ["stopped", { ...base, stopped: true }],
    ["idle", { ...base, idle: true }],
    ["port in use", { ...base, error: held(4242) }],
  ] as const)("only reports while %s: no port field and no Stop, and a click opens the Tracker page", (_, tracker) => {
    const onOpen = vi.fn();
    act(() => root.render(<TrackerChip tracker={tracker} webcam={false} onOpen={onOpen} />));
    expect(container.querySelector("input")).toBeNull();
    expect(container.querySelectorAll("button")).toHaveLength(1);
    expect(container.textContent).not.toMatch(/Stop |Start|UDP/);
    const pill = container.querySelector("button")!;
    expect(pill.getAttribute("aria-label")).toMatch(/Open the Tracker page\.$/);
    act(() => pill.click());
    expect(onOpen).toHaveBeenCalledTimes(1);
  });

  it("names the sender in its tooltip", () => {
    act(() => root.render(<TrackerChip tracker={{ ...base, state: receiving(true) }} webcam={false} onOpen={vi.fn()} />));
    expect(container.querySelector("button")!.title).toBe("Sending from 192.168.1.30:51000. Open the Tracker page.");
  });
});

describe("the Tracker page's Connection section", () => {
  const render = (
    tracker: TrackerView,
    onPort = vi.fn().mockResolvedValue(undefined),
    onTracking = vi.fn().mockResolvedValue(undefined),
    smoothing = unsmoothed,
    webcam = false,
  ) =>
    act(() =>
      root.render(
        <Connection
          tracker={tracker}
          rate={null}
          webcam={webcam}
          portSet={false}
          smoothing={smoothing}
          onPort={onPort}
          onResetPort={vi.fn()}
          onTracking={onTracking}
        />,
      ),
    );

  const input = () => container.querySelector<HTMLInputElement>("#tracker-port")!;
  const type = (v: string) =>
    act(() => {
      const set = Object.getOwnPropertyDescriptor(HTMLInputElement.prototype, "value")!.set!;
      set.call(input(), v);
      input().dispatchEvent(new Event("input", { bubbles: true }));
    });
  const submit = () => act(async () => container.querySelector("form")!.requestSubmit());

  it("changes the port, and refuses one players two to eight have no room after", async () => {
    const onPort = vi.fn().mockResolvedValue(undefined);
    render(base, onPort);
    type("65529");
    await submit();
    expect(onPort).not.toHaveBeenCalled();
    expect(container.querySelector("[role=alert]")!.textContent).toContain("from 1 to 65528");
    expect(input().getAttribute("aria-invalid")).toBe("true");
    type("5000");
    await submit();
    expect(onPort).toHaveBeenCalledWith(5000);
    expect(input().value).toBe("4242");
    expect(document.activeElement).toBe(input());
  });

  it("keeps a typed port when the save fails, and through Stop", async () => {
    const onPort = vi.fn().mockRejectedValue("the tracker port is refused");
    const onTracking = vi.fn().mockResolvedValue(undefined);
    render(base, onPort, onTracking);
    type("5000");
    await submit();
    expect(input().value).toBe("5000");
    expect(container.textContent).toContain("the tracker port is refused");
    await act(async () => [...container.querySelectorAll("button")].find((b) => b.textContent === "Stop tracking")!.click());
    expect(input().value).toBe("5000");
  });

  it("does not send the port it already has", async () => {
    const onPort = vi.fn().mockResolvedValue(undefined);
    render(base, onPort);
    type("4242");
    await submit();
    expect(onPort).not.toHaveBeenCalled();
  });

  it("stops and starts tracking, saying the port is freed", async () => {
    const onTracking = vi.fn().mockResolvedValue(undefined);
    render(base, undefined, onTracking);
    expect(container.textContent).toContain("Stop tracking frees UDP port 4242");
    await act(async () => [...container.querySelectorAll("button")].find((b) => b.textContent === "Stop tracking")!.click());
    expect(onTracking).toHaveBeenCalledWith(false);
    render({ ...base, stopped: true }, undefined, onTracking);
    await act(async () => [...container.querySelectorAll("button")].find((b) => b.textContent === "Start tracking")!.click());
    expect(onTracking).toHaveBeenCalledWith(true);
  });

  it("names the program holding the port, says what to do, keeps what Windows said, and tries again", async () => {
    retryTracker.mockResolvedValue(base);
    render({ ...base, error: held(4242) });
    const alert = container.querySelector('[role="alert"]')!;
    expect(alert.textContent).toBe(
      "opentrack.exe (PID 812) is using UDP port 4242. Close it and press Try again, or change the port here and in your tracker.",
    );
    expect(container.textContent).toContain("Windows said: Only one usage of each socket address is normally permitted. (os error 10048)");
    const retry = [...container.querySelectorAll("button")].find((b) => b.textContent === "Try again")!;
    await act(async () => retry.click());
    expect(retryTracker).toHaveBeenCalledTimes(1);
  });

  it("offers Try again when only a player's port failed, and not when nothing failed", () => {
    render(base);
    expect([...container.querySelectorAll("button")].some((b) => b.textContent === "Try again")).toBe(false);
    render({ ...base, players: [{ player: 2, port: 4243, live: false, short_datagrams: 0, error: held(4243) }] });
    expect(container.querySelector('[role="alert"]')).toBeNull();
    expect([...container.querySelectorAll("button")].some((b) => b.textContent === "Try again")).toBe(true);
  });

  it("lists players two to eight with their ports and state", () => {
    render({
      ...base,
      players: [
        { player: 2, port: 4243, live: true, short_datagrams: 0, error: null },
        { player: 3, port: 4244, live: false, short_datagrams: 0, error: held(4244) },
        { player: 4, port: 4245, live: false, short_datagrams: 2, error: null },
      ],
    });
    const text = container.textContent!;
    expect(text).toContain("Player 2UDP 4243Tracker live");
    expect(text).toContain(
      "Player 3UDP 4244opentrack.exe (PID 812) is using UDP port 4244. Close it and press Try again, or change the port here and in your tracker.",
    );
    expect(text).toContain("Player 4UDP 4245Waiting(2 datagrams were too short to be an OpenTrack packet and dropped.)");
    expect(container.querySelectorAll("li")).toHaveLength(3);
  });

  it("says a player's port is closed while stopped or while Auto head tracking has no game on", () => {
    const players = [{ player: 2, port: 4243, live: false, short_datagrams: 0, error: null }];
    render({ ...base, stopped: true, players });
    expect(container.textContent).toContain("Player 2UDP 4243Stopped");
    render({ ...base, idle: true, players });
    expect(container.textContent).toContain("Player 2UDP 4243Opens when a game has head tracking on");
  });

  it("turns smoothing on per player, with one amount for all of them shown beside player one's, and says to leave it off for a smoothed tracker", async () => {
    changeSetting.mockReset().mockResolvedValue(undefined);
    const players = [2, 3].map((player) => ({ player, port: 4241 + player, live: false, short_datagrams: 0, error: null }));
    render({ ...base, players });
    expect(container.textContent).toContain("Leave this off if your tracker already does its own smoothing.");
    // Shown with nothing smoothed too, so it does not appear out of nowhere when a player's switch goes on.
    expect(container.querySelector("#tracker-smoothing-amount")).not.toBeNull();
    expect(container.textContent).toContain("This amount is used for every player you smooth.");
    const own = container.querySelector<HTMLButtonElement>('[role="switch"][aria-labelledby="smooth-player-1"]')!;
    await act(async () => own.click());
    expect(changeSetting).toHaveBeenLastCalledWith({ kind: "set", setting: { key: "tracker_smoothing_player", value: { player: 1, on: true } } });
    const third = container.querySelector<HTMLButtonElement>(`[aria-label="Smooth player 3's tracker"]`)!;
    await act(async () => third.click());
    expect(changeSetting).toHaveBeenLastCalledWith({ kind: "set", setting: { key: "tracker_smoothing_player", value: { player: 3, on: true } } });

    render({ ...base, players }, undefined, undefined, { players: [3], amount: 0.6, set: { players: true, amount: true } });
    expect(container.querySelector(`[aria-label="Smooth player 3's tracker"]`)!.getAttribute("aria-checked")).toBe("true");
    expect(container.querySelector("#tracker-smoothing-amount")).not.toBeNull();
  });

  it("holds player one's switch while the webcam runs, since the webcam smooths its own pose", () => {
    render({ ...base, state: receiving(true) }, undefined, undefined, unsmoothed, true);
    const own = container.querySelector<HTMLButtonElement>('[role="switch"][aria-labelledby="smooth-player-1"]')!;
    expect(own.disabled).toBe(true);
    expect(container.textContent).toContain("The webcam has its own smoothing");
  });

  it("shows the datagrams dropped as too short, and a smoothing write that failed", () => {
    render({ ...base, state: { ...receiving(true), short_datagrams: 1 }, smoothing_error: "HeadStart could not write the tracker smoothing into a.ini (denied)" });
    expect(container.textContent).toContain("1 datagram was too short to be an OpenTrack packet and dropped.");
    expect(container.querySelector('[role="alert"]')!.textContent).toContain("could not write the tracker smoothing");
  });
});
