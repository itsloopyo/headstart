// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { t } from "./i18n";
import type { Feature } from "./ipc";

const KNOWN = [
  "head",
  "crosshair",
  "aim",
  "pick",
  "use-prompt",
  "weapon-view",
  "aim-trace",
  "light-follow",
  "lean-collision",
  "zoom",
  "ads",
  "first-person",
  "gates",
  "vehicle-cameras",
  "frame-rate",
  "fxaa",
  "mirrors",
  "cutscenes",
  "widescreen",
  "stereo",
  "vr",
] as const;

const AIM_PARTS = ["aim", "crosshair", "weapon-view", "pick"] as const;

/** What goes wrong in the game with each aim part that failed, the shots first. */
export function aimFailures(features: Feature[]): string[] {
  return AIM_PARTS.filter((part) => features.some((f) => f.name === part && f.failed)).map((part) => t(`game.aim_failed.${part}`));
}

/**
 * A feature line as the player reads it. A name no title is known for shows as the
 * backend wrote it, so a new feature is never hidden.
 */
export function featureTitle(f: Feature): string {
  const known = KNOWN.find((name) => name === f.name);
  return known ? t(`feature.${known}`) : f.name;
}
