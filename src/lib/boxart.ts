// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

/**
 * Steam makes a portrait for a game that has none by pasting its landscape header across the
 * upper middle of a 2:3 image and smearing the header's edge rows up and down to fill the rest.
 * The header always lands on the same rows, so the page can show just that band.
 */
export const GENERATED_BAND = { top: 130 / 900, bottom: 411 / 900 };

/** The size the page scales art down to before reading it. */
export const SAMPLE = { width: 60, height: 90 };

/**
 * Whether `rgba`, a portrait scaled to the sample size, is one of Steam's generated ones: the
 * rows outside the header band barely change from one to the next, while the band's rows do.
 * Measured on the art Steam had cached on the owner's PC, the generated portraits scored 0.12 to
 * 0.24 and the closest real cover 0.84.
 */
export function isGeneratedPortrait(rgba: Uint8ClampedArray): boolean {
  const { width, height } = SAMPLE;
  if (rgba.length !== width * height * 4) throw new Error(`${rgba.length} bytes is not ${width} x ${height} RGBA`);
  const change = (y: number) => {
    let sum = 0;
    for (let x = 0; x < width; x++) {
      for (let c = 0; c < 3; c++) sum += Math.abs(rgba[((y + 1) * width + x) * 4 + c] - rgba[(y * width + x) * 4 + c]);
    }
    return sum / (width * 3);
  };
  const changes = Array.from({ length: height - 1 }, (_, y) => change(y));
  const above = Math.max(...changes.slice(0, Math.floor(0.13 * height) - 1));
  const below = Math.max(...changes.slice(Math.floor(0.47 * height) + 1));
  const band = changes.slice(Math.floor(0.16 * height), Math.floor(0.44 * height)).sort((a, b) => a - b);
  const median = band[Math.floor(band.length / 2)];
  // A band this flat is a dark or plain cover, not a header.
  if (median < 4) return false;
  return Math.max(above, below) / median < 0.4;
}

/** Art the page could not load, from `url`. */
export class ArtNotLoaded extends Error {
  constructor(readonly url: string) {
    super(`the art did not load from ${url}`);
  }
}

/** Loads the art at `url` with CORS and says whether it is a portrait Steam generated. */
export async function loadGenerated(url: string): Promise<boolean> {
  const img = new Image();
  img.crossOrigin = "anonymous";
  img.src = url;
  try {
    await img.decode();
  } catch {
    // decode() says only that it failed; a response without the CORS header also lands here.
    throw new ArtNotLoaded(url);
  }
  return readGenerated(img);
}

/** Reads `img`, loaded with CORS, at the sample size and says whether Steam generated it. Steam
 * generates 600 x 900 portraits, so art of another shape (a cover from GOG's games database) is
 * not one. */
function readGenerated(img: HTMLImageElement): boolean {
  if (img.naturalWidth * 3 !== img.naturalHeight * 2) return false;
  const canvas = document.createElement("canvas");
  canvas.width = SAMPLE.width;
  canvas.height = SAMPLE.height;
  const context = canvas.getContext("2d", { willReadFrequently: true });
  if (!context) throw new Error("the page could not make a canvas to read the art on");
  // Averaging over the pixels a sample covers, as the measurement above did.
  context.imageSmoothingQuality = "high";
  context.drawImage(img, 0, 0, SAMPLE.width, SAMPLE.height);
  return isGeneratedPortrait(context.getImageData(0, 0, SAMPLE.width, SAMPLE.height).data);
}
