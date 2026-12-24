// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import type { Key } from "./i18n";
import type { GameStatus } from "./ipc";

type StepState = "done" | "active" | "waiting" | "failed";

export interface Step {
  id: "loaded" | "camera" | "pose";
  title: Key;
  state: StepState;
  why?: Key;
  /** The backend's own words for why, in English. */
  detail?: string;
}

/** The backend's progress in a game, in the order it happens. */
export function backendSteps(s: GameStatus): Step[] {
  const phase = s.status?.phase;
  const view = s.status?.view ?? null;

  const loaded: Step = { id: "loaded", title: "step.loaded", state: s.loaded ? "done" : "waiting" };

  let camera: Step;
  if (!s.loaded || !phase) camera = { id: "camera", title: "step.camera.finding", state: "waiting" };
  else if (phase.state === "discovering") camera = { id: "camera", title: "step.camera.finding", state: "active" };
  else if (phase.state === "running") camera = { id: "camera", title: "step.camera.found", state: "done" };
  // The backend retries discovery until it succeeds, so a stop is not the end.
  else if (phase.state === "stopped") camera = { id: "camera", title: "step.camera.retrying", state: "active", detail: phase.reason };
  else camera = { id: "camera", title: "step.camera.failed", state: "failed", detail: phase.reason };

  let pose: Step;
  if (camera.state !== "done") pose = { id: "pose", title: "step.pose.on", state: "waiting" };
  else if (view === null) pose = { id: "pose", title: "step.pose.first_frame", state: "active" };
  else if (view.state === "applied") pose = { id: "pose", title: "step.pose.on", state: "done" };
  else if (view.why === "inside") pose = { id: "pose", title: "step.pose.on", state: "done", why: "status.why.inside" };
  else
    pose = {
      id: "pose",
      title: "step.pose.clean",
      state: "active",
      why: `status.why.${view.why}`,
      detail: view.why === "other" ? view.reason : undefined,
    };

  return [loaded, camera, pose];
}
