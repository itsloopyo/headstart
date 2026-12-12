// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// headstart-cli.exe runs as administrator from a folder the player can write, and Windows' camera
// service loads headstart_camera_source.dll. Fails where either would look for a DLL outside
// System32 (the linker's /DEPENDENTLOADFLAG:0x800, and for the exe a manifest of its own, without which
// Windows takes DLLs by a .manifest file or .local folder beside it), or needs the Visual C++ runtime, which a PC
// may lack. `pixi run build-cli` runs it.

import { readFileSync } from "node:fs";
import { join } from "node:path";

const release = join(import.meta.dirname, "..", "target", "release");
const SYSTEM32_ONLY = 0x800;

function check(name) {
  const file = readFileSync(join(release, name));
  const pe = file.readUInt32LE(0x3c);
  const optional = pe + 24;
  if (file.readUInt16LE(optional) !== 0x20b) throw new Error(`${name} is not a 64-bit image`);
  const sections = optional + file.readUInt16LE(pe + 20);
  const at = (rva) => {
    for (let s = sections, i = 0; i < file.readUInt16LE(pe + 6); i++, s += 40) {
      const start = file.readUInt32LE(s + 12);
      if (rva >= start && rva < start + file.readUInt32LE(s + 16)) return rva - start + file.readUInt32LE(s + 20);
    }
    throw new Error(`${name}: nothing at ${rva}`);
  };
  const directory = (n) => file.readUInt32LE(optional + 112 + n * 8);

  const config = at(directory(10));
  const flag = file.readUInt16LE(config + 0x4e);
  if (flag !== SYSTEM32_ONLY) throw new Error(`${name} would load DLLs from its own folder: its DependentLoadFlags are 0x${flag.toString(16)}`);

  const imports = [];
  for (let d = at(directory(1)); file.readUInt32LE(d + 12) !== 0; d += 20) {
    const text = at(file.readUInt32LE(d + 12));
    imports.push(file.toString("latin1", text, file.indexOf(0, text)).toLowerCase());
  }
  if (imports.length === 0) throw new Error(`${name} imports nothing, so this read it wrong`);
  const runtime = imports.filter((i) => /^(vcruntime|msvcp|concrt)/.test(i));
  if (runtime.length) throw new Error(`${name} needs the Visual C++ runtime: ${runtime.join(", ")}`);
}

function checkManifest(name) {
  const file = readFileSync(join(release, name));
  const RT_MANIFEST = 24;
  const pe = file.readUInt32LE(0x3c);
  const optional = pe + 24;
  const rva = file.readUInt32LE(optional + 112 + 2 * 8);
  for (let s = optional + file.readUInt16LE(pe + 20), i = 0; rva && i < file.readUInt16LE(pe + 6); i++, s += 40) {
    if (file.readUInt32LE(s + 12) !== rva) continue;
    const root = file.readUInt32LE(s + 20);
    const types = file.readUInt16LE(root + 12) + file.readUInt16LE(root + 14);
    for (let t = 0; t < types; t++) if (file.readUInt32LE(root + 16 + t * 8) === RT_MANIFEST) return;
  }
  throw new Error(`${name} has no manifest in it, so one put beside it decides which DLLs it loads`);
}

checkManifest("headstart-cli.exe");
check("headstart-cli.exe");
check("headstart_camera_source.dll");
