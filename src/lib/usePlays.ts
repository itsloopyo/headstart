// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { useCallback, useEffect, useRef, useState } from "react";
import { problemOf, type Told } from "@/lib/i18n";
import { ipc, type PlayView } from "@/lib/ipc";
import { unlessSame } from "@/lib/same";

const PLAYS_EVERY_MS = 2000;

/** What came of Play, read every 2 s while the page shows and again after a start. A read that
 * answers after a later one is dropped, so it cannot take back a start the later one saw. */
export function usePlays() {
  const [view, setView] = useState<PlayView>({ starting: [], failed: [] });
  const [error, setError] = useState<Told | null>(null);
  const asked = useRef(0);
  const shown = useRef(0);
  const live = useRef(true);
  const read = useCallback(() => {
    const n = ++asked.current;
    const fresh = () => {
      if (!live.current || n < shown.current) return false;
      shown.current = n;
      return true;
    };
    return ipc.playState().then(
      (v) => {
        if (!fresh()) return;
        setView(unlessSame(v));
        setError(null);
      },
      (e) => {
        if (fresh()) setError(problemOf(e));
      },
    );
  }, []);
  useEffect(() => {
    live.current = true;
    void read();
    const id = setInterval(() => void read(), PLAYS_EVERY_MS);
    return () => {
      live.current = false;
      clearInterval(id);
    };
  }, [read]);
  return { ...view, error, read };
}
