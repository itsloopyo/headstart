// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// Pre-release games live in the private itsloopyo/headstart-prerelease repository, cloned
// beside the main checkout, laid out as native/ is here: native/<backend>/profiles/*.toml
// and native/<backend>/manifest.prerelease.toml (the backend's [[game]] tables for them).
// Only the debug build carries them. `node scripts/prerelease.mjs config` writes the Tauri
// config the debug build and `pixi run dev` merge over tauri.conf.json: the resources of
// tauri.prerelease.conf.json (backends whose games are all pre-release, which a release
// build would refuse) and each private profiles folder and [[game]] file, installed beside
// its backend's manifest. crates/headstart-core/src/shipped.rs finds the repository the
// same way for the tests.
import { execFileSync } from "node:child_process";
import { existsSync, mkdirSync, readFileSync, readdirSync, realpathSync, writeFileSync } from "node:fs";
import { dirname, isAbsolute, join, resolve } from "node:path";
import { fileURLToPath } from "node:url";

export const root = resolve(import.meta.dirname, "..");
export const configPath = join(root, "target", "prerelease.tauri.conf.json");

function readConf(name) {
  return JSON.parse(readFileSync(join(root, "src-tauri", name), "utf8"));
}

// Where headstart-prerelease's checkout belongs. A worktree under .lab/ shares the main
// checkout's git folder, so the repository is found beside the main checkout from any worktree.
// HEADSTART_PRERELEASE names another checkout to use instead, as native/common/prerelease.cmake reads it.
export function prereleaseRoot() {
  const named = process.env.HEADSTART_PRERELEASE;
  if (named !== undefined) {
    if (!isAbsolute(named) || !existsSync(join(named, "native"))) {
      throw new Error(`HEADSTART_PRERELEASE must be the absolute path of a headstart-prerelease checkout, and '${named}' has no native folder`);
    }
    return resolve(named);
  }
  const common = execFileSync("git", ["rev-parse", "--path-format=absolute", "--git-common-dir"], { cwd: root, encoding: "utf8" }).trim();
  return join(dirname(dirname(common)), "headstart-prerelease");
}

// HEADSTART_NO_PRERELEASE leaves it out even where it is.
export function prereleasePresent() {
  if (process.env.HEADSTART_NO_PRERELEASE !== undefined) return false;
  if (process.env.HEADSTART_PRERELEASE !== undefined) return existsSync(join(prereleaseRoot(), "native"));
  return existsSync(join(prereleaseRoot(), ".git"));
}

// Every resource the debug build adds to tauri.conf.json's, source to installed path.
// Sources are relative to src-tauri, as tauri.conf.json's are, or absolute.
export function debugResources() {
  if (!prereleasePresent()) {
    if (process.env.CI !== undefined || process.env.HEADSTART_NO_PRERELEASE !== undefined) return {};
    throw new Error(`the debug build carries the pre-release games from ${prereleaseRoot()}, which is missing: clone itsloopyo/headstart-prerelease there, or set HEADSTART_NO_PRERELEASE=1 to build without them`);
  }
  const released = readConf("tauri.conf.json").bundle.resources;
  const added = readConf("tauri.prerelease.conf.json").bundle.resources;
  const all = { ...released, ...added };
  const out = { ...added };
  const native = join(prereleaseRoot(), "native");
  // A backend with no released game claims none in its own manifest, and Headstart refuses it
  // unless its pre-release games' [[game]] tables are beside it.
  for (const source of Object.keys(added)) {
    const backend = /^\.\.\/native\/([^/]+)\/manifest\.toml$/.exec(source)?.[1];
    if (backend && !existsSync(join(native, backend, "manifest.prerelease.toml"))) {
      throw new Error(`tauri.prerelease.conf.json installs native/${backend}, whose games are all pre-release, but headstart-prerelease has no native/${backend}/manifest.prerelease.toml`);
    }
  }
  if (!existsSync(native)) return out;
  for (const entry of readdirSync(native, { withFileTypes: true })) {
    if (!entry.isDirectory()) continue;
    const backend = entry.name;
    const installed = all[`../native/${backend}/manifest.toml`];
    if (!installed) {
      throw new Error(`headstart-prerelease has native/${backend}, but neither tauri.conf.json nor tauri.prerelease.conf.json installs native/${backend}/manifest.toml`);
    }
    const folder = installed.slice(0, -"manifest.toml".length);
    const dir = join(native, backend).replaceAll("\\", "/");
    if (existsSync(join(dir, "profiles"))) out[`${dir}/profiles/`] = `${folder}profiles/`;
    if (existsSync(join(dir, "manifest.prerelease.toml"))) out[`${dir}/manifest.prerelease.toml`] = `${folder}manifest.prerelease.toml`;
  }
  return out;
}

if (realpathSync(process.argv[1]) === realpathSync(fileURLToPath(import.meta.url))) {
  const [command] = process.argv.slice(2);
  if (command !== "config") {
    console.error("usage: node scripts/prerelease.mjs config");
    process.exit(2);
  }
  mkdirSync(dirname(configPath), { recursive: true });
  writeFileSync(configPath, JSON.stringify({ bundle: { resources: debugResources() } }, null, 2) + "\n");
  console.log(`wrote ${configPath}`);
}
