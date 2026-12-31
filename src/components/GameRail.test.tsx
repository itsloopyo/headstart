// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// @vitest-environment jsdom
import { act } from "react";
import { createRoot, type Root } from "react-dom/client";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import type { GameRow } from "@/lib/ipc";
import { gamesTip, GameRail, udpTip } from "./GameRail";
import { GAMES_TIP_READ, VR_TIP_READ, resetTips, STEREO_TIP_READ, TIPS_READ, TRACKER_TIPS_READ, useTip } from "@/lib/tips";

(globalThis as { IS_REACT_ACT_ENVIRONMENT?: boolean }).IS_REACT_ACT_ENVIRONMENT = true;

let container: HTMLDivElement;
let root: Root;

beforeEach(() => {
  container = document.createElement("div");
  document.body.appendChild(container);
  root = createRoot(container);
  // The test environment's localStorage keeps nothing; the window's WebView2 one does. The
  // switches' bubbles count as read, and the recenter key's is passed in the tests that want the
  // Tracker button's.
  const kept = new Map<string, string>([[TIPS_READ, "1"], [STEREO_TIP_READ, "1"], [VR_TIP_READ, "1"]]);
  vi.stubGlobal("localStorage", { getItem: (k: string) => kept.get(k) ?? null, setItem: (k: string, v: string) => void kept.set(k, v) });
  resetTips();
});

afterEach(() => {
  vi.unstubAllGlobals();
  act(() => root.unmount());
  container.remove();
});

const game = (extra: Partial<GameRow> = {}): GameRow => ({
  pid: 4321,
  name: "FEAR",
  title: "F.E.A.R. v1.08",
  exe_path: "C:\\G\\FEAR.exe",
  engine: null,
  info: { engine: "lithtech", label: "LithTech", supported: true, backend: "lithtech", stereo: false, profile: { state: "named", game: "F.E.A.R." } },
  probe_error: null,
  backend_loaded: false,
  auto_note: null,
  installed_mod: null,
  parked: null,
  java_main: null,
  product_name: null,
  files: [],
  steam: null,
  package: null,
  ...extra,
});

/** Stands for the recenter key's bubble, which is drawn above the rail, not in it. */
function Advance() {
  const tour = useTip();
  return (
    <button type="button" data-advance onClick={tour.next}>
      {tour.tip}
    </button>
  );
}

const render = (g: GameRow) =>
  act(async () =>
    root.render(
      <>
        <Advance />
        <GameRail
          games={[g]}
          selected={null}
          onSelect={vi.fn()}
          loading={false}
          catalogShown={false}
          catalogNote=""
          onCatalog={vi.fn()}
          settingsShown={false}
          onSettings={vi.fn()}
          trackerShown={false}
          trackerNote=""
          onTracker={vi.fn()}
          supportShown={false}
          onSupport={vi.fn()}
          port={4242}
        />
      </>,
    ),
  );

const subtitle = () => container.querySelector("li button span.min-w-0 span.text-xs")!.textContent;

describe("GameRail", () => {
  it("puts a window with no profile under the other windows, whatever engine it seems to have", async () => {
    const opentrack = game({ name: "opentrack", title: "opentrack 2023.3.0", info: { engine: "openvr", label: "OpenVR", supported: false, backend: "", stereo: false, profile: null } });
    await render(opentrack);
    expect(container.textContent).not.toContain("Not supported yet");
    expect(container.textContent).not.toContain("opentrack");
    const show = [...container.querySelectorAll("button")].find((b) => b.textContent === "Show 1 other window")!;
    await act(async () => show.click());
    expect(container.textContent).toContain("opentrack");
  });

  it("marks a parked pre-release game as Pre-release, without the reason", async () => {
    const why = "Pre-release, parked until its profile is fixed: the gun swings";
    const info = { engine: "lithtech", label: "LithTech", supported: true, backend: "lithtech", stereo: false, profile: { state: "named" as const, game: "F.E.A.R.", prerelease: "the gun swings" } };
    await render(game({ info, parked: why, auto_note: why }));
    expect(subtitle()).toBe("Pre-release");
    expect(container.innerHTML).not.toContain("the gun swings");
  });

  it("marks a game no profile names as having none yet, or as untested in a development build", async () => {
    const why = "No profile names this game yet, so HeadStart does not turn head tracking on in it";
    const info = { engine: "lithtech", label: "LithTech", supported: true, backend: "lithtech", stereo: false, profile: { state: "untested" as const } };
    await render(game({ info, parked: why, auto_note: why }));
    expect(subtitle()).toBe("LithTech, no profile yet");
    await render(game({ info }));
    expect(subtitle()).toBe("LithTech, untested");
  });

  it("shows Auto head tracking's note for a game that is not parked", async () => {
    await render(game({ auto_note: "Auto head tracking turned it off" }));
    expect(subtitle()).toBe("Auto head tracking turned it off");
  });

  it("says head tracking is loaded, and untested where no profile names the game, and else names the engine", async () => {
    await render(game({ backend_loaded: true, auto_note: "Auto head tracking turned it on" }));
    expect(subtitle()).toBe("Head tracking loaded");
    const info = { engine: "lithtech", label: "LithTech", supported: true, backend: "lithtech", stereo: false, profile: { state: "untested" as const } };
    await render(game({ info, backend_loaded: true }));
    expect(subtitle()).toBe("Head tracking loaded, untested");
    await render(game());
    expect(subtitle()).toBe("LithTech");
    const byExe = { engine: "unknown", label: "Assassin's Creed Unity", supported: true, backend: "AnvilNext engine backend", stereo: false, profile: { state: "named" as const, game: "Assassin's Creed Unity" } };
    await render(game({ info: byExe }));
    expect(subtitle()).toBe("Head tracking is off");
    await render(game({ info: byExe, probe_error: "access denied" }));
    expect(subtitle()).toBe("Could not be read");
    await render(game({ info: byExe, installed_mod: "ACUHeadTracking.asi" }));
    expect(subtitle()).toBe("Assassin's Creed Unity");
    await render(game({ info: { ...byExe, supported: false, backend: "none", profile: null } }));
    await act(async () => [...container.querySelectorAll("button")].find((b) => b.textContent === "Show 1 other window")!.click());
    expect(subtitle()).toBe("Unknown engine");
    await act(async () => [...container.querySelectorAll("button")].find((b) => /^Hide/.test(b.textContent ?? ""))?.click());
    await render(game({ info: null }));
    await act(async () => [...container.querySelectorAll("button")].find((b) => b.textContent === "Show 1 other window")!.click());
    expect(subtitle()).toBe("Could not be read");
  });
});

describe("the rail's first-start bubbles", () => {
  const bubble = () => container.querySelector('[role="note"]');
  const page = (title: string) => [...container.querySelectorAll("button")].find((b) => b.querySelector("span.text-sm")?.textContent === title)!;
  const button = (text: string) => [...container.querySelectorAll("button")].find((b) => b.textContent === text)!;

  it("explains sending OpenTrack UDP at Tracker once the recenter key's bubble is passed, and remembers it", async () => {
    await render(game());
    // The recenter key's bubble is beside the key at the top of the rail, which this test does not draw.
    expect(bubble()).toBeNull();
    await act(async () => container.querySelector<HTMLButtonElement>("[data-advance]")!.click());
    expect(bubble()!.textContent).toContain(udpTip(4242));
    expect(bubble()!.textContent).toContain("2 of 3");
    expect(page("Tracker").parentElement!.contains(bubble())).toBe(true);
    expect(page("Settings").getAttribute("aria-describedby")).toBeNull();
    expect(localStorage.getItem(TRACKER_TIPS_READ)).toBeNull();
    await act(async () => button("Next").click());
    expect(localStorage.getItem(TRACKER_TIPS_READ)).toBe("1");
    expect(bubble()!.textContent).toContain(gamesTip());
    expect(bubble()!.textContent).toContain("3 of 3");
    expect(page("Games").parentElement!.contains(bubble())).toBe(true);
    expect(page("Games").getAttribute("aria-describedby")).toBe("rail-games-tip");
    expect(localStorage.getItem(GAMES_TIP_READ)).toBeNull();
    await act(async () => button("Got it").click());
    expect(bubble()).toBeNull();
    expect(localStorage.getItem(GAMES_TIP_READ)).toBe("1");
  });

  it("names the port to send to", () => {
    expect(udpTip(5000)).toContain("to 127.0.0.1, port 5000.");
  });
});
