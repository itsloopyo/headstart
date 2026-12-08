// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { useCallback, useEffect, useMemo, useState, useSyncExternalStore } from "react";
import { ArtNotLoaded, loadGenerated } from "@/lib/boxart";
import { artIds, artMissing, artName, artNotLoaded, artToOffer, type ArtOnPc, type CatalogRow } from "@/lib/catalog";
import { boxArtUrl, ipc, type ArtId, type BoxArtDownloaded, type BoxArtProgress } from "@/lib/ipc";
import { problemOf, type Msg, type Told } from "@/lib/i18n";
import { useSettings } from "@/lib/settings";

type ArtRead = Omit<ArtOnPc, "generated"> & { problems: Told[] };

// The art's version for the whole window, not one page's: the webview keeps an image it fetched
// by its address, so art a download replaced is fetched again only at a new address, and the
// Games page and Settings mount afresh each time they show.
let version = 0;
let downloading: BoxArtProgress | null = null;
const listeners = new Set<() => void>();
const subscribe = (f: () => void) => {
  listeners.add(f);
  return () => listeners.delete(f);
};
const tell = () => {
  for (const f of listeners) f();
};

/** Puts the art's version and the download back to where a fresh window starts, for tests. */
export function resetArtVersion() {
  version = 0;
  downloading = null;
}

/** Says that downloaded art may have replaced what is on this PC, so every page reads it again. */
export function artChanged() {
  version += 1;
  tell();
}

/** Whether box art is downloading, from any page. */
export function useArtDownloading(): boolean {
  return useSyncExternalStore(subscribe, () => downloading !== null);
}

/** How far the box art download has got, from any page; null when none is running. */
export function useArtProgress(): BoxArtProgress | null {
  return useSyncExternalStore(subscribe, () => downloading);
}

/** Downloads box art for `ids`, saying so to every page while it runs, and has every page read
 * the art again when it ends, since a run that failed part way may have written some. */
export async function downloadArt(ids: ArtId[]): Promise<BoxArtDownloaded> {
  // The progress has no run in it, so a second run would take over the first one's.
  if (downloading !== null) throw { key: "boxart.alreadyDownloading" } satisfies Msg;
  downloading = { done: 0, total: ids.length, failed: 0 };
  tell();
  try {
    return await ipc.downloadBoxArt(ids, (p) => {
      downloading = p;
      tell();
    });
  } finally {
    downloading = null;
    artChanged();
  }
}

/** Which of the games have box art on this PC, read once per catalog and again after a download,
 * and which of the Steam games' art is a portrait Steam generated, read from every one of them
 * before anything is offered, so an offer names them all at once. Nothing is read while
 * `enabled` is false, and what was read is dropped, so enabling it again reads afresh. */
export function useBoxArt(rows: CatalogRow[], enabled = true) {
  // Each read is kept with what it was read for and counts only while that still holds. The
  // render in which the games change still has the read for the games before, and an effect
  // that cleared it would run after that render had already counted every new game as missing.
  const [read, setRead] = useState<{ ids: ArtId[]; art: ArtRead } | null>(null);
  const [error, setError] = useState<Told | null>(null);
  const reads = useSyncExternalStore(subscribe, () => version);
  const ids = useMemo(() => artIds(rows), [rows]);
  const art = read !== null && read.ids === ids ? read.art : null;
  useEffect(() => {
    setError(null);
    if (!enabled) {
      setRead(null);
      return;
    }
    if (ids.length === 0) {
      setRead({ ids, art: { found: new Set(), unavailable: new Set(), problems: [] } });
      return;
    }
    let live = true;
    ipc.boxArt(ids).then(
      (a) => live && setRead({ ids, art: { found: new Set(a.found), unavailable: new Set(a.unavailable), problems: a.problems } }),
      (e) => live && setError(problemOf(e)),
    );
    return () => {
      live = false;
    };
  }, [ids, reads, enabled]);
  const [standIns, setStandIns] = useState<{ art: ArtRead; reads: number; ids: Set<ArtId>; problems: Told[] } | null>(null);
  const generated = standIns !== null && standIns.art === art && standIns.reads === reads ? standIns : null;
  useEffect(() => {
    if (art === null) return;
    let live = true;
    const steam = [...art.found].filter((id): id is number => typeof id === "number");
    const problemWith = (id: ArtId, e: unknown): Msg => {
      const game = rows.find((r) => r.art === id)!.name;
      if (e instanceof ArtNotLoaded) return artNotLoaded(game, id, e.url);
      return { key: "boxart.unread", args: { game, art: artName(id) }, detail: e instanceof Error ? e.message : String(e) };
    };
    void Promise.all(
      steam.map((id) =>
        loadGenerated(boxArtUrl(id, reads)).then(
          (made) => ({ id, made, problem: null }),
          (e: unknown) => ({ id, made: false, problem: problemWith(id, e) }),
        ),
      ),
    ).then((looked) => {
      if (!live) return;
      setStandIns({
        art,
        reads,
        ids: new Set(looked.filter((r) => r.made).map((r) => r.id)),
        problems: looked.flatMap((r) => (r.problem ? [r.problem] : [])),
      });
    });
    return () => {
      live = false;
    };
  }, [art, reads, rows]);
  const onPc = useMemo(() => (art && generated ? { ...art, generated: generated.ids } : null), [art, generated]);
  const generatedProblems = useMemo(() => generated?.problems ?? [], [generated]);
  return { art, onPc, generatedProblems, error, ids, version: reads };
}

/** The box art offer, once settings and the art have been read and some game the player was
 * not asked about has none, unless they said not to ask. It stays open on the games it named
 * until answered, and is not made again while the page shows. */
export function useArtOffer(ids: ArtId[], art: ArtOnPc | null) {
  const settings = useSettings().state;
  const downloading = useArtDownloading();
  const [answered, setAnswered] = useState(false);
  const [missing, setMissing] = useState<ArtId[] | null>(null);
  const view = settings?.state === "ready" ? settings.view.box_art : null;
  // Not while Settings downloads: it may be fetching the very games the offer would name.
  const due = !answered && missing === null && !downloading && view?.ask === true && artToOffer(ids, art, view.offered).length > 0;
  useEffect(() => {
    // Every game with no art Headstart can download, asked about before or not: a yes downloads them all.
    if (due) setMissing(artMissing(ids, art));
  }, [due, ids, art]);
  const close = useCallback(() => {
    setAnswered(true);
    setMissing(null);
  }, []);
  return { missing, close };
}
