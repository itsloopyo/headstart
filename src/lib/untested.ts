// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { gameTitle } from "./game";
import type { GameRow } from "./ipc";

export function isUntested(game: GameRow): boolean {
  return game.info?.supported === true && game.info.profile?.state === "untested";
}

function tomlString(s: string): string {
  return `"${s.replace(/\\/g, "\\\\").replace(/"/g, '\\"')}"`;
}

function exeName(game: GameRow): string {
  return game.exe_path?.split(/[\\/]/).pop() ?? `${game.name}.exe`;
}

/**
 * The profile a game starts from: its name, executable and product name, which is what
 * makes the backend pick it, and its Steam app id when one was read. Which of the files
 * beside the exe tell this build from another cannot be known from one install, so they
 * are listed commented out for whoever writes the profile to pick from. Every tuned value
 * is still to be found in the game.
 */
export function starterProfile(game: GameRow): string {
  const exe = exeName(game);
  const lines = ["schema = 1", "", "[game]", `name = ${tomlString(gameTitle(game))}`, `exe = ${tomlString(exe)}`];
  if (game.product_name) lines.push(`product = ${tomlString(game.product_name)}`);
  if (game.files.length) lines.push(`# files = [${game.files.map(tomlString).join(", ")}]`);
  if (game.steam) lines.push(`steam = ${game.steam.id}`);
  return lines.join("\n");
}

/** What someone asking for a profile for this game needs to send, as plain text. */
export function profileRequest(game: GameRow, log: string | null): string {
  const exe = exeName(game);
  const stem = exe.replace(/\.exe$/i, "");
  const lines = [
    `Profile request: ${gameTitle(game)}`,
    `Executable: ${game.exe_path ?? exe}`,
    `Engine: ${game.info?.label ?? "unknown"}`,
    `Backend: ${game.info?.backend ?? "none"}`,
  ];
  if (game.steam) lines.push(`Steam app id: ${game.steam.id} (from ${game.steam.from})`);
  for (const e of game.engine?.evidence ?? []) lines.push(`Evidence: ${e}`);
  if (log) lines.push(`Backend log: ${log}`);
  lines.push("", `Starter profile, ${stem}.toml in the backend's profiles folder:`, starterProfile(game));
  return lines.join("\n");
}
