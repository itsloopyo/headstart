// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { useEffect, useState } from "react";
import { problemOf, type Told } from "@/lib/i18n";
import { ipc, type GameRow, type OldModOffer } from "@/lib/ipc";

/** The runs of a game ("<game key>@<pid>") whose old mod offer the player put off with
 * Decide later. Kept outside the page so a reload of the page does not ask again. */
const later = new Set<string>();
const run = (o: OldModOffer) => `${o.game_key}@${o.pid}`;

/**
 * The old mods Headstart found in running games, as the backend reports them and as a game's page
 * asks about one. One dialog at a time: the open one stays while its game closes for a take-out,
 * and the next opens only for a game still running.
 */
export function useOldMods(games: GameRow[]) {
  const [offers, setOffers] = useState<OldModOffer[]>([]);
  const [current, setCurrent] = useState<OldModOffer | null>(null);
  const [error, setError] = useState<Told | null>(null);
  useEffect(() => {
    let live = true;
    const add = (o: OldModOffer) => live && setOffers((cur) => [...cur.filter((c) => c.game_key !== o.game_key), o]);
    // Listen first, then read what is already open, so an offer made in between is not lost.
    const unlisten = ipc.onOldModFound(add);
    unlisten.then(
      () =>
        ipc.oldmodOffers().then(
          (os) => os.forEach(add),
          (e) => live && setError(problemOf(e)),
        ),
      (e) => live && setError(problemOf(e)),
    );
    return () => {
      live = false;
      // A listen that failed was reported when it failed; there is nothing to stop.
      unlisten.then(
        (f) => f(),
        () => undefined,
      );
    };
  }, []);
  useEffect(() => {
    if (current) return;
    const next = offers.find((o) => !later.has(run(o)) && games.some((g) => g.pid === o.pid));
    if (next) setCurrent(next);
  }, [current, offers, games]);
  const close = (settled: boolean) => {
    if (!current) return;
    if (settled) setOffers((cur) => cur.filter((c) => c.game_key !== current.game_key));
    else later.add(run(current));
    setCurrent(null);
  };
  return { shown: current, ask: setCurrent, close, error };
}
