// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// Writes a pack, the one-file download Headstart's content and webcam tracker come as. The format
// is crates/headstart-core/src/content/pack.rs's.

import { readFileSync, writeFileSync } from "node:fs";
import zlib from "node:zlib";

export const MAGIC = "headstart-pack 1\n";

/** The pack of `files`, each { path, bytes }, `path` relative with "/" between names. */
export function pack(files) {
  const sorted = [...files].sort((a, b) => (a.path < b.path ? -1 : 1));
  const list = JSON.stringify(sorted.map(({ path, bytes }) => ({ path, size: bytes.length })));
  const raw = Buffer.concat([Buffer.from(`${MAGIC}${list}\n`), ...sorted.map((f) => f.bytes)]);
  const p = zlib.constants;
  return zlib.brotliCompressSync(raw, {
    params: { [p.BROTLI_PARAM_QUALITY]: 11, [p.BROTLI_PARAM_LGWIN]: 24, [p.BROTLI_PARAM_SIZE_HINT]: raw.length },
  });
}

/** Writes the pack of `files`, each { path, from }, to `out`. */
export function writePack(files, out) {
  writeFileSync(out, pack(files.map(({ path, from }) => ({ path, bytes: readFileSync(from) }))));
}
