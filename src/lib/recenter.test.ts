// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { readFileSync } from "node:fs";
import { describe, expect, it } from "vitest";
import { clashText, clashes, findClash, fires, keyText, parseKeyText } from "./recenter";

const b = (text: string) => parseKeyText(text)[0];

describe("the recenter key", () => {
  it("reads and writes the in-game keys' list syntax, empty for no key", () => {
    expect(parseKeyText("Home, Ctrl+Shift+R")).toEqual([
      { modifiers: [], key: "Home" },
      { modifiers: ["Ctrl", "Shift"], key: "R" },
    ]);
    expect(parseKeyText("")).toEqual([]);
    expect(keyText(parseKeyText("Home, Ctrl+Shift+R"))).toBe("Home, Ctrl+Shift+R");
    expect(keyText([])).toBe("");
  });

  it("fires the way core's BindingFires does", () => {
    expect(fires([], [])).toBe(true);
    expect(fires([], ["Shift"])).toBe(true);
    expect(fires([], ["Ctrl", "Shift"])).toBe(false);
    expect(fires(["Ctrl"], ["Ctrl", "Shift"])).toBe(true);
    expect(fires(["Ctrl", "Shift"], ["Ctrl"])).toBe(false);
  });

  it("clashes when one press fires both, either way round", () => {
    expect(clashes(b("Ctrl+End"), b("End"))).toBe(true);
    expect(clashes(b("End"), b("Ctrl+End"))).toBe(true);
    expect(clashes(b("Ctrl+Shift+End"), b("End"))).toBe(false);
    expect(clashes(b("Home"), b("End"))).toBe(false);
  });

  it("names the row it clashes with and what that key does", () => {
    const clash = findClash(parseKeyText("F9, End"), [
      { id: "YawModeKey", bindings: parseKeyText("Ctrl+Shift+End") },
      { id: "ToggleKey", bindings: parseKeyText("Ctrl+Shift+Y, End") },
    ]);
    expect(clash).toEqual({ id: "ToggleKey", binding: b("End") });
    expect(clashText(clash!, "defaults")).toBe("End is also the key that turns head tracking on and off, so in a game a press of it recenters the webcam too.");
    expect(clashText(clash!, "game")).toBe("End is also the key that turns head tracking on and off, set for this game, so in this game a press of it recenters the webcam too.");
    expect(findClash(parseKeyText("Home"), [{ id: "ToggleKey", bindings: parseKeyText("End") }])).toBeNull();
  });

  it("has words for every canonical hotkey row in core's schema", () => {
    const schema = JSON.parse(readFileSync("cameraunlock-core/data/config-schema.json", "utf8"));
    const rows = schema.concepts as { id: string; codec?: string; canonical?: boolean }[];
    const hotkeys = rows.filter((r) => r.codec === "hotkey" && r.canonical);
    expect(hotkeys.length).toBeGreaterThan(0);
    for (const r of hotkeys) {
      for (const where of ["defaults", "game"] as const) expect(() => clashText({ id: r.id, binding: b("End") }, where), r.id).not.toThrow();
    }
  });
});
