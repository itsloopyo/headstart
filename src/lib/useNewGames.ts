// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { useCallback, useEffect, useState } from "react";
import type { Trouble } from "@/lib/catalog";
import { problemOf } from "@/lib/i18n";
import { ipc, type NewGamesView } from "@/lib/ipc";

/** The games new since the player last dismissed them, and the day each game was first listed:
 * read on mount, whenever the window regains focus, and when Headstart lists a game for the
 * first time. A read that answers after a later one is dropped. */
export function useNewGames() {
  const [view, setView] = useState<NewGamesView | null>(null);
  const [error, setError] = useState<Trouble | null>(null);
  const [reads, setReads] = useState(0);
  const reread = useCallback(() => setReads((n) => n + 1), []);
  useEffect(() => {
    let live = true;
    ipc.newGames().then(
      (v) => {
        if (!live) return;
        setView(v);
        setError(null);
      },
      (e) => live && setError({ lead: "games.error.newRead", why: problemOf(e) }),
    );
    return () => {
      live = false;
    };
  }, [reads]);
  useEffect(() => {
    let live = true;
    window.addEventListener("focus", reread);
    const unlisten = ipc.onNewGames(reread);
    unlisten.catch((e) => live && setError({ lead: "games.error.newListen", why: problemOf(e) }));
    return () => {
      live = false;
      window.removeEventListener("focus", reread);
      unlisten.then(
        (f) => f(),
        () => undefined,
      );
    };
  }, [reread]);
  const dismiss = useCallback(
    (names: string[]) =>
      ipc.dismissNewGames(names).then(reread, (e) => {
        setError({ lead: "games.error.newDismiss", why: problemOf(e) });
      }),
    [reread],
  );
  return { view, error, dismiss };
}
