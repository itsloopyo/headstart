// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { useCallback, useEffect, useState } from "react";
import { problemOf, type Told } from "@/lib/i18n";
import { ipc, type CatalogBackend, type PackagesView } from "@/lib/ipc";
import { unlessSame } from "@/lib/same";

/** How often the packages are read while one downloads or may be about to, and otherwise. */
const DOWNLOADING_EVERY_MS = 1_000;
const PACKAGES_EVERY_MS = 15_000;

/** The games the backends have a profile for and the catalog has a package for, read again
 * whenever the catalog lists other packages or Headstart downloads newer profiles, and the packages as they download, read while
 * the window shows. */
export function useCatalog(shown: boolean) {
  const [catalog, setCatalog] = useState<CatalogBackend[] | null>(null);
  const [error, setError] = useState<Told | null>(null);
  const [packages, setPackages] = useState<PackagesView | null>(null);
  const [packagesError, setPackagesError] = useState<Told | null>(null);
  // A dev build that comes or goes adds or takes away a game too.
  const ids = packages?.packages.map((p) => `${p.id} ${p.dev}`).join("\n") ?? "";
  const [changes, setChanges] = useState(0);
  useEffect(() => {
    const heard = ipc.onGamesChanged(() => setChanges((n) => n + 1));
    return () => void heard.then((unlisten) => unlisten());
  }, []);
  useEffect(() => {
    // A read started for an older list of packages may answer after the newer one's.
    let live = true;
    ipc.supportedGames().then(
      (c) => {
        if (!live) return;
        setCatalog(c);
        setError(null);
      },
      (e) => live && setError(problemOf(e)),
    );
    return () => {
      live = false;
    };
  }, [ids, changes]);
  const downloading = packages?.packages.some((p) => p.downloading) ?? false;
  // How many things asked of Headstart may start a download and have not been answered yet.
  const [asking, setAsking] = useState(0);
  const fast = downloading || asking > 0;
  useEffect(() => {
    if (!shown) return;
    let live = true;
    let next: ReturnType<typeof setTimeout> | undefined;
    // The next read is set only once this one is answered, so a slow one is never overlapped.
    const read = () =>
      ipc
        .packageState()
        .then(
          (p) => {
            if (!live) return;
            setPackages(unlessSame<PackagesView | null>(p));
            setPackagesError(null);
          },
          (e) => live && setPackagesError(problemOf(e)),
        )
        .finally(() => {
          if (live) next = setTimeout(() => void read(), fast ? DOWNLOADING_EVERY_MS : PACKAGES_EVERY_MS);
        });
    void read();
    return () => {
      live = false;
      clearTimeout(next);
    };
  }, [shown, fast]);
  // Play, or a tile's download, may start a download at any point before it is answered: the
  // packages are read as often as while one downloads until then, and once more when it is.
  const during = useCallback((asked: Promise<unknown>) => {
    setAsking((n) => n + 1);
    const done = () => setAsking((n) => n - 1);
    asked.then(done, done);
  }, []);
  return { catalog, error, packages, packagesError, during };
}
