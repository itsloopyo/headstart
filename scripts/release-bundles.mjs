// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// Makes the files of a release in target/release-files, from what `pixi run package slim` built.
// Each comes twice: the full one, which people download, carries the webcam tracker's pack
// (target/webcam, scripts/webcam-pack.mjs), and the -updater-only one, which HeadStart takes to
// update itself, does not. On Windows they are code signed (scripts/sign-windows.ps1) if
// CODE_SIGNING is on.
import { spawnSync } from "node:child_process";
import { mkdirSync, readdirSync, readFileSync, renameSync, writeFileSync } from "node:fs";
import { join, resolve } from "node:path";
import { signing } from "./signed.mjs";

const root = resolve(import.meta.dirname, "..");
const windows = process.platform === "win32";
const out = join(root, "target", "release-files");
const made = join(root, "target", "release", "bundle");
const { version } = JSON.parse(readFileSync(join(root, "src-tauri", "tauri.conf.json"), "utf8"));
const KINDS = windows ? [["nsis", "-setup.exe", "-updater-only.exe"]] : [["deb", ".deb", "-updater-only.deb"], ["rpm", ".rpm", "-updater-only.rpm"], ["tar", ".tar.gz", "-updater-only.tar.gz"]];

function run(command) {
  // pnpm is a .cmd on Windows, which only a shell starts.
  const ran = spawnSync(command, { cwd: root, stdio: "inherit", shell: true });
  if (ran.error) throw ran.error;
  if (ran.status !== 0) throw new Error(`${command} ended ${ran.status}`);
}

function bundle(config, rename) {
  const signed = windows && signing ? " --config src-tauri/tauri.windows-signing.conf.json" : "";
  run(`pnpm tauri bundle${signed} --config src-tauri/tauri.slim.conf.json${config}`);
  if (!windows) run("bash scripts/linux-tarball.sh");
  for (const [folder, end, updaterOnly] of KINDS) {
    const found = readdirSync(join(made, folder)).filter((f) => f.endsWith(end) && f.includes(version));
    if (found.length !== 1) throw new Error(`${join(made, folder)} has ${found.length} files named *${version}*${end}, not one`);
    renameSync(join(made, folder, found[0]), join(out, rename ? found[0].slice(0, -end.length) + updaterOnly : found[0]));
  }
}

mkdirSync(out, { recursive: true });
bundle("", true);
const full = join(root, "target", "webcam", "full.conf.json");
writeFileSync(full, JSON.stringify({ bundle: { resources: { [`../target/webcam/webcam-${windows ? "windows" : "linux"}.pack`]: "webcam.pack" } } }));
bundle(" --config target/webcam/full.conf.json", false);
