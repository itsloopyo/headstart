#!/usr/bin/env node
// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// Fetches SSL.com's CodeSignTool for scripts/sign-windows.ps1, checks it against the pinned
// digest, and unpacks it under vendor/codesigntool. It runs where the signing credentials
// are, so it is never the newest release: a new version means a new VERSION and SHA256
// together. The archive brings its own JDK (jdk-11.0.2), which CodeSignTool.bat runs.
import { createHash } from "node:crypto";
import { execFileSync } from "node:child_process";
import { existsSync, mkdirSync, readFileSync, renameSync, rmSync, writeFileSync } from "node:fs";
import { dirname, join, resolve } from "node:path";
import { fileURLToPath } from "node:url";

const VERSION = "1.3.2";
const NAME = `CodeSignTool-v${VERSION}-windows`;
const URL = `https://github.com/SSLcom/CodeSignTool/releases/download/v${VERSION}/${NAME}.zip`;
const SHA256 = "4afc32e8b7f79bbe1de7e4e7049aaad4e0f754357613b9bbec0e3052f06fd36b";

const root = resolve(dirname(fileURLToPath(import.meta.url)), "..");
const vendor = join(root, "vendor");
const out = join(vendor, "codesigntool");
const stamp = join(out, "VERSION");

if (existsSync(stamp) && readFileSync(stamp, "utf8").trim() === VERSION && existsSync(join(out, "CodeSignTool.bat"))) {
  process.exit(0);
}

const response = await fetch(URL);
if (!response.ok) throw new Error(`downloading ${URL}: HTTP ${response.status}`);
const zip = Buffer.from(await response.arrayBuffer());
const digest = createHash("sha256").update(zip).digest("hex");
if (digest !== SHA256) throw new Error(`${URL} has SHA-256 ${digest}, not the pinned ${SHA256}`);

rmSync(out, { recursive: true, force: true });
const staging = join(vendor, "codesigntool-staging");
rmSync(staging, { recursive: true, force: true });
mkdirSync(staging, { recursive: true });
const zipPath = join(vendor, `${NAME}.zip`);
writeFileSync(zipPath, zip);
// Windows' own tar (bsdtar) reads zip archives; a GNU tar earlier on PATH (Git's) does not.
// The archive has no top folder: its files land in staging itself.
execFileSync(join(process.env.SystemRoot, "System32", "tar.exe"), ["-xf", zipPath, "-C", staging], { stdio: "inherit" });
rmSync(zipPath);
if (!existsSync(join(staging, "CodeSignTool.bat"))) throw new Error(`${URL} holds no CodeSignTool.bat at its top`);
renameSync(staging, out);
writeFileSync(stamp, `${VERSION}\n`);
console.log(`CodeSignTool ${VERSION} is in ${out}`);
