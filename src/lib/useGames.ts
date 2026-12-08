// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { useCallback, useEffect, useRef, useState } from "react";
import { problemOf, type Told } from "@/lib/i18n";
import { ipc, type GameRow } from "@/lib/ipc";
import { unlessSame } from "@/lib/same";

/** How often the running games are listed again while the window is on screen. */
const GAMES_EVERY_MS = 3000;
/** And while it is in the tray or minimised, where the list still picks up a game that had the
 * backend loaded before Headstart started, to pass the tracker on to it. */
const GAMES_HIDDEN_EVERY_MS = 15_000;

/** The windows open on this PC with what Headstart reads of each, listed every 3 s (every 15 s
 * while the window is hidden), as the window is shown, and whenever `refresh` is called, which resolves once its listing is in `games` or its failure in `error`. */
export function useGames(shown: boolean) {
  const [games, setGames] = useState<GameRow[]>([]);
  const [loading, setLoading] = useState(true);
  const [error, setError] = useState<Told | null>(null);
  const stopped = useRef(false);
  const refresh = useCallback(async () => {
    try {
      const g = await ipc.listGames();
      if (stopped.current) return;
      setGames(unlessSame(g));
      setError(null);
    } catch (e) {
      if (!stopped.current) setError(problemOf(e));
    } finally {
      if (!stopped.current) setLoading(false);
    }
  }, []);
  useEffect(() => {
    stopped.current = false;
    void refresh();
    const id = setInterval(() => void refresh(), shown ? GAMES_EVERY_MS : GAMES_HIDDEN_EVERY_MS);
    return () => {
      stopped.current = true;
      clearInterval(id);
    };
  }, [refresh, shown]);
  return { games, loading, error, refresh };
}
