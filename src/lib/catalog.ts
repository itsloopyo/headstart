// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { languageCode, compare, t, type Arg, type Key, type Msg, type Told } from "@/lib/i18n";
import gameNames from "./gameNames.json";
import type { ArtId, CatalogBackend, GameRow, SeenIn, StereoSettings, VrSettings } from "@/lib/ipc";

/** Something that went wrong: what Headstart could not do, and why. */
export interface Trouble {
  lead: Key;
  args?: Record<string, Arg>;
  why: Told;
}

export interface CatalogRow {
  key: string;
  name: string;
  exes: string[];
  javaMains: string[];
  /** What finds the game's box art: the Steam app id from its profile, else its Microsoft Store
   * package name. */
  art: ArtId | null;
  /** "PunkBuster" when the profile names it: Play asks before it turns head tracking on. */
  manualAnticheat: string | null;
  /** The anti-cheat (Easy Anti-Cheat, BattlEye) that keeps Headstart out of the game however it
   * starts, when its profile names no start without it: Play only starts it. */
  neverLoads: string | null;
  /** What is still wrong with a pre-release profile, which only a development build lists. */
  prerelease: string | null;
  /** What the game has been seen working in. */
  seenIn: SeenIn[];
  /** The catalog package that is the game's head tracking. */
  package: string | null;
  /** The row is its package's dev build, listed beside the game's own row. */
  devBuild: boolean;
}

export function catalogRows(backends: CatalogBackend[]): CatalogRow[] {
  return backends
    .flatMap((b) =>
      b.games.map((g) => ({
        key: `${b.name}/${g.name}`,
        name: g.name,
        exes: g.exes,
        javaMains: g.java_mains,
        art: g.stores.steam ?? g.stores.microsoft?.split("!")[0] ?? (g.gamesdb ? `gamesdb:${g.gamesdb}` : null),
        manualAnticheat: g.manual_anticheat ?? null,
        neverLoads: g.no_anticheat ? null : (g.refused_anticheat ?? null),
        prerelease: g.prerelease ?? null,
        seenIn: g.seen_in ?? [],
        package: g.package ?? null,
        devBuild: g.dev_build ?? false,
      })),
    )
    .sort((a, b) => compare(sortName(a.name), sortName(b.name)));
}

const sortName = (name: string) => name.replace(/^the\s+/i, "");

/** Text as the finder compares it: no case, spaces, punctuation, accents or full-width forms, and
 * every Turkish i alike. The marks Thai and Devanagari write their vowels with stay. */
const fold = (s: string) =>
  s
    .replace(/[™℠]/g, "") // NFKC would make letters of them.
    .normalize("NFKC")
    .toLowerCase()
    .replace(/ı/g, "i")
    .normalize("NFD")
    .replace(/[\u0300-\u036f]/g, "")
    .normalize("NFC")
    .replace(/[^\p{L}\p{N}\p{M}]+/gu, "");

// Made by scripts/game-names.mjs, by Steam app id and language.
const localNames: Record<string, Record<string, string[]>> = gameNames;

/** The names the finder finds a game by: Headstart's own, and Steam's in the language shown. */
const rowNames = (row: CatalogRow): string[] => [row.name, ...(localNames[String(row.art)]?.[languageCode()] ?? [])];

/** Whether one of the game's names holds `query`. An empty query matches every game. */
export function rowMatches(row: CatalogRow, query: string): boolean {
  const q = fold(query);
  return rowNames(row).some((name) => fold(name).includes(q));
}

export function filterRows(rows: CatalogRow[], query: string): CatalogRow[] {
  return rows.filter((r) => rowMatches(r, query));
}

/** What a game has to have been seen working in to be listed, as 3D and VR are set. VR on a screen in
 * front of the player shows them the game's 3D picture. `hasVr`: Linux has none, whatever its settings say. */
export function wantedIn(stereo: Pick<StereoSettings, "enabled">, vr: Pick<VrSettings, "enabled" | "mode">, hasVr: boolean): SeenIn[] {
  const wanted = new Set<SeenIn>();
  if (stereo.enabled) wanted.add("3d");
  if (hasVr && vr.enabled) wanted.add(vr.mode === "inside" ? "vr" : "3d");
  return [...wanted];
}

export function worksIn(row: CatalogRow, wanted: SeenIn[]): boolean {
  return wanted.every((w) => row.seenIn.includes(w));
}

/** The art ids among `rows`, each once, to ask which have box art: Steam app ids in order,
 * then the others. */
export function artIds(rows: CatalogRow[]): ArtId[] {
  const ids = [...new Set(rows.flatMap((r) => (r.art === null ? [] : [r.art])))];
  const steam = ids.filter((id): id is number => typeof id === "number").sort((a, b) => a - b);
  const others = ids.filter((id): id is string => typeof id === "string").sort();
  return [...steam, ...others];
}

/** An art id in words, for a problem the page lists. */
export function artName(id: ArtId): Msg {
  if (typeof id === "number") return { key: "boxart.id.steam", args: { id: String(id) } };
  return id.startsWith("gamesdb:")
    ? { key: "boxart.id.gamesdb", args: { id: id.slice("gamesdb:".length) } }
    : { key: "boxart.id.microsoft", args: { id } };
}

/** Art on this PC that did not load from `url`. */
export const artNotLoaded = (game: string, id: ArtId, url: string): Msg => ({ key: "boxart.notLoaded", args: { game, art: artName(id) }, detail: url });

/**
 * The running process of a supported game this row's profile is for: by the profile Headstart
 * picked for it, else by its executable, or for a Java game, by what its Java launcher runs
 * (every Java game is javaw.exe). Some profiles share an executable and only the pick tells
 * them apart. A package's dev build shares its game's executable, and a running game is always
 * the game's own row.
 */
export function runningPid(row: CatalogRow, games: GameRow[]): number | null {
  if (row.devBuild) return null;
  const exes = row.exes.map((e) => e.toLowerCase());
  const ours = (g: GameRow) => {
    const profile = g.info?.profile;
    if (profile?.state === "named") return profile.game === row.name;
    return exes.includes(`${g.name}.exe`.toLowerCase()) || (g.java_main !== null && row.javaMains.includes(g.java_main));
  };
  const g = games.find((g) => g.info?.supported && ours(g));
  return g ? g.pid : null;
}

export type RowAction =
  | { kind: "running"; pid: number }
  | { kind: "starting" }
  | { kind: "play"; store: Told }
  | { kind: "none" };

/**
 * What a row offers: the running game, a game Play started that is on its way, Play for a game
 * a store has installed, or nothing. `starting` holds the row keys Headstart says are on their way.
 */
export function rowAction(row: CatalogRow, games: GameRow[], installed: Record<string, Told>, starting: ReadonlySet<string>): RowAction {
  const pid = runningPid(row, games);
  if (pid !== null) return { kind: "running", pid };
  if (starting.has(row.key)) return { kind: "starting" };
  const store = installed[row.key];
  return store ? { kind: "play", store } : { kind: "none" };
}

/** What the page knows of the games' box art on this PC. */
export interface ArtOnPc {
  found: Set<ArtId>;
  /** Steam games whose only art is the portrait Steam generated from the landscape header, which
   * Headstart can replace with a real cover. Filled in as the page reads each game's art. */
  generated: Set<ArtId>;
  /** Games with no art that Headstart cannot download on this PC. */
  unavailable: Set<ArtId>;
}

/** The games with no art on this PC, or only Steam's generated portrait, that Headstart can
 * download art for. Empty until the art has been looked for. */
export function artMissing(ids: ArtId[], art: ArtOnPc | null): ArtId[] {
  if (art === null) return [];
  return ids.filter((id) => (!art.found.has(id) || art.generated.has(id)) && !art.unavailable.has(id));
}

/** The games the page could offer box art for: those missing it that the player has not been
 * asked about. */
export function artToOffer(ids: ArtId[], art: ArtOnPc | null, offered: ArtId[]): ArtId[] {
  return artMissing(ids, art).filter((id) => !offered.includes(id));
}

/** `rows` with the games Headstart listed most recently first, by the day it first listed each
 * (`firstListed`, by name). Games listed the same day keep their order; a game with no day
 * goes last. */
export function newestFirst(rows: CatalogRow[], firstListed: Record<string, string>): CatalogRow[] {
  return [...rows].sort((a, b) => (firstListed[b.name] ?? "").localeCompare(firstListed[a.name] ?? ""));
}

/** How many of the `count` new games the Games page shows are installed on this PC, in words. */
export function newGamesInstalledNote(count: number, installed: number): string {
  if (installed === 0) return t(count === 1 ? "games.new.note.oneAway" : "games.new.note.none");
  if (installed === count) return t(count === 1 ? "games.new.note.oneHere" : "games.new.note.all");
  return t("games.new.note.some", { count: installed });
}

/** The new games the Games page shows, once each by name: released rows, not a package's dev
 * build or a pre-release profile, whose names are in `unshown`. */
export function newRows(rows: CatalogRow[], unshown: string[]): CatalogRow[] {
  const wanted = new Set(unshown);
  const seen = new Set<string>();
  return rows.filter((r) => {
    if (r.devBuild || r.prerelease !== null || !wanted.has(r.name) || seen.has(r.name)) return false;
    seen.add(r.name);
    return true;
  });
}

/** One titled list of tiles on the Games page. `id` stays the same while the title comes and
 * goes, so its tiles are not made again. */
export interface GameSection {
  id: "all" | "favourites" | "pre" | "released" | "installed" | "not-installed" | "pre-not-installed";
  title: Key | null;
  rows: CatalogRow[];
  /** Where Headstart looks for installs is said under this section. */
  storesNote: boolean;
  /** What pre-release means is said under this section. */
  prereleaseNote: boolean;
}

/**
 * The Games page's sections for `rows`, in the order shown, leaving out any with no game. The
 * favourites come first. Only a development build's catalog has pre-release games; grouped, the
 * installed ones get their own section before the installed games and the rest one last.
 * `isInstalled` is null while the stores are unread or could not be read, and then nothing is
 * split by install.
 */
export function gameSections(
  rows: CatalogRow[],
  { oneList, favourites, isInstalled }: { oneList: boolean; favourites: ReadonlySet<string>; isInstalled: ((r: CatalogRow) => boolean) | null },
): GameSection[] {
  const hearted = rows.filter((r) => favourites.has(r.key));
  const others = rows.filter((r) => !favourites.has(r.key));
  const released = others.filter((r) => r.prerelease === null);
  const pre = others.filter((r) => r.prerelease !== null);
  const section = (id: GameSection["id"], title: Key | null, rows: CatalogRow[]) => ({ id, title, rows });
  const byInstall = isInstalled
    ? [
        section("pre", "games.section.prerelease", pre.filter(isInstalled)),
        section("installed", "games.section.installed", released.filter(isInstalled)),
        section("not-installed", "games.section.notInstalled", released.filter((r) => !isInstalled(r))),
        section("pre-not-installed", "games.section.prereleaseNotInstalled", pre.filter((r) => !isInstalled(r))),
      ]
    : [
        section("pre", "games.section.prerelease", pre),
        section("released", pre.length > 0 ? "games.section.released" : hearted.length > 0 ? "games.section.other" : null, released),
      ];
  const sections = (
    oneList ? [section("all", "games.section.all", [...hearted, ...others])] : [section("favourites", "games.section.favourites", hearted), ...byInstall]
  ).filter((s) => s.rows.length > 0);
  const listed = (id: GameSection["id"], listing?: (r: CatalogRow) => boolean) => sections.find((s) => s.id === id && (!listing || s.rows.some(listing)));
  const notInstalled = (r: CatalogRow) => isInstalled !== null && !isInstalled(r);
  const parked = (r: CatalogRow) => r.prerelease !== null;
  // Under the section of games that are not installed, or else under one that lists some; under
  // the favourites only when no other section has one.
  const storesUnder = listed("not-installed") ?? listed("pre-not-installed") ?? listed("all", notInstalled) ?? listed("favourites", notInstalled);
  // Under the first section that lists such a game, the favourites last.
  const prereleaseUnder = sections.find((s) => s.id !== "favourites" && s.rows.some(parked)) ?? listed("favourites", parked);
  return sections.map((s) => ({ ...s, storesNote: s === storesUnder, prereleaseNote: s === prereleaseUnder }));
}
