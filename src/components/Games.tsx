// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { memo, useCallback, useEffect, useMemo, useRef, useState } from "react";
import { Gamepad2, Radar, Sparkles } from "lucide-react";
import { num, problemOf, Said, t, type Key, type Msg, type Told } from "@/lib/i18n";
import {
  ipc,
  type BoxArtDownloaded,
  type CatalogBackend,
  type GameRow,
  type PackagesView,
  type PackageView,
  type PluginState,
  type SeenIn,
  type StereoSettings,
  type VrSettings,
} from "@/lib/ipc";
import { smallButton } from "@/components/buttons";
import { BoxArtDialog } from "@/components/BoxArtDialog";
import { useArtOffer, useBoxArt } from "@/lib/useBoxArt";
import { GameSettingsDialog } from "@/components/GameSettingsDialog";
import { PackageDialog } from "@/components/PackageDialog";
import { GetGameDialog } from "@/components/GetGameDialog";
import { GameTile } from "@/components/GameTile";
import { Finder, useFinder } from "@/components/Finder";
import { PlayOnlineWarning, PlayWarning } from "@/components/AnticheatWarning";
import { PlayPluginOffer } from "@/components/PluginWarning";
import { Switch } from "@/components/OptionControls";
import { changeSetting } from "@/lib/settings";
import { useInstalled } from "@/lib/useInstalled";
import { usePlays } from "@/lib/usePlays";
import { useNewGames } from "@/lib/useNewGames";
import {
  catalogRows,
  filterRows,
  gameSections,
  newGamesInstalledNote,
  newRows,
  newestFirst,
  rowAction,
  wantedIn,
  worksIn,
  type CatalogRow,
  type Trouble,
} from "@/lib/catalog";

/** A switch for one of the Games page's list settings, off by default. Off resets the setting,
 * so the file goes back to its default. */
function ListSwitch({
  on,
  setting,
  id,
  label,
  failed,
  onError,
}: {
  on: boolean;
  setting: "one_game_list" | "newest_first";
  id: string;
  label: string;
  /** Says that it could not be changed. */
  failed: Trouble["lead"];
  onError: (e: Trouble | null) => void;
}) {
  const flip = (next: boolean) => {
    onError(null);
    changeSetting(next ? { kind: "set", setting: { key: setting, value: true } } : { kind: "reset", key: { key: setting } }).catch((e) =>
      onError({ lead: failed, why: problemOf(e) }),
    );
  };
  return (
    <div className="flex items-center gap-2">
      <Switch on={on} labelledBy={id} onChange={flip} />
      <span id={id} className="text-xs text-muted">
        {label}
      </span>
    </div>
  );
}

const trouble = (lead: Trouble["lead"], why: Told | null): Trouble | null => (why === null ? null : { lead, why });

/** A grid of game tiles. `section` marks a Games page section's grid, where a pressed heart's
 * focus is looked for. */
function TileGrid({ rows, tile, label, section }: { rows: CatalogRow[]; tile: (r: CatalogRow) => JSX.Element; label: string; section?: string }) {
  return (
    <ul className="grid grid-cols-[repeat(auto-fill,minmax(9.5rem,1fr))] gap-x-4 gap-y-5" aria-label={label} data-games={section}>
      {rows.map((r) => (
        <li key={r.key} className="min-w-0">
          {tile(r)}
        </li>
      ))}
    </ul>
  );
}

/** The games Headstart lists for the first time since the player last looked, installed ones
 * first, until the player dismisses them. */
function NewGamesSection({
  rows,
  installed,
  tile,
  onDismiss,
}: {
  rows: CatalogRow[];
  /** Whether a store has the game installed, null until known. */
  installed: ((r: CatalogRow) => boolean) | null;
  tile: (r: CatalogRow) => JSX.Element;
  onDismiss: () => void;
}) {
  const yours = installed ? rows.filter(installed) : [];
  const others = installed ? rows.filter((r) => !installed(r)) : rows;
  const note = installed ? newGamesInstalledNote(rows.length, yours.length) : null;
  return (
    <section
      aria-labelledby="new-games-title"
      className="relative overflow-hidden rounded-2xl border border-action/40 bg-gradient-to-br from-action/15 via-panel/70 to-panel/40 px-5 pb-5 pt-4 shadow-lg shadow-black/20"
    >
      <div className="flex items-start justify-between gap-4">
        <div className="min-w-0">
          <p className="flex items-center gap-1.5 text-[11px] font-medium uppercase tracking-wide text-action">
            <Sparkles className="h-3.5 w-3.5" aria-hidden />
            {t("games.new.eyebrow")}
          </p>
          <h2 id="new-games-title" className="mt-1 text-lg font-semibold text-ink">
            {t("games.new.title", { count: rows.length })}
          </h2>
          {note && <p className="mt-0.5 text-sm text-muted">{note}</p>}
        </div>
        <button type="button" onClick={onDismiss} className={`${smallButton} flex-none`}>
          {t("games.dismiss")}
        </button>
      </div>
      <div className="mt-4 space-y-4">
        {yours.length > 0 && (
          <div className="space-y-2">
            {others.length > 0 && <h3 className="text-xs font-medium uppercase tracking-wide text-muted">{t("games.new.here")}</h3>}
            <TileGrid rows={yours} tile={tile} label={t("games.new.list.here")} />
          </div>
        )}
        {others.length > 0 && (
          <div className="space-y-2">
            {yours.length > 0 && <h3 className="text-xs font-medium uppercase tracking-wide text-muted">{t("games.section.notInstalled")}</h3>}
            <TileGrid rows={others} tile={tile} label={t(installed ? "games.new.list.away" : "games.new.list")} />
          </div>
        )}
      </div>
      <p className="mt-4 text-xs text-muted">{t("games.new.hint")}</p>
    </section>
  );
}

/** Marks the setup card dismissed, kept in the window's own storage as the tips are (lib/tips.ts). */
const SETUP_DISMISSED = "setup-card-dismissed";

/** Shown until the tracker is live or a game is on, or for good once dismissed: where to begin. */
function SetupCard({ onTracker, onDismiss }: { onTracker: () => void; onDismiss: () => void }) {
  return (
    <section aria-labelledby="setup-title" className="rounded-xl border border-line/80 bg-panel/60 px-4 py-4">
      <div className="flex items-start justify-between gap-4">
        <h2 id="setup-title" className="text-sm font-medium text-ink">
          {t("games.setup.title")}
        </h2>
        <button type="button" onClick={onDismiss} aria-describedby="setup-title" className={`${smallButton} flex-none`}>
          {t("games.dismiss")}
        </button>
      </div>
      <ol className="mt-3 grid gap-3 sm:grid-cols-2">
        <li className="flex items-start gap-3">
          <Radar className="mt-0.5 h-4 w-4 flex-none text-muted" aria-hidden />
          <div className="min-w-0 space-y-2">
            <p className="text-sm text-ink">{t("games.setup.tracker.title")}</p>
            <p className="text-xs text-muted">{t("games.setup.tracker.help")}</p>
            <button type="button" onClick={onTracker} className={smallButton}>
              {t("games.setup.tracker.open")}
            </button>
          </div>
        </li>
        <li className="flex items-start gap-3">
          <Gamepad2 className="mt-0.5 h-4 w-4 flex-none text-muted" aria-hidden />
          <div className="min-w-0 space-y-2">
            <p className="text-sm text-ink">{t("games.setup.start.title")}</p>
            <p className="text-xs text-muted">{t("games.setup.start.help")}</p>
          </div>
        </li>
      </ol>
    </section>
  );
}

/** Problems that leave the page usable, listed quietly; nothing when there are none. */
function ProblemList({ title, problems }: { title: string; problems: Told[] }) {
  if (problems.length === 0) return null;
  return (
    <div className="selectable max-w-3xl text-xs text-muted">
      <p>{title}</p>
      <ul className="mt-1 list-disc space-y-0.5 pl-5">
        {problems.map((p) => (
          <li key={JSON.stringify(p)}>
            <Said msg={p} />
          </li>
        ))}
      </ul>
    </div>
  );
}

const worksText = (wanted: SeenIn[], stereoOn: boolean): Key =>
  wanted.length > 1 ? "games.works.both" : wanted[0] === "vr" ? "games.works.vr" : stereoOn ? "games.works.stereo" : "games.works.screen";

export const Games = memo(function Games({
  catalog,
  error,
  packages,
  packagesError,
  onPackageAsked,
  games,
  onSelect,
  trackerLive,
  onTracker,
  oneList,
  newestFirst: byNewest,
  favourites,
  stereo,
  vr,
  everyGame,
  onEveryGame,
}: {
  catalog: CatalogBackend[] | null;
  error: Told | null;
  /** Headstart's catalog of packages and what of each is on this PC; null until first read. */
  packages: PackagesView | null;
  packagesError: Told | null;
  /** Something that may start a package's download was asked of Headstart, and is answered
   * when the promise settles: the packages are read each second until then. */
  onPackageAsked: (asked: Promise<unknown>) => void;
  games: GameRow[];
  onSelect: (pid: number) => void;
  trackerLive: boolean;
  onTracker: () => void;
  oneList: boolean;
  newestFirst: boolean;
  /** The row keys of the games the player marked with the heart. */
  favourites: string[];
  stereo: StereoSettings;
  vr: VrSettings;
  /** The player asked for the games not known to work in 3D or VR too, with those on. */
  everyGame: boolean;
  onEveryGame: (every: boolean) => void;
}) {
  const { query, setQuery, finding, input: findInput, close: closeFinder } = useFinder();
  const rows = useMemo(() => catalogRows(catalog ?? []), [catalog]);
  const { installed, error: installedError } = useInstalled();
  const { art, onPc, generatedProblems, error: artError, ids, version: artVersion } = useBoxArt(rows);
  const offer = useArtOffer(ids, onPc);
  // Art that was found but could not be shown or read on the page.
  const [shownProblems, setShownProblems] = useState<Told[]>([]);
  const addProblem = useCallback((p: Told) => setShownProblems((list) => (list.some((had) => JSON.stringify(had) === JSON.stringify(p)) ? list : [...list, p])), []);
  // Every tile tries its art again at a new version, and says again what still does not load.
  useEffect(() => setShownProblems([]), [artVersion]);
  const [downloadProblems, setDownloadProblems] = useState<Told[]>([]);
  const downloaded = (result: BoxArtDownloaded) => setDownloadProblems(result.failed);
  // Art that neither reads nor loads is said by both.
  const artProblems = [...new Map([...(art?.problems ?? []), ...generatedProblems, ...shownProblems].map((p) => [JSON.stringify(p), p])).values()];
  const [downloadError, setDownloadError] = useState<Told | null>(null);
  const downloadPackage = (pkg: PackageView) => {
    setDownloadError(null);
    const asked = ipc.downloadPackage(pkg.id, pkg.dev);
    onPackageAsked(asked);
    asked.catch((e) => setDownloadError(problemOf(e)));
  };
  /** The package that is the game's head tracking, its dev build for a dev build's tile. */
  const packageOf = (r: CatalogRow) => (r.package ? (packages?.packages.find((p) => p.id === r.package && p.dev === r.devBuild) ?? null) : null);
  const catalogProblems = [packagesError, packages?.catalog_error, packages?.store_error, downloadError].filter((p): p is Told => !!p);
  // Pressed Play, until Headstart has answered and been asked what is on its way.
  const [pressed, setPressed] = useState<ReadonlySet<string>>(() => new Set());
  const [startError, setStartError] = useState<Trouble | null>(null);
  const { starting, failed: playFailed, error: playsError, read: readPlays } = usePlays();
  const onTheirWay = useMemo(() => new Set([...starting, ...pressed]), [starting, pressed]);
  // The game whose warning shows before Play starts it: PunkBuster's first where it has it, then
  // the one about playing it online (`online`, its paragraphs) where it has that.
  // The games Play is reading the warnings of, so a second press meanwhile starts nothing.
  const asking = useRef(new Set<string>());
  const [warnPlay, setWarnPlay] = useState<{ row: CatalogRow; online: Msg[] | null; step: "punkbuster" | "online" } | null>(null);
  // The game Play offers to set up for HeadStart's plugin before it starts.
  const [offerPlugin, setOfferPlugin] = useState<{ row: CatalogRow; state: PluginState } | null>(null);
  // The game whose settings are open from its tile.
  const [configuring, setConfiguring] = useState<CatalogRow | null>(null);
  // The game whose stores are open from its tile.
  const [getting, setGetting] = useState<CatalogRow | null>(null);
  const [dismissError, setDismissError] = useState<Trouble | null>(null);
  const [listError, setListError] = useState<Trouble | null>(null);

  const onDisk = useMemo(() => new Set(installed?.on_disk), [installed]);
  const linuxBuilds = useMemo(() => new Set(installed?.linux_builds), [installed]);
  const trackingOnly = useMemo(() => new Set(installed?.tracking_only), [installed]);
  const actions = new Map(rows.map((r) => [r.key, rowAction(r, games, installed?.games ?? {}, onTheirWay)]));
  // A store lists it, or it is running or starting, which only an installed game does.
  const isInstalled = (r: CatalogRow) => onDisk.has(r.key) || actions.get(r.key)!.kind !== "none";
  const { view: newView, error: newError, dismiss: dismissNew } = useNewGames();
  const wanted = wantedIn(stereo, vr);
  const works = rows.filter((r) => worksIn(r, wanted));
  const listed = everyGame ? rows : works;
  const found = filterRows(listed, query);
  const matching = byNewest && newView ? newestFirst(found, newView.first_listed) : found;
  const fresh = newView ? newRows(listed, newView.unshown) : [];
  // One that is left out was not there to be seen, and is new still when it is listed.
  const dismissFresh = (unshown: string[]) => {
    const seen = new Set(listed.map((r) => r.name));
    const unseen = new Set(rows.map((r) => r.name).filter((name) => !seen.has(name)));
    return dismissNew(unshown.filter((name) => !unseen.has(name)));
  };
  const pinned = useMemo(() => new Set(favourites), [favourites]);
  const groups = gameSections(matching, { oneList, favourites: pinned, isInstalled: installed ? isInstalled : null });
  const gameOn = games.some((g) => g.backend_loaded);

  /** `tracking`: turn head tracking on once it comes up; for a game with PunkBuster, the player
   * accepted its warning. `acceptedOnline`: the player accepted the warning about playing it online. */
  const start = (r: CatalogRow, tracking: boolean, acceptedOnline = false) => {
    const { key, name } = r;
    setStartError(null);
    const unpress = () =>
      setPressed((s) => {
        const next = new Set(s);
        next.delete(key);
        return next;
      });
    setPressed((s) => new Set(s).add(key));
    const started = ipc.startGame(key, tracking, tracking && r.manualAnticheat !== null, acceptedOnline);
    // Play with head tracking downloads the game's package first when it is not here or a newer one is out.
    if (tracking && r.package) onPackageAsked(started);
    started.then(
      () => readPlays().then(unpress),
      (e) => {
        unpress();
        setStartError({ lead: "games.error.start", args: { game: name }, why: problemOf(e) });
      },
    );
  };
  // Play turns head tracking on, except in a game Headstart never loads into. A game with
  // PunkBuster, or one that may ban players online, asks first, every time, before the game starts
  // rather than in front of it.
  const play = (r: CatalogRow) => {
    if (r.neverLoads) return start(r, false);
    if (asking.current.has(r.key)) return;
    asking.current.add(r.key);
    setStartError(null);
    Promise.all([ipc.playOnlineWarning(r.key), ipc.pluginState(r.key)])
      .then(
        ([online, plugin]) => {
          if (plugin && !plugin.set_up) setOfferPlugin({ row: r, state: plugin });
          else if (r.manualAnticheat) setWarnPlay({ row: r, online, step: "punkbuster" });
          else if (online) setWarnPlay({ row: r, online, step: "online" });
          else start(r, true);
        },
        (e) => setStartError({ lead: "games.error.start", args: { game: r.name }, why: problemOf(e) }),
      )
      .finally(() => asking.current.delete(r.key));
  };
  const setUpAndStart = (r: CatalogRow) =>
    ipc.pluginSetUp(r.key).then(
      () => start(r, true),
      (e) => setStartError({ lead: "games.error.start", args: { game: r.name }, why: problemOf(e) }),
    );
  const dismiss = (key: string) => {
    setDismissError(null);
    ipc.playDismiss(key).then(readPlays, (e) => setDismissError({ lead: "games.error.dismiss", why: problemOf(e) }));
  };
  const [setupDismissed, setSetupDismissed] = useState(() => Boolean(localStorage.getItem(SETUP_DISMISSED)));
  const dismissSetup = () => {
    localStorage.setItem(SETUP_DISMISSED, "1");
    setSetupDismissed(true);
  };
  // What the last heart press changed, for a screen reader: the keyboard does not follow the tile.
  const [favouriteSaid, setFavouriteSaid] = useState("");
  // Where in which list a heart was pressed, until the page shows the change.
  const pressedAt = useRef<{ key: string; on: boolean; list: string; index: number } | null>(null);
  const setFavourite = (r: CatalogRow, on: boolean) => {
    setListError(null);
    const list = groups.find((g) => g.rows.includes(r))!;
    const at = { key: r.key, on, list: list.id, index: list.rows.indexOf(r) };
    pressedAt.current = at;
    changeSetting(on ? { kind: "set", setting: { key: "favourite_game", value: r.key } } : { kind: "reset", key: { key: "favourite_game", game: r.key } }).then(
      () => setFavouriteSaid(t(on ? "games.favourite.added" : "games.favourite.removed", { game: r.name })),
      (e) => {
        if (pressedAt.current === at) pressedAt.current = null;
        setListError({ lead: on ? "games.error.favourite.add" : "games.error.favourite.remove", args: { game: r.name }, why: problemOf(e) });
      },
    );
  };
  // The pressed tile moves away, which can drop the keyboard focus its heart held, or carry it off
  // to wherever the tile went. The focus stays at the place in the list instead, on the tile that
  // moved up into it, so the player can go on down the list.
  useEffect(() => {
    const at = pressedAt.current;
    if (!at || pinned.has(at.key) !== at.on) return;
    pressedAt.current = null;
    const hearts = (list: string) => [...document.querySelectorAll<HTMLElement>(`${list} [data-favourite]`)];
    const moved = hearts("[data-games]").find((b) => b.dataset.favourite === at.key);
    // Pressed on its tile under New in Headstart, which stays where it is, or the focus has since gone elsewhere.
    if (document.activeElement !== document.body && document.activeElement !== moved) return;
    const there = hearts(`[data-games="${at.list}"]`);
    // With its list gone, the last game it held keeps the focus.
    (there[Math.min(at.index, there.length - 1)] ?? moved)?.focus({ preventScroll: true });
  }, [favourites, pinned]);

  const tile = (r: CatalogRow) => (
    <GameTile
      row={r}
      art={r.art !== null && (art?.found.has(r.art) ?? false)}
      artVersion={artVersion}
      generated={r.art !== null && (onPc?.generated.has(r.art) ?? false)}
      installed={installed ? isInstalled(r) : null}
      linuxBuild={linuxBuilds.has(r.key)}
      needsProton={vr.enabled && r.seenIn.includes("vr") && trackingOnly.has(r.key)}
      action={actions.get(r.key)!}
      onPlay={() => play(r)}
      onGet={() => setGetting(r)}
      onSelect={onSelect}
      favourite={pinned.has(r.key)}
      onFavourite={(on) => setFavourite(r, on)}
      onSettings={r.package || (r.exes.length > 0 && !r.exes.some((e) => /[*?]/.test(e))) ? () => setConfiguring(r) : null}
      pkg={packageOf(r)}
      onDownload={downloadPackage}
      onProblem={addProblem}
    />
  );

  return (
    <section className="enter-panel flex flex-col gap-5" aria-labelledby="games-title">
      <h1 id="games-title" className="sr-only">
        {t("games.title")}
      </h1>
      <p className="sr-only" role="status">
        {favouriteSaid}
      </p>
      {finding && <Finder query={query} onQuery={setQuery} matches={matching.length} input={findInput} onClose={closeFinder} />}
      {!trackerLive && !gameOn && !setupDismissed && <SetupCard onTracker={onTracker} onDismiss={dismissSetup} />}
      {fresh.length > 0 && !query.trim() && newView && (
        <NewGamesSection rows={fresh} installed={installed ? isInstalled : null} tile={tile} onDismiss={() => void dismissFresh(newView.unshown)} />
      )}
      {!catalog && !error && <p className="text-sm text-muted">{t("games.loading")}</p>}

      {[
        trouble("games.error.profiles", error),
        startError,
        trouble("games.error.installed", installedError),
        trouble("games.error.artSearch", artError),
        trouble("games.error.plays", playsError),
        dismissError,
        listError,
        newError,
      ]
        .filter((e): e is Trouble => e !== null)
        .map((e) => (
          <div key={JSON.stringify(e)} role="alert" className="selectable rounded-xl border border-fault/40 bg-fault/10 px-4 py-3 text-sm text-ink">
            <p>{t(e.lead, e.args)}</p>
            <p>
              <Said msg={e.why} />
            </p>
          </div>
        ))}

      {playFailed.map((f) => (
        <div
          key={f.key}
          role="alert"
          className="flex items-start justify-between gap-4 rounded-xl border border-caution/40 bg-caution/10 px-4 py-3 text-sm text-ink"
        >
          <p className="selectable">
            <Said msg={f.message} />
          </p>
          <button type="button" className={`${smallButton} flex-none`} onClick={() => dismiss(f.key)}>
            {t("games.dismiss")}
          </button>
        </div>
      ))}

      {warnPlay?.step === "punkbuster" && warnPlay.row.manualAnticheat && (
        <PlayWarning
          name={warnPlay.row.name}
          anticheat={warnPlay.row.manualAnticheat}
          onClose={() => setWarnPlay(null)}
          onStart={(tracking) => {
            if (tracking && warnPlay.online) return setWarnPlay({ ...warnPlay, step: "online" });
            setWarnPlay(null);
            start(warnPlay.row, tracking);
          }}
        />
      )}
      {warnPlay?.step === "online" && warnPlay.online && (
        <PlayOnlineWarning
          name={warnPlay.row.name}
          paragraphs={warnPlay.online}
          onClose={() => setWarnPlay(null)}
          onStart={(tracking) => {
            setWarnPlay(null);
            start(warnPlay.row, tracking, tracking);
          }}
        />
      )}

      {offerPlugin && (
        <PlayPluginOffer
          name={offerPlugin.row.name}
          state={offerPlugin.state}
          onClose={() => setOfferPlugin(null)}
          onStart={(setUp) => {
            setOfferPlugin(null);
            if (setUp) void setUpAndStart(offerPlugin.row);
            else start(offerPlugin.row, false);
          }}
        />
      )}

      {configuring &&
        (configuring.package ? (
          <PackageDialog row={configuring} pkg={packageOf(configuring)} onAsked={onPackageAsked} onClose={() => setConfiguring(null)} />
        ) : (
          <GameSettingsDialog row={configuring} onClose={() => setConfiguring(null)} />
        ))}

      {getting && <GetGameDialog row={getting} onClose={() => setGetting(null)} />}

      {offer.missing && <BoxArtDialog missing={offer.missing} onDownloaded={downloaded} onClose={offer.close} />}

      <ProblemList title={t("games.art.notDownloaded")} problems={downloadProblems} />
      <ProblemList title={t("games.art.unread")} problems={artProblems} />
      <ProblemList title={t("games.installed.problems")} problems={installed?.problems ?? []} />
      <ProblemList title={t("games.catalog.problems")} problems={catalogProblems} />

      {catalog && (
        <div className={`flex flex-wrap items-center gap-x-6 gap-y-2 ${finding ? "pr-[19rem]" : ""}`}>
          <ListSwitch on={oneList} setting="one_game_list" id="one-list-label" label={t("games.oneList")} failed="games.error.listed" onError={setListError} />
          <ListSwitch on={byNewest} setting="newest_first" id="newest-first-label" label={t("games.newestFirst")} failed="games.error.sorted" onError={setListError} />
        </div>
      )}

      {catalog && works.length < rows.length && (
        <div className="flex flex-wrap items-center gap-x-4 gap-y-2 rounded-xl border border-line/80 bg-panel/60 px-4 py-3">
          {!everyGame && <p className="text-sm text-ink">{t(worksText(wanted, stereo.enabled))}</p>}
          <button type="button" onClick={() => onEveryGame(!everyGame)} className={smallButton}>
            {everyGame ? t("games.works.only") : t("games.works.others", { count: rows.length - works.length })}
          </button>
        </div>
      )}

      {catalog && query.trim() && filterRows(rows, query).length === 0 && (
        <p className="text-sm text-muted">{t("games.noMatch", { query: query.trim() })}</p>
      )}

      {groups.map((group) => (
        <div key={group.id} className="space-y-3">
          {group.title && (
            <div>
              <div className="flex items-baseline gap-2">
                <h2 className="text-xs font-medium uppercase tracking-wide text-muted">{t(group.title)}</h2>
                <span className="text-xs tabular-nums text-muted" data-testid="section-count">
                  <span aria-hidden>{num(group.rows.length)}</span>
                  <span className="sr-only">{t("games.count", { count: group.rows.length })}</span>
                </span>
              </div>
              {group.storesNote && (
                <p className="mt-1 text-xs text-muted">{t("games.storesNote")}</p>
              )}
              {group.prereleaseNote && (
                <p className="mt-1 text-xs text-muted">{t(group.id === "all" || group.id === "favourites" ? "games.prereleaseNote.mixed" : "games.prereleaseNote")}</p>
              )}
            </div>
          )}
          <TileGrid
            rows={group.rows}
            tile={tile}
            label={group.title ? t("games.list.of", { section: t(group.title) }) : t("games.list")}
            section={group.id}
          />
        </div>
      ))}
    </section>
  );
});
