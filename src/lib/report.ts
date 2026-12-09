// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { gameTitle } from "./game";
import type { GameRow, GameStatus, ReportFiles } from "./ipc";

/**
 * What someone reporting a problem in a game with a profile needs to send, as plain text:
 * which build of Headstart and the backend, the game's profile and options, what the backend
 * turned on, and the end of its log.
 */
export function problemReport(game: GameRow, status: GameStatus, files: ReportFiles): string {
  const lines = [
    `Problem report: ${gameTitle(game)}`,
    "What happened: ",
    "",
    `HeadStart: ${files.version}`,
    `Executable: ${files.exe}`,
    `Engine: ${game.info?.label ?? "unknown"}`,
    `Backend: ${game.info?.backend ?? "none"}`,
    `Backend DLL: ${files.dll}, written ${new Date(files.dll_written_ms).toISOString()}`,
    `Profile: ${files.profile ?? "none"}`,
  ];
  if (game.steam) lines.push(`Steam app id: ${game.steam.id}`);
  const view = status.status?.view;
  if (view?.state === "clean") lines.push(`View: not turned: ${view.reason}`);
  const features = status.status?.features ?? [];
  if (features.length) {
    lines.push("Features:");
    for (const f of features) lines.push(f.off === null ? `  ${f.name}: on` : `  ${f.name}: off: ${f.off}`);
  }
  lines.push("", `Options file: ${files.options_path}`);
  if (files.options === null) lines.push("(not written yet)");
  else lines.push("```ini", ...files.options.trimEnd().split(/\r?\n/), "```");
  lines.push("", `Backend log: ${files.log}`);
  if (files.log_tail === null) lines.push("(the backend has written no log)");
  else lines.push(`Its last ${files.log_tail.length} lines:`, "```", ...files.log_tail, "```");
  return lines.join("\n");
}
