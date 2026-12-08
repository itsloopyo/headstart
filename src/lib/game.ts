// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import type { GameRow } from "./ipc";

/** A running game's name as its window gives it, else its executable's. */
export function gameTitle(game: GameRow): string {
  return game.title.trim() || game.name;
}
