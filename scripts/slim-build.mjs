// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// `pixi run package slim`, a release's build: without the webcam tracker, which it downloads from
// the address in target/webcam/pack.json (scripts/webcam-pack.mjs).
import { spawnSync } from "node:child_process";
import { readFileSync } from "node:fs";
import { join, resolve } from "node:path";

const root = resolve(import.meta.dirname, "..");
const pack = readFileSync(join(root, "target", "webcam", "pack.json"), "utf8").trim();
const ran = spawnSync("pnpm tauri:build --config src-tauri/tauri.slim.conf.json", {
  cwd: root,
  stdio: "inherit",
  // pnpm is a .cmd on Windows, which only a shell starts.
  shell: true,
  env: { ...process.env, HEADSTART_WEBCAM_PACK: pack },
});
if (ran.error) throw ran.error;
process.exit(ran.status ?? 1);
