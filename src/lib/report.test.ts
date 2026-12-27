// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { describe, expect, it } from "vitest";
import type { GameRow, GameStatus, ReportFiles } from "./ipc";
import { problemReport } from "./report";

const game: GameRow = {
  pid: 7,
  name: "Abzu-Win64-Shipping",
  title: "ABZU ",
  exe_path: "C:\\Games\\ABZU\\Abzu-Win64-Shipping.exe",
  engine: null,
  info: { engine: "unreal-engine", label: "Unreal Engine 4/5", supported: true, backend: "Unreal backend: reflection", stereo: false, profile: { state: "named", game: "ABZU" } },
  probe_error: null,
  backend_loaded: true,
  auto_note: null,
  installed_mod: null,
  parked: null,
  java_main: null,
  product_name: null,
  files: [],
  steam: { id: 728540, from: "D:\\SteamLibrary\\steamapps\\appmanifest_728540.acf" },
  package: null,
};

const status: GameStatus = {
  loaded: true,
  play_picks_renderer: false, closed: null,
  log: "C:\\Logs\\Abzu-Win64-Shipping.log",
  status: {
    phase: { state: "running" },
    view: null,
    last_line: "backend: running, tracking on",
    features: [
      { name: "head", off: null, why: null, renderer: null, failed: false },
      { name: "crosshair", off: "none: ABZU has no crosshair", why: null, renderer: null, failed: false },
    ],
  },
};

const files: ReportFiles = {
  version: "0.1.0",
  exe: "C:\\Games\\ABZU\\Abzu-Win64-Shipping.exe",
  dll: "C:\\Headstart\\backend\\unreal\\UniversalHeadTracking.Unreal.dll",
  dll_written_ms: Date.UTC(2026, 10, 8, 9, 30, 0),
  profile: "C:\\Headstart\\backend\\unreal\\profiles\\Abzu-Win64-Shipping.toml",
  options_path: "C:\\Roaming\\games\\Abzu-Win64-Shipping.ini",
  options: "[View]\r\nGameFov = 80\r\n",
  log: "C:\\Logs\\Abzu-Win64-Shipping.log",
  log_tail: ["backend: loaded", "backend: running, tracking on"],
};

describe("problemReport", () => {
  it("names the builds, the profile, the features, the options and the end of the log", () => {
    expect(problemReport(game, status, files)).toBe(
      [
        "Problem report: ABZU",
        "What happened: ",
        "",
        "HeadStart: 0.1.0",
        "Executable: C:\\Games\\ABZU\\Abzu-Win64-Shipping.exe",
        "Engine: Unreal Engine 4/5",
        "Backend: Unreal backend: reflection",
        "Backend DLL: C:\\Headstart\\backend\\unreal\\UniversalHeadTracking.Unreal.dll, written 2026-11-08T09:30:00.000Z",
        "Profile: C:\\Headstart\\backend\\unreal\\profiles\\Abzu-Win64-Shipping.toml",
        "Steam app id: 728540",
        "Features:",
        "  head: on",
        "  crosshair: off: none: ABZU has no crosshair",
        "",
        "Options file: C:\\Roaming\\games\\Abzu-Win64-Shipping.ini",
        "```ini",
        "[View]",
        "GameFov = 80",
        "```",
        "",
        "Backend log: C:\\Logs\\Abzu-Win64-Shipping.log",
        "Its last 2 lines:",
        "```",
        "backend: loaded",
        "backend: running, tracking on",
        "```",
      ].join("\n"),
    );
  });

  it("says when the options file or the log is not there yet", () => {
    const text = problemReport({ ...game, steam: null }, { ...status, status: null }, { ...files, options: null, log_tail: null });
    expect(text).toContain("Options file: C:\\Roaming\\games\\Abzu-Win64-Shipping.ini\n(not written yet)");
    expect(text).toContain("(the backend has written no log)");
    expect(text).not.toContain("Steam app id");
    expect(text).not.toContain("Features:");
  });
});
