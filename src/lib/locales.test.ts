// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { existsSync, readFileSync } from "node:fs";
import { describe, expect, it } from "vitest";
import list from "../../locales/languages.json";
import tauri from "../../src-tauri/tauri.conf.json";
// @ts-expect-error a script
import * as locales from "../../scripts/locales.mjs";

const sources = {
  ...import.meta.glob<string>(["../**/*.{ts,tsx}", "!../**/*.test.*"], { eager: true, query: "?raw", import: "default" }),
  ...import.meta.glob<string>(["../../src-tauri/src/**/*.rs", "../../crates/*/src/**/*.rs"], { eager: true, query: "?raw", import: "default" }),
};

it("checks placeholders in each plural form, allowing a count implied by the wording", () => {
  const texts = locales.translation("fr");
  expect(locales.problems("fr", texts)).toEqual([]);
  texts["oldmod.files"].one = "Son fichier";
  expect(locales.problems("fr", texts)).toContain("oldmod.files has a form missing {place}");
  texts["oldmod.files"].other = "Ses fichiers ({place})";
  expect(locales.problems("fr", texts)).toContain("oldmod.files has a form missing {count}");
});

it("says an old mod is in the way in two sentences at most, with nothing about ports", () => {
  const en = locales.english();
  for (const key of ["oldmod.rust.installed", "oldmod.rust.both_loaded"]) {
    expect(en[key]).not.toMatch(/\bport\b/i);
    expect(en[key].match(/\.(\s|$)/g).length).toBeLessThanOrEqual(2);
  }
});

const supported = () => locales.readme().split("## Supported games")[1].split("</details>")[0].match(/^- .+$/gm).length;

it("says in the README how many games it lists", () => {
  expect(locales.readme()).toContain(`[${supported()} supported games]`);
  expect(locales.readme()).toContain(`All ${supported()} games`);
});

describe.each(locales.languages() as string[])("%s", (lang) => {
  it("has every key, placeholder and plural form, of the English as it is now", () => {
    expect(locales.problems(lang)).toEqual([]);
  });

  it("has a README, of the English as it is now, linked from it", () => {
    expect(existsSync(`docs/readme/README.${lang}.md`)).toBe(true);
    const link = readFileSync(`docs/readme/README.${lang}.md`, "utf8").match(/\[[^\]]*\d[^\]]*\]\(\.\.\/\.\.\/README\.md#supported-games\)/)?.[0];
    expect(link?.match(/\d+/)?.[0]).toBe(String(supported()));
    expect(locales.readme()).toContain(`](docs/readme/README.${lang}.md)`);
    expect(locales.stamps(lang)[locales.README], `README.md changed since docs/readme/README.${lang}.md was translated (then node scripts/locales.mjs stamp ${lang} README.md)`).toBe(
      locales.hash(locales.readmeSource()),
    );
  });

  it("has no review of safety text that changed since", () => {
    const { keys, reviewed } = locales.safety();
    const there = locales.translation(lang);
    for (const [key, of] of Object.entries(reviewed[lang] ?? {})) {
      expect(keys).toContain(key);
      expect(of, `${key} changed since a native speaker checked it`).toBe(locales.hash(there[key]));
    }
  });
});

describe("the installer", () => {
  it("has its messages in every language", () => {
    expect(readFileSync(locales.installerFile, "utf8").replace(/\r\n/g, "\n"), "run node scripts/locales.mjs installer").toBe(locales.installer());
  });

  it("starts its messages in English, for anyone else, and ends them in English, for the version info", () => {
    const strings = (locales.installer() as string).split("\n").filter((line) => line.startsWith("LangString "));
    expect(strings[0].split(" ")[2]).toBe("1033");
    expect(strings[strings.length - 1].split(" ")[2]).toBe("1033");
    expect(new Set(strings.map((line) => line.split('"')[0])).size).toBe(strings.length);
  });

  it("holds every language, with English first for anyone else", () => {
    const { languages, displayLanguageSelector } = tauri.bundle.windows.nsis;
    expect(languages).toEqual(list.map((l) => l.nsis));
    expect(displayLanguageSelector).toBe(false);
  });
});

describe("the English", () => {
  it("is all used", () => {
    const all = Object.values(sources).join("\n");
    const made = ["installer.", ...[...all.matchAll(/`([a-z][\w.]*\.)\$\{/g)].map((m) => m[1])];
    const unused = Object.keys(locales.english()).filter((k) => !all.includes(`"${k}"`) && !made.some((p) => k.startsWith(p)));
    expect(unused).toEqual([]);
  });

  it("has the safety text", () => {
    for (const key of locales.safety().keys) expect(Object.keys(locales.english())).toContain(key);
  });

  it("has only keys and no stray files", () => {
    const codes = [...locales.languages(), "en", "languages", "safety"].map((c: string) => `${c}.json`);
    expect(locales.files().filter((f: string) => !codes.includes(f))).toEqual([]);
  });
});
