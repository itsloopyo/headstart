// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { useState } from "react";
import { problemOf, Said, t, type Told } from "@/lib/i18n";
import { gameTitle } from "@/lib/game";
import { ipc, type GameRow } from "@/lib/ipc";
import { Band } from "./Band";
import { primaryButton, secondaryButton } from "./buttons";

type Closed = Exclude<Told, string>;

/** A game that could not be turned on because a Flatpak app hides HeadStart's folders from it. */
export interface ClosedGame {
  pid: number;
  closed: Closed;
}

/** The refusal in `why`, or in the reason a longer message gives, when a Flatpak app hides
 * HeadStart's folders from its games, which FlatpakAccess puts right. */
export function closedFlatpak(why: unknown): Closed | null {
  if (typeof why !== "object" || why === null) return null;
  const msg = why as Closed;
  return msg.key === "enable.flatpak_closed" ? msg : closedFlatpak(msg.args?.why);
}

/** Asks, on whatever page is open, to let a running game's Flatpak app see HeadStart's folders,
 * and then to restart the app. `reported` is the game a click on Turn on found closed, a new
 * object each time, so a dismissed ask comes back for it. */
export function FlatpakAccess({ games, reported }: { games: GameRow[]; reported: ClosedGame | null }) {
  const [busy, setBusy] = useState(false);
  const [error, setError] = useState<{ pid: number; why: Told } | null>(null);
  // Access holds from the app's next start, so a game started before that is still closed.
  // `running` is what ran when it was allowed.
  const [allowed, setAllowed] = useState<{ pid: number; app: string; running: number[] } | null>(null);
  const [dismissed, setDismissed] = useState<number[]>([]);
  const [heard, setHeard] = useState(reported);
  if (reported !== heard) {
    setHeard(reported);
    setDismissed(dismissed.filter((pid) => pid !== reported?.pid));
  }

  const found = games
    // A game that loads HeadStart's plugin itself has it in before HeadStart finds the app closed.
    .filter((g) => (!g.backend_loaded || closedFlatpak(g.auto_note)) && !dismissed.includes(g.pid))
    .map((game) => ({ game, closed: closedFlatpak(game.auto_note) ?? (reported?.pid === game.pid ? reported.closed : null) }))
    .find((g) => g.closed !== null);
  const app = found ? String(found.closed!.args?.app) : allowed?.app;
  const restart = allowed !== null && allowed.app === app;
  const pid = found?.game.pid ?? allowed?.pid;
  if (!app || pid === undefined || dismissed.includes(pid)) return null;
  if (!found && allowed) {
    const started = games.filter((g) => g.info?.supported && !allowed.running.includes(g.pid));
    // A game turned on since then shows the app was restarted.
    if (started.some((g) => g.backend_loaded)) setAllowed(null);
    // One not turned on yet may show it too, so the player is not told to restart again.
    if (started.length > 0) return null;
  }

  const allow = async () => {
    setBusy(true);
    setError(null);
    try {
      await ipc.allowFlatpak(pid);
      setAllowed({ pid, app, running: games.map((g) => g.pid) });
    } catch (e) {
      setError({ pid, why: problemOf(e) });
    } finally {
      setBusy(false);
    }
  };
  const dismiss = () => {
    setError(null);
    setDismissed([...dismissed, pid]);
    if (allowed) setAllowed({ ...allowed, pid });
  };

  return (
    <Band
      tone="caution"
      error={error?.pid === pid ? { lead: "game.flatpak.failed", why: error.why } : null}
      text={
        <>
          {found && <p className="font-semibold">{gameTitle(found.game)}</p>}
          {restart ? (
            <p>{t("game.flatpak.restart", { app })}</p>
          ) : (
            <>
              <p>
                <Said msg={found!.closed!} />
              </p>
              <p className="mt-0.5 text-xs text-muted">{t("game.flatpak.scope", { app })}</p>
            </>
          )}
        </>
      }
    >
      {!restart && (
        <button type="button" disabled={busy} onClick={() => void allow()} className={primaryButton}>
          {t("game.flatpak.allow")}
        </button>
      )}
      <button type="button" disabled={busy} onClick={dismiss} className={secondaryButton}>
        {t("games.dismiss")}
      </button>
    </Band>
  );
}
