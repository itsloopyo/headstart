// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { gameTitle } from "./game";
import { t } from "./i18n";
import type { GameRow } from "./ipc";

/** The anti-cheat ("PunkBuster") a running game's profile names that Headstart loads alongside
 * only by hand, once the player accepts a warning; null for any other game. */
export function manualAnticheat(game: GameRow): string | null {
  const p = game.info?.profile;
  return p?.state === "named" ? (p.manual_anticheat ?? null) : null;
}

/** The short note a tile shows for such a game. */
export const manualNote = (anticheat: string) => t("anticheat.manual.note", { anticheat });

/** The game's name for the warning: its profile's, else its window title, else its executable. */
export function warnName(game: GameRow): string {
  const p = game.info?.profile;
  return p?.state === "named" ? p.game : gameTitle(game);
}
