// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { describe, expect, it } from "vitest";
import { GENERATED_BAND, SAMPLE, isGeneratedPortrait } from "./boxart";

const { width: W, height: H } = SAMPLE;

/** A sample image whose pixel at (x, y) is `value(x, y)` in every channel. */
function image(value: (x: number, y: number) => number): Uint8ClampedArray {
  const out = new Uint8ClampedArray(W * H * 4);
  for (let y = 0; y < H; y++) {
    for (let x = 0; x < W; x++) {
      const v = value(x, y);
      out.set([v, v, v, 255], (y * W + x) * 4);
    }
  }
  return out;
}

// Detail that changes from row to row, as artwork does.
const detail = (x: number, y: number) => (x * 37 + y * 91 + ((x * y) % 7) * 23) % 256;
const inBand = (y: number) => y >= GENERATED_BAND.top * H && y < GENERATED_BAND.bottom * H;
// Steam's fill: each column holds its colour, drifting slowly down the image.
const smear = (x: number, y: number) => (x * 4 + Math.floor(y / 4)) % 256;

describe("isGeneratedPortrait", () => {
  it("finds a header band over a smeared fill", () => {
    expect(isGeneratedPortrait(image((x, y) => (inBand(y) ? detail(x, y) : smear(x, y))))).toBe(true);
  });

  it("leaves real covers alone: detail throughout, or a plain dark area above a busy band", () => {
    expect(isGeneratedPortrait(image(detail))).toBe(false);
    expect(isGeneratedPortrait(image((x, y) => (y < 0.5 * H ? 0 : detail(x, y))))).toBe(false);
  });

  it("leaves a flat cover alone", () => {
    expect(isGeneratedPortrait(image(() => 12))).toBe(false);
  });

  it("refuses bytes that are not the sample size", () => {
    expect(() => isGeneratedPortrait(new Uint8ClampedArray(8))).toThrow("8 bytes is not 60 x 90 RGBA");
  });
});
