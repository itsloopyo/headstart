// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { describe, expect, it } from "vitest";
import type { GameRow } from "./ipc";
import { isUntested, profileRequest, starterProfile } from "./untested";

function row(profile: NonNullable<GameRow["info"]>["profile"], supported = true): GameRow {
  return {
    pid: 7,
    name: "Abzu-Win64-Shipping",
    title: "ABZU ",
    exe_path: "C:\\Games\\ABZU\\Abzu-Win64-Shipping.exe",
    engine: { engine: "unreal-engine", confidence: "high", evidence: ["executable name 'Abzu-Win64-Shipping.exe' (UE shipping pattern)"] },
    info: { engine: "unreal-engine", label: "Unreal Engine 4/5", supported, backend: "Unreal backend: reflection", profile, stereo: false },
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
  };
}

describe("isUntested", () => {
  it("is a supported game no profile names", () => {
    expect(isUntested(row({ state: "untested" }))).toBe(true);
    expect(isUntested(row({ state: "named", game: "ABZU" }))).toBe(false);
    expect(isUntested(row({ state: "pending", reason: "later" }))).toBe(false);
    expect(isUntested(row({ state: "untested" }, false))).toBe(false);
  });
});

describe("starterProfile", () => {
  it("names the game and the executable the backend picks it by", () => {
    expect(starterProfile(row({ state: "untested" }))).toBe(
      ["schema = 1", "", "[game]", 'name = "ABZU"', 'exe = "Abzu-Win64-Shipping.exe"'].join("\n"),
    );
  });

  it("carries the product name, the files beside the exe to pick from and the Steam app id", () => {
    const g = {
      ...row({ state: "untested" }),
      product_name: "AbzuGame",
      files: ["Abzu-Win64-Shipping.exe", "steam_api64.dll"],
      steam: { id: 728540, from: "D:\\SteamLibrary\\steamapps\\appmanifest_728540.acf" },
    };
    expect(starterProfile(g)).toBe(
      [
        "schema = 1",
        "",
        "[game]",
        'name = "ABZU"',
        'exe = "Abzu-Win64-Shipping.exe"',
        'product = "AbzuGame"',
        '# files = ["Abzu-Win64-Shipping.exe", "steam_api64.dll"]',
        "steam = 728540",
      ].join("\n"),
    );
  });

  it("escapes what TOML needs escaped", () => {
    const g = { ...row({ state: "untested" }), title: 'Say "Hi" \\o/' };
    expect(starterProfile(g)).toContain('name = "Say \\"Hi\\" \\\\o/"');
  });
});

describe("profileRequest", () => {
  it("names the game, its executable, engine, backend, evidence, log and a starter profile", () => {
    expect(profileRequest(row({ state: "untested" }), "C:\\Headstart\\UniversalHeadTracking.Abzu-Win64-Shipping.log")).toBe(
      [
        "Profile request: ABZU",
        "Executable: C:\\Games\\ABZU\\Abzu-Win64-Shipping.exe",
        "Engine: Unreal Engine 4/5",
        "Backend: Unreal backend: reflection",
        "Evidence: executable name 'Abzu-Win64-Shipping.exe' (UE shipping pattern)",
        "Backend log: C:\\Headstart\\UniversalHeadTracking.Abzu-Win64-Shipping.log",
        "",
        "Starter profile, Abzu-Win64-Shipping.toml in the backend's profiles folder:",
        "schema = 1",
        "",
        "[game]",
        'name = "ABZU"',
        'exe = "Abzu-Win64-Shipping.exe"',
      ].join("\n"),
    );
  });

  it("says which file the Steam app id was read from", () => {
    const g = { ...row({ state: "untested" }), steam: { id: 728540, from: "D:\\SteamLibrary\\steamapps\\appmanifest_728540.acf" } };
    expect(profileRequest(g, null)).toContain(
      [
        "Backend: Unreal backend: reflection",
        "Steam app id: 728540 (from D:\\SteamLibrary\\steamapps\\appmanifest_728540.acf)",
        "Evidence:",
      ].join("\n"),
    );
  });

  it("leaves out the log before the backend was loaded", () => {
    expect(profileRequest(row({ state: "untested" }), null)).not.toContain("Backend log");
  });
});
