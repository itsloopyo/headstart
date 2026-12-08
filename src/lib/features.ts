// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { t } from "./i18n";
import type { Feature } from "./ipc";

const KNOWN = [
  "head",
  "crosshair",
  "aim",
  "pick",
  "weapon-view",
  "aim-trace",
  "light-follow",
  "lean-collision",
  "zoom",
  "ads",
  "first-person",
  "gates",
  "frame-rate",
  "fxaa",
  "mirrors",
  "cutscenes",
  "widescreen",
] as const;

/**
 * A feature line as the player reads it. A name no title is known for shows as the
 * backend wrote it, so a new feature is never hidden.
 */
export function featureTitle(f: Feature): string {
  const known = KNOWN.find((name) => name === f.name);
  return known ? t(`feature.${known}`) : f.name;
}
