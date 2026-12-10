// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { readFileSync } from "node:fs";
import { describe, expect, it } from "vitest";
// @ts-expect-error: a plain script, with no types.
import { engines, isEngineSource, parseTag, promotedEngines, rebuildReason, resources } from "../../scripts/content-release.mjs";

const conf = readFileSync("src-tauri/tauri.conf.json", "utf8");
const linuxConf = readFileSync("src-tauri/tauri.linux.conf.json", "utf8");

describe("content-release", () => {
  it("rebuilds the engines for what they are built from, and not for a profile", () => {
    for (const path of ["native/unity/src/main.cpp", "native/common/x.h", "managed/UniversalHeadTracking.Unity/Host.cs", "cameraunlock-core", "scripts/native.ps1", "native/CMakeLists.txt"]) {
      expect(isEngineSource(path), path).toBe(true);
    }
    for (const path of ["native/unity/profiles/Game.toml", "native/unity/manifest.toml", "native/unity/tests/a.cpp", "native/common/tests/b.h", "managed/UniversalHeadTracking.Unity.Tests/T.cs", "native/README.md", "src/App.tsx", "crates/headstart-core/src/lib.rs", "nativelike/x"]) {
      expect(isEngineSource(path), path).toBe(false);
    }
    expect(rebuildReason(["native/unity/profiles/A.toml", "src/App.tsx"], ["backend/a/A.dll"], ["backend/a/A.dll"])).toBeNull();
    expect(rebuildReason(["native/unity/src/a.cpp"], [], [])).toBe("native/unity/src/a.cpp changed");
  });

  it("rebuilds them for an engine no player has, and not for one that is gone", () => {
    expect(rebuildReason([], ["backend/a/A.dll"], ["backend/a/A.dll", "backend/b/B.dll"])).toBe("backend/b/B.dll is new");
    expect(rebuildReason([], ["backend/a/A.dll", "backend/b/B.dll"], ["backend/a/A.dll"])).toBeNull();
  });

  it("reads each system's engines from what its package holds", () => {
    const windows = engines(resources(conf, linuxConf, "windows"));
    const linux = engines(resources(conf, linuxConf, "linux"));
    expect(windows).toContain("backend/unity/host/");
    expect(windows).toContain("backend/bondi/UniversalHeadTracking.Bondi.x86.dll");
    expect(linux).not.toContain("backend/bondi/UniversalHeadTracking.Bondi.x86.dll");
    expect(windows.filter((f: string) => /toml|profiles|webcam|headstart-cli/.test(f))).toEqual([]);
  });

  it("builds on the newest promoted engines before it", () => {
    const release = (tag_name: string, over = {}) => ({ tag_name, prerelease: false, draft: false, assets: [{ name: "engines-windows.pack" }], ...over });
    const releases = [
      release("content-0.0.6-r2"),
      release("content-0.0.6-r10", { prerelease: true }),
      release("content-0.0.6-r9", { assets: [{ name: "profiles-windows.pack" }] }),
      release("content-0.0.6-r3"),
      release("content-0.0.6-r12"),
      release("content-0.0.5-r8"),
      release("v0.0.6"),
    ];
    expect(promotedEngines(releases, "0.0.6", 11)).toBe(3);
    expect(promotedEngines(releases, "0.0.6", 2)).toBeNull();
  });

  it("takes only a content tag", () => {
    expect(parseTag("content-0.0.6-r12")).toEqual({ tag: "content-0.0.6-r12", app: "0.0.6", revision: 12 });
    for (const tag of ["v0.0.6", "content-0.0.6-r0", "content-0.0.6-r01", "content-0.0.6", "content-0.0.6-r1x", undefined]) {
      expect(() => parseTag(tag)).toThrow("is not content-X.Y.Z-rN");
    }
  });
});
