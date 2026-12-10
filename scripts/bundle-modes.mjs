// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// Tauri runs this on Linux after it builds Headstart and before it packs the bundles
// (beforeBundleCommand in src-tauri/tauri.linux.conf.json). The .rpm takes each file's mode from
// the build tree, where the .deb sets its own, so with a umask of 002 the .rpm's root-owned files
// (the headstart-cli pkexec runs as root among them) would be group-writable. This takes write
// away from group and others on every file the bundles carry. The files Tauri writes itself while
// bundling (the .desktop file) take the umask, which `pixi run package` sets to 022.

import { chmodSync, existsSync, lstatSync, readdirSync, readFileSync } from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

const root = path.join(path.dirname(fileURLToPath(import.meta.url)), "..");
const tauri = path.join(root, "src-tauri");
const config = (name) => JSON.parse(readFileSync(path.join(tauri, name), "utf8"));

const sources = new Set([path.join(root, "target/release/headstart"), path.join(tauri, "linux"), path.join(tauri, "icons")]);
for (const name of ["tauri.conf.json", "tauri.linux.conf.json"]) {
  for (const from of Object.keys(config(name).bundle?.resources ?? {})) {
    sources.add(path.resolve(tauri, from));
  }
}

function tighten(p) {
  const stat = lstatSync(p);
  if (stat.isSymbolicLink()) return;
  if (stat.mode & 0o022) chmodSync(p, stat.mode & 0o7755);
  if (stat.isDirectory()) for (const entry of readdirSync(p)) tighten(path.join(p, entry));
}

for (const p of sources) {
  if (existsSync(p)) tighten(p);
}
