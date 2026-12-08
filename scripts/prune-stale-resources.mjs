// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// Tauri copies each resource in tauri.conf.json into target/<profile>/ and never removes one
// the source no longer has, so a deleted profile stayed in the app Headstart runs from. This
// removes, from each copied folder, every file none of its sources has, and every backend
// folder the build no longer installs a manifest for. The debug build also copies the
// pre-release games from headstart-prerelease (scripts/prerelease.mjs), several sources into
// one installed folder; a release build, or a debug build on a machine without that
// repository, carries none of them, so any found there are removed.
import { existsSync, readFileSync, readdirSync, rmSync } from "node:fs";
import { join, relative, resolve } from "node:path";
import { debugResources, prereleasePresent, root } from "./prerelease.mjs";

const released = JSON.parse(readFileSync(join(root, "src-tauri", "tauri.conf.json"), "utf8")).bundle.resources;

function files(dir) {
  return readdirSync(dir, { recursive: true, withFileTypes: true })
    .filter((e) => e.isFile())
    .map((e) => relative(dir, join(e.parentPath, e.name)));
}

// Each installed folder and the source folders copied into it.
function folders(resources) {
  const out = new Map();
  for (const [from, to] of Object.entries(resources)) {
    if (!from.endsWith("/")) continue;
    out.set(to, [...(out.get(to) ?? []), resolve(root, "src-tauri", from)]);
  }
  return out;
}

for (const profile of ["release", "debug"]) {
  const out = join(root, "target", profile);
  if (!existsSync(out)) continue;
  const resources = profile === "debug" && prereleasePresent() ? { ...released, ...debugResources() } : released;
  const installed = new Set(Object.values(resources));
  const backends = join(out, "backend");
  if (existsSync(backends)) {
    for (const backend of readdirSync(backends, { withFileTypes: true })) {
      if (backend.isDirectory() && !installed.has(`backend/${backend.name}/manifest.toml`)) {
        rmSync(join(backends, backend.name), { recursive: true });
        console.log(`removed backend/${backend.name}, which this build does not install`);
      }
    }
  }
  for (const [to, sources] of folders(resources)) {
    const copied = join(out, to);
    if (!existsSync(copied)) continue;
    for (const file of files(copied)) {
      if (sources.some((source) => existsSync(join(source, file)))) continue;
      rmSync(join(copied, file));
      console.log(`removed ${join(to, file)}, which no folder copied into ${to} has`);
    }
  }
  // A backend's pre-release [[game]] tables are one file, so a folder's pruning never reaches
  // it, and one left behind would still claim its games.
  if (!existsSync(backends)) continue;
  for (const backend of readdirSync(backends, { withFileTypes: true })) {
    const file = `backend/${backend.name}/manifest.prerelease.toml`;
    if (backend.isDirectory() && existsSync(join(out, file)) && !installed.has(file)) {
      rmSync(join(out, file));
      console.log(`removed ${file}, which this build does not carry`);
    }
  }
}
