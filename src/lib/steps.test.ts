// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { describe, expect, it } from "vitest";
import { backendSteps } from "./steps";

const log = "game.log";

describe("backendSteps", () => {
  it("waits on everything before the backend is loaded", () => {
    const s = backendSteps({ loaded: false, status: null, log, play_picks_renderer: false, closed: null });
    expect(s.map((x) => x.state)).toEqual(["waiting", "waiting", "waiting"]);
  });

  it("shows discovery in progress", () => {
    const s = backendSteps({ loaded: true, status: { phase: { state: "discovering" }, view: null, last_line: null, features: [] }, log, play_picks_renderer: false, closed: null });
    expect(s.map((x) => x.state)).toEqual(["done", "active", "waiting"]);
  });

  it("keeps looking, with the backend's reason, when an attempt stops", () => {
    const s = backendSteps({
      loaded: true,
      status: { phase: { state: "stopped", reason: "no name table found" }, view: null, last_line: null, features: [] },
      log,
      play_picks_renderer: false, closed: null,
    });
    expect(s[1]).toMatchObject({ state: "active", detail: "no name table found" });
    expect(s[2].state).toBe("waiting");
  });

  it("fails on a fatal error", () => {
    const s = backendSteps({
      loaded: true,
      status: { phase: { state: "fatal", reason: "bad pointer" }, view: null, last_line: null, features: [] },
      log,
      play_picks_renderer: false, closed: null,
    });
    expect(s[1]).toMatchObject({ state: "failed", detail: "bad pointer" });
  });

  it("is done once the pose is applied, and explains a clean view", () => {
    const applied = backendSteps({
      loaded: true,
      status: { phase: { state: "running" }, view: { state: "applied" }, last_line: null, features: [] },
      log,
      play_picks_renderer: false, closed: null,
    });
    expect(applied.map((x) => x.state)).toEqual(["done", "done", "done"]);
    const clean = backendSteps({
      loaded: true,
      status: { phase: { state: "running" }, view: { state: "clean", reason: "a menu is open", why: "menu" }, last_line: null, features: [] },
      log,
      play_picks_renderer: false, closed: null,
    });
    expect(clean[2]).toEqual({ id: "pose", title: "step.pose.clean", state: "active", why: "status.why.menu", detail: undefined });
    const other = backendSteps({
      loaded: true,
      status: { phase: { state: "running" }, view: { state: "clean", reason: "the moon is full", why: "other" }, last_line: null, features: [] },
      log,
      play_picks_renderer: false, closed: null,
    });
    expect(other[2]).toMatchObject({ why: "status.why.other", detail: "the moon is full" });
    const inside = backendSteps({
      loaded: true,
      status: { phase: { state: "running" }, view: { state: "clean", reason: "the player's head is in the game itself", why: "inside" }, last_line: null, features: [] },
      log,
      play_picks_renderer: false, closed: null,
    });
    expect(inside[2]).toEqual({ id: "pose", title: "step.pose.on", state: "done", why: "status.why.inside" });
  });
});
