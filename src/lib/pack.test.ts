// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { readFileSync } from "node:fs";
import { brotliDecompressSync } from "node:zlib";
import { expect, it } from "vitest";
// @ts-expect-error: a plain script, with no types.
import { pack } from "../../scripts/pack.mjs";

it("writes the pack headstart-core's test reads", () => {
  const files = [
    { path: "unity/profiles/Game.toml", bytes: Buffer.from("[game]\n") },
    { path: "unity/manifest.toml", bytes: Buffer.from('name = "unity"\n') },
  ];
  const kept = readFileSync("crates/headstart-core/tests/fixtures/pack/small.pack");
  expect(brotliDecompressSync(pack(files)).toString()).toBe(brotliDecompressSync(kept).toString());
});
