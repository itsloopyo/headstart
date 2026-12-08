#!/usr/bin/env node
// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// Fetches NSIS for the installer hooks test (scripts/test-installer-hooks.ps1), checks it
// against the pinned digest, and unpacks it under vendor/nsis. It is the archive the
// tauri-bundler 2.10.6 inside @tauri-apps/cli 2.12.6 downloads on its first installer build
// (NSIS_URL in its bundle/windows/nsis/mod.rs, where its SHA-1 is
// DB14F8AF2EA346B786C6AE19343F61AAF5E09B8E), so the hooks are compiled by the makensis that
// builds the installer.
import { createHash } from "node:crypto";
import { execFileSync } from "node:child_process";
import { existsSync, mkdirSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { dirname, join, resolve } from "node:path";
import { fileURLToPath } from "node:url";

const VERSION = "3.13";
const NAME = `nsis-${VERSION}`;
const URL = `https://github.com/tauri-apps/binary-releases/releases/download/${NAME}/${NAME}.zip`;
const SHA256 = "ba63dffc4410ee89193e1cb5a41989991bd77c61068da17e3156d136b7b0b3d8";

const root = resolve(dirname(fileURLToPath(import.meta.url)), "..");
const vendor = join(root, "vendor");
const out = join(vendor, "nsis");
const stamp = join(out, "VERSION");

if (existsSync(stamp) && readFileSync(stamp, "utf8").trim() === VERSION && existsSync(join(out, "makensis.exe"))) {
  process.exit(0);
}

const response = await fetch(URL);
if (!response.ok) throw new Error(`downloading ${URL}: HTTP ${response.status}`);
const zip = Buffer.from(await response.arrayBuffer());
const digest = createHash("sha256").update(zip).digest("hex");
if (digest !== SHA256) throw new Error(`${URL} has SHA-256 ${digest}, not the pinned ${SHA256}`);

rmSync(out, { recursive: true, force: true });
mkdirSync(out, { recursive: true });
const zipPath = join(vendor, `${NAME}.zip`);
writeFileSync(zipPath, zip);
// Unpacked straight into place: a folder renamed just after its files were written can be
// refused (EPERM) while a scanner still has them open. The stamp, written last, marks it whole.
// Windows' own tar (bsdtar) reads zip archives; a GNU tar earlier on PATH (Git's) does not.
execFileSync(join(process.env.SystemRoot, "System32", "tar.exe"), ["-xf", zipPath, "-C", out, "--strip-components", "1"], { stdio: "inherit" });
rmSync(zipPath, { maxRetries: 10, retryDelay: 100 });
writeFileSync(stamp, `${VERSION}\n`);
console.log(`NSIS ${VERSION} is in ${out}`);
