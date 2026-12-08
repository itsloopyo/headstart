// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

/** Headstart's colours, shared by Tailwind, the head view's 3D scene and the webcam preview's canvas. */
export const palette = {
  base: "#141821",
  panel: "#1B2030",
  raised: "#232A3D",
  line: "#2A3145",
  ink: "#E6E9F2",
  muted: "#8B93A7",
  /** Buttons, links, switches that are on, and work in progress. */
  action: "#3D8BEA",
  /** Done, live and running. 9.47:1 on base, 8.64:1 on panel, 7.62:1 on raised. */
  good: "#3DD68C",
  /** A note the player should read, and the logo's arc. */
  caution: "#F2B33D",
  fault: "#E5605A",
  /** The head view's visor and marker while nothing is live, and its major compass ticks. */
  idle: "#4A5370",
} as const;

/** The head view's own surfaces, which no CSS uses. */
export const headPalette = {
  neck: "#20263A",
  skull: "#262D42",
  minorTick: "#2E3550",
} as const;
