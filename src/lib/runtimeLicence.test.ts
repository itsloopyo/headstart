// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo
// @vitest-environment node

// headshot-runtime was MIT, and its models were under Model Licence 1.0, until 23 December 2026.
// A build must not carry either again. The submodule is read as it is checked out: the tip on a
// developer's machine, the pinned commit in CI and releases.
import { readFileSync } from "node:fs";
import { describe, expect, it } from "vitest";

const read = (path: string) => readFileSync(path, "utf8").replaceAll("\r\n", "\n");
const TITLE = "Headshot Runtime Licence, version ";
const MODELS = "../headshot-runtime/models/headshot/";

describe("headshot-runtime's licences", () => {
  const licence = read("headshot-runtime/LICENSE");
  const notices = read("THIRD-PARTY-NOTICES.md");

  it("the runtime is under the Headshot Runtime Licence, not MIT", () => {
    expect(licence).toMatch(/^# Headshot Runtime Licence, version \d+\.\d+$/m);
    expect(licence).not.toMatch(/^#* *(The )?MIT License/im);
  });

  it("the models are under version 1.1 of their licence or a later one", () => {
    const version = /^# Headshot Model Licence, version (\d+)\.(\d+)$/m.exec(read("headshot-runtime/models/headshot/LICENSE"));
    expect(version).not.toBeNull();
    const [major, minor] = version!.slice(1).map(Number);
    expect(major > 1 || (major === 1 && minor >= 1)).toBe(true);
  });

  it("the notices give the runtime's licence in full", () => {
    expect(licence).toContain(TITLE);
    expect(notices).toContain(licence.slice(licence.indexOf(TITLE)).trim());
  });

  it("the notices' table names the runtime's licence", () => {
    const rows = notices.split("\n").filter((line) => line.startsWith("| headshot-runtime "));
    expect(rows).toHaveLength(1);
    expect(rows[0].split("|")[3].trim()).toMatch(/^Headshot Runtime Licence, copyright itsloopyo/);
  });

  it("the installers carry the models' licence beside the models", () => {
    const { resources } = JSON.parse(read("src-tauri/tauri.conf.json")).bundle as { resources: Record<string, string> };
    const linux = JSON.parse(read("src-tauri/tauri.linux.conf.json")).bundle.resources as Record<string, string | null>;
    for (const bundled of [resources, { ...resources, ...linux }]) {
      const models = Object.entries(bundled).filter(([from, to]) => to !== null && from.startsWith(MODELS) && from.endsWith(".onnx"));
      expect(models.length).toBeGreaterThan(0);
      for (const [, to] of models) {
        expect(bundled[`${MODELS}LICENSE`]).toBe(`${to!.slice(0, to!.lastIndexOf("/"))}/LICENSE.txt`);
      }
    }
  });
});
