// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { useCallback, useEffect, useState } from "react";
import { problemOf, type Told } from "@/lib/i18n";
import { ipc, type Installed } from "@/lib/ipc";

/** Which supported games the stores have installed, read again whenever the window regains focus. */
export function useInstalled() {
  const [installed, setInstalled] = useState<Installed | null>(null);
  const [error, setError] = useState<Told | null>(null);
  const refresh = useCallback(() => {
    ipc.installedGames().then(
      (i) => {
        setInstalled(i);
        setError(null);
      },
      (e) => setError(problemOf(e)),
    );
  }, []);
  useEffect(() => {
    refresh();
    window.addEventListener("focus", refresh);
    return () => window.removeEventListener("focus", refresh);
  }, [refresh]);
  return { installed, error };
}
