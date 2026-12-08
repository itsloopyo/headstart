// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { afterEach, describe, expect, it } from "vitest";
import safety from "../../locales/safety.json";
import { numTyped, parseNumber, safetyEnglish, say, setLanguage } from "./i18n";

afterEach(() => setLanguage("en"));

describe("parseNumber", () => {
  it.each([
    ["en", "1.5", 1.5],
    ["en", "1,5", 1.5],
    ["en", "0,125", 0.125],
    ["en", "1,000", null],
    ["de", "1,5", 1.5],
    ["de", "0.125", 0.125],
    ["de", "1,125", 1.125],
    ["de", "1.000", null],
    ["ja", "１．５", 1.5],
    ["de", "1.2,3", null],
    ["en", "", null],
    ["en", "1e-3", 0.001],
    ["de", "1,25E+2", 125],
    ["de", "8,05e-05", 0.0000805],
    ["en", "1,000e2", null],
    ["de", "1.000e2", null],
    ["en", "1e309", null],
    ["en", "9".repeat(400), null],
    ["en", "1e", null],
  ])("in %s reads %s as %s", (lang, typed, value) => {
    setLanguage(lang);
    expect(parseNumber(typed)).toBe(value);
  });

  it("reads back what a field shows", () => {
    for (const lang of ["en", "de", "ru", "th"]) {
      setLanguage(lang);
      for (const n of [0, 0.125, 1.125, 12.5, 1000, -3.25, 1e-30, 1.23456789e-20]) expect(parseNumber(numTyped(n)), `${n} in ${lang}`).toBe(n);
    }
  });
});

describe("safety text", () => {
  it("shows the English while a message inside it is unreviewed", () => {
    setLanguage("zh-CN");
    const reviewed = safety.reviewed as Record<string, Record<string, string>>;
    reviewed["zh-CN"] = { ...reviewed["zh-CN"], "auto.leaves_alone": "checked" };
    try {
      const why = { key: "guard.ships" as const, args: { anticheat: "BattlEye" } };
      expect(safetyEnglish("auto.leaves_alone", { why })).toContain("The game ships BattlEye");
      expect(safetyEnglish("auto.leaves_alone", { why: "a reason" })).toBeNull();
    } finally {
      delete reviewed["zh-CN"];
    }
  });
});

it("says a technical problem in English alone", () => {
  expect(say({ key: "error.other", detail: "disk full" })).toBe("disk full");
});
