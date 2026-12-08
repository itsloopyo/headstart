// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import type { OptionGroup } from "./ipc";

/** Each global row's group as defaults.rs `group()` gives it, for tests' rows. */
const GROUP: Record<string, OptionGroup> = {
  UdpPort: "hidden",
  LocalSmoothing: "hidden",
  RemoteSmoothing: "hidden",
  Accela: "hidden",
  AccelaPlayers: "hidden",
  EnableOnStartup: "tracking",
  RotationEnabled: "tracking",
  PositionEnabled: "tracking",
  WorldSpaceYaw: "advanced",
  DataFreshnessMs: "advanced",
  TrueFreeLook: "aim",
  FreeLookMarker: "aim",
  StockSights: "aim",
  PositionLimitX: "leaning",
  PositionLimitY: "leaning",
  PositionLimitYDown: "leaning",
  PositionLimitZ: "leaning",
  PositionLimitZBack: "leaning",
  CollisionEnabled: "leaning",
  CollisionReleaseSmoothing: "advanced",
  ToggleKey: "hotkeys",
  CycleTrackingModeKey: "hotkeys",
  YawModeKey: "hotkeys",
  TrueFreeLookKey: "hotkeys",
  FirstPersonKey: "hotkeys",
  LightMultiplier: "light",
  GameFov: "view",
  FrameRateUnlock: "view",
  Fxaa: "view",
  MirrorsEnabled: "view",
  Widescreen: "view",
  CutsceneTracking: "view",
};

export function testWords(id: string): { group: OptionGroup } {
  const group = GROUP[id];
  if (!group) throw new Error(`${id} is not a global row`);
  return { group };
}
