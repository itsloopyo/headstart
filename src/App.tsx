// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { useCallback, useEffect, useRef, useState, type ReactNode } from "react";
import { wantedIn } from "@/lib/catalog";
import { onWindows } from "@/lib/system";
import { GameRail } from "@/components/GameRail";
import { GamePanel } from "@/components/GamePanel";
import { RailWebcamStart } from "@/components/RailControls";
import { Games } from "@/components/Games";
import { Settings } from "@/components/Settings";
import { Support } from "@/components/Support";
import { AutoSwitches } from "@/components/AutoSwitch";
import { ResizeEdges, TitleBar } from "@/components/TitleBar";
import { TrackerChip } from "@/components/TrackerChip";
import { TrackerSources } from "@/components/TrackerSources";
import { TrackerStrip } from "@/components/TrackerStrip";
import { TrackerWarning } from "@/components/TrackerWarning";
import { SettingsChangedOutside, SettingsError } from "@/components/SettingsError";
import { OldModDialog } from "@/components/OldModDialog";
import { AnticheatWarning, type WarnFor } from "@/components/AnticheatWarning";
import { Failed, type Failure } from "@/components/Failed";
import { closedFlatpak, FlatpakAccess, type ClosedGame } from "@/components/FlatpakAccess";
import { ipc, type SettingsView } from "@/lib/ipc";
import { problemOf, Said, setLanguage, t, type Told } from "@/lib/i18n";
import { changedOutside as noteChangedOutside, loadSettings, useSettings } from "@/lib/settings";
import { cameraAsk, sessionState } from "@/lib/webcam";
import { useCatalog } from "@/lib/useCatalog";
import { useGames } from "@/lib/useGames";
import { useOldMods } from "@/lib/useOldMods";
import { useTracker } from "@/lib/useTracker";
import { useWebcam } from "@/lib/useWebcam";
import { useWindowShown } from "@/lib/windowShown";
import { heldByAnotherMod } from "@/lib/tracker";

/** Headstart's settings decide what the window shows: nothing runs, and only the error screen
 * shows, while settings.toml does not read. */
export function App() {
  const { state, changedOutside } = useSettings();
  const [error, setError] = useState<Told | null>(null);
  const [page, setPage] = useState<Page>("catalog");
  useEffect(() => {
    loadSettings().catch((e) => {
      setLanguage("en");
      setError(problemOf(e));
    });
  }, []);
  if (!state)
    return (
      <Shell>
        {error && (
          <p className="px-8 py-6 text-sm text-fault">
            <Failed lead="app.error.settings" why={error} />
          </p>
        )}
      </Shell>
    );
  const language = state.state === "unreadable" ? state.language : state.view.language;
  setLanguage(language);
  if (state.state === "unreadable")
    return (
      <Shell>
        <SettingsError problem={state.problem} />
      </Shell>
    );
  // A change of language starts the page again, so no text is left in the old one.
  return <Main key={language} page={page} setPage={setPage} settings={state.view} changedOutside={changedOutside} />;
}

function Shell({ children }: { children: ReactNode }) {
  return (
    <div className="flex h-full flex-col">
      <ResizeEdges />
      <TitleBar />
      <div className="scroll-quiet min-h-0 flex-1 overflow-y-auto bg-base/[0.97]">{children}</div>
    </div>
  );
}

/** Something the window cannot do, said at the foot of the rail. */
function RailError(failure: Failure) {
  return (
    <p className="selectable border-t border-line px-2 py-3 text-xs text-fault">
      <Failed {...failure} />
    </p>
  );
}

type Page = "game" | "catalog" | "settings" | "tracker" | "support";

function Main({
  page,
  setPage,
  settings,
  changedOutside,
}: {
  page: Page;
  setPage: (page: Page) => void;
  settings: SettingsView;
  changedOutside: Told | null;
}) {
  const windowState = useWindowShown();
  const { tracker, pose, setPort, resetPort, setTracking } = useTracker(windowState.shown);
  const { games, loading, error, refresh: refreshGames } = useGames(windowState.shown);
  const { catalog, error: catalogError, packages, packagesError, during: duringPackageAsk } = useCatalog(windowState.shown);
  const { webcam, setWebcam, error: webcamError } = useWebcam(windowState.shown);
  // A webcam that ran since Headstart started was chosen, or started by Auto webcam; asking again
  // after Auto webcam stops it for another tracker would be noise.
  const [webcamRan, setWebcamRan] = useState(false);
  if (webcam?.session?.running && !webcamRan) setWebcamRan(true);
  const [trackerRan, setTrackerRan] = useState(false);
  if (tracker?.state?.live && !trackerRan) setTrackerRan(true);
  const oldMods = useOldMods(games);
  // The PunkBuster warning, for the game whose page or tray line asked to turn it on.
  const [warning, setWarning] = useState<WarnFor | null>(null);
  const [trayError, setTrayError] = useState<Told | null>(null);
  const [settingsError, setSettingsError] = useState<Failure | null>(null);
  // Why the tray's Attach menu could not turn a game on, shown until the player picks a game.
  const [trayFailed, setTrayFailed] = useState<{ pid: number; name: string; error: Told } | null>(null);
  // The game a Turn on, on its page or in the tray, could not reach through its Flatpak app.
  const [flatpak, setFlatpak] = useState<ClosedGame | null>(null);
  // Behind a dialog the page takes no clicks or focus.
  const body = useRef<HTMLDivElement>(null);
  const dialogShown = !!oldMods.shown || !!warning;
  useEffect(() => {
    if (dialogShown) body.current?.setAttribute("inert", "");
    else body.current?.removeAttribute("inert");
  }, [dialogShown]);
  // Whether the Games page lists every game with 3D or VR on, until what is on changes. Kept here, as that
  // page goes when another shows.
  const [everyGame, setEveryGame] = useState(false);
  const wanted = wantedIn(settings.stereo, settings.vr, onWindows()).join();
  const [wantedWas, setWantedWas] = useState(wanted);
  if (wanted !== wantedWas) {
    setWantedWas(wanted);
    setEveryGame(false);
  }
  const [selected, setSelected] = useState<number | null>(null);
  useEffect(() => {
    let live = true;
    // The tray's Attach menu opened the window on a game: show its page, and the warning it needs.
    const unlisten = ipc.onTrayAttach(async (pick) => {
      if (!live) return;
      // The list can be 15 s old, and a game it lacks cannot be selected.
      await refreshGames();
      if (!live) return;
      setSelected(pick.pid);
      setPage("game");
      const closed = closedFlatpak(pick.error);
      if (closed) setFlatpak({ pid: pick.pid, closed });
      setTrayFailed(pick.error && !closed ? { pid: pick.pid, name: pick.name, error: pick.error } : null);
      if (pick.warn) setWarning({ pid: pick.pid, name: pick.name, anticheat: pick.warn });
    });
    unlisten.catch((e) => live && setTrayError(problemOf(e)));
    return () => {
      live = false;
      unlisten.then(
        (f) => f(),
        () => undefined,
      );
    };
  }, [refreshGames, setPage]);
  // Why a tray item could not do its job, shown on the Tracker page until another page shows.
  const [trayTracker, setTrayTracker] = useState<Told | null>(null);
  useEffect(() => {
    let live = true;
    const unlisten = ipc.onTrayTracker((told) => {
      if (!live) return;
      setPage("tracker");
      setTrayTracker(told.error);
    });
    unlisten.catch((e) => live && setTrayError(problemOf(e)));
    return () => {
      live = false;
      unlisten.then(
        (f) => f(),
        () => undefined,
      );
    };
  }, [setPage]);
  useEffect(() => {
    let live = true;
    // A click on the tray's notification of new games: the Games page shows them.
    const unlisten = ipc.onShowNewGames(() => live && setPage("catalog"));
    unlisten.catch((e) => live && setTrayError(problemOf(e)));
    return () => {
      live = false;
      unlisten.then(
        (f) => f(),
        () => undefined,
      );
    };
  }, [setPage]);
  useEffect(() => {
    let live = true;
    // "Don't tell me again" in the window in front of a game changed a setting.
    const unlisten = ipc.onSettingsChanged(() => {
      if (!live) return;
      loadSettings().then(
        () => live && setSettingsError(null),
        (e) => live && setSettingsError({ lead: "app.error.settings", why: problemOf(e) }),
      );
    });
    // The VR key was pressed in a game, and the player finds out why nothing came of it back here.
    const unlistenRefused = ipc.onSettingsRefused((e) => {
      if (!live) return;
      const say = () => {
        if (!live) return;
        if (e.changed_outside) noteChangedOutside(e.message);
        else setSettingsError({ lead: "control.not_saved.setting", why: e.message });
      };
      // Part of the change may have gone through.
      loadSettings().then(say, say);
    });
    for (const u of [unlisten, unlistenRefused]) u.catch((e) => live && setSettingsError({ lead: "app.error.settings_changes", why: problemOf(e) }));
    return () => {
      live = false;
      for (const u of [unlisten, unlistenRefused])
        u.then(
          (f) => f(),
          () => undefined,
        );
    };
  }, []);
  useEffect(() => {
    if (page !== "tracker") setTrayTracker(null);
  }, [page]);
  useEffect(() => {
    if (selected !== null && games.some((g) => g.pid === selected)) return;
    const first = games.find((g) => g.info?.supported);
    setSelected(first ? first.pid : null);
  }, [games, selected]);

  const game = page === "game" ? (games.find((g) => g.pid === selected) ?? null) : null;
  const selectGame = useCallback((pid: number) => {
    setSelected(pid);
    setPage("game");
    setTrayFailed(null);
  }, [setPage]);
  const openCatalog = useCallback(() => setPage("catalog"), [setPage]);
  const openSettings = useCallback(() => setPage("settings"), [setPage]);
  const openTracker = useCallback(() => setPage("tracker"), [setPage]);
  const openSupport = useCallback(() => setPage("support"), [setPage]);
  const profiles = catalog ? catalog.reduce((n, b) => n + b.games.length, 0) : null;
  const catalogNote = catalogError
    ? t("rail.games.unread")
    : profiles !== null
      ? t("rail.games.profiles", { count: profiles })
      : t("rail.games.reading");
  const live = tracker?.state?.live ?? false;
  const askCamera = cameraAsk({
    wanted: settings.webcam.ask_camera,
    shown: windowState.shown,
    trackerPage: page === "tracker",
    webcamKnown: webcam !== null,
    webcamRan,
    trackerLive: live,
  });
  // "You're good to go" is not true while tracking is stopped or the tracker port will not open.
  const sendOffNow = windowState.shown && tracker !== null && !tracker.stopped && tracker.error === null;
  const port = tracker?.port ?? 4242;
  const session = webcam?.session ?? null;
  const webcamRunning = webcam?.feeds_headstart ?? false;
  const trackerNote = webcamRunning ? t(`rail.tracker.webcam.${sessionState(session)}`) : t("rail.tracker.note");
  const trayProblem = trayFailed && (
    <p role="alert" className="selectable mb-4 rounded-xl border border-fault/40 bg-fault/10 px-4 py-3 text-sm text-ink">
      <Failed
        lead={trayFailed.pid === game?.pid ? "app.tray.this_game" : trayFailed.name ? "app.tray.named_game" : "app.tray.unnamed_game"}
        args={{ game: trayFailed.name }}
        why={trayFailed.error}
      />
    </p>
  );

  return (
    <div className="flex h-full flex-col">
      {oldMods.shown && <OldModDialog key={`${oldMods.shown.game_key}@${oldMods.shown.pid}`} offer={oldMods.shown} onClose={oldMods.close} />}
      {warning && !oldMods.shown && (
        <AnticheatWarning
          key={warning.pid}
          game={warning}
          // A load still running for a warning another replaced must not close the new one.
          onClose={() => setWarning((w) => (w?.pid === warning.pid ? null : w))}
          onFlatpak={setFlatpak}
        />
      )}
      <ResizeEdges />
      <TitleBar>
        <TrackerChip tracker={tracker} webcam={webcamRunning} onOpen={openTracker} />
      </TitleBar>
      <div ref={body} className="flex min-h-0 flex-1 flex-col bg-base/[0.97]">
        <FlatpakAccess games={games} reported={flatpak} />
        {tracker && page !== "tracker" && (
          <TrackerWarning
            tracker={tracker}
            shown={windowState.shown}
            fed={webcamRan || trackerRan}
            // Until the games are listed, a game with a mod of its own could be the one holding it.
            quietPort={loading || (tracker.error !== null && heldByAnotherMod(tracker.error, games))}
            warnFirewall={settings.firewall_warning}
          />
        )}
        <div className="flex min-h-0 flex-1">
          <aside className="scroll-quiet flex w-[300px] flex-none flex-col overflow-y-auto scroll-pb-80 [@media(max-height:740px)]:scroll-pb-52 border-r border-line/70 pt-3">
            <AutoSwitches settings={settings} port={port} tracker={tracker} webcam={webcam} onWebcam={setWebcam} askCamera={askCamera} sendOffNow={sendOffNow} />
            <GameRail
              games={games}
              selected={game ? game.pid : null}
              onSelect={selectGame}
              loading={loading}
              catalogShown={!game && page !== "settings" && page !== "tracker" && page !== "support"}
              catalogNote={catalogNote}
              onCatalog={openCatalog}
              settingsShown={page === "settings"}
              onSettings={openSettings}
              trackerShown={page === "tracker"}
              trackerNote={trackerNote}
              onTracker={openTracker}
              trackerAction={webcam && <RailWebcamStart webcam={webcam} onWebcam={setWebcam} />}
              supportShown={page === "support"}
              onSupport={openSupport}
              port={tracker?.port ?? null}
              errors={
                error || windowState.error || trayError || settingsError || oldMods.error ? (
                  <>
                    {error && <RailError lead="app.error.games" why={error} />}
                    {windowState.error && <RailError lead="app.error.window" why={windowState.error} />}
                    {trayError && <RailError lead="app.error.tray" why={trayError} />}
                    {settingsError && <RailError {...settingsError} />}
                    {oldMods.error && <RailError lead="app.error.oldmods" why={oldMods.error} />}
                  </>
                ) : null
              }
            />
          </aside>
          <main className="flex min-w-0 flex-1 flex-col">
            {changedOutside && <SettingsChangedOutside message={changedOutside} path={settings.path} />}
            <TrackerStrip tracker={tracker} session={webcamRunning ? session : null} pose={pose} onTracker={page === "tracker" ? undefined : openTracker} />
            <div className="scroll-quiet min-h-0 flex-1 overflow-y-auto px-8 py-6">
              {page === "settings" ? (
                <Settings catalog={catalog} games={games} />
              ) : page === "support" ? (
                <Support />
              ) : page === "tracker" ? (
                <>
                  {trayTracker && (
                    <p role="alert" className="selectable mb-4 rounded-xl border border-fault/40 bg-fault/10 px-4 py-3 text-sm text-ink">
                      <Said msg={trayTracker} />
                    </p>
                  )}
                  {webcamError && (
                    <p className="pb-3 text-sm text-fault">
                      <Failed lead="app.error.webcam" why={webcamError} />
                    </p>
                  )}
                  <TrackerSources
                    tracker={tracker}
                    portSet={settings.tracker_port_set}
                    smoothing={settings.tracker_smoothing}
                    trackerResponse={settings.tracker_response}
                    onPort={setPort}
                    onResetPort={resetPort}
                    onTracking={setTracking}
                    webcam={webcam}
                    onWebcam={setWebcam}
                  />
                </>
              ) : game ? (
                <>
                  {trayProblem}
                  <GamePanel key={game.pid} game={game} shown={windowState.shown} trackerLive={live} port={port} onOldMod={oldMods.ask} onWarn={setWarning} onFlatpak={setFlatpak} />
                </>
              ) : (
                <>
                  {page === "game" && trayProblem}
                  <Games
                    catalog={catalog}
                    error={catalogError}
                    packages={packages}
                    packagesError={packagesError}
                    onPackageAsked={duringPackageAsk}
                    games={games}
                    onSelect={selectGame}
                    trackerLive={live}
                    onTracker={openTracker}
                    oneList={settings.one_game_list}
                    newestFirst={settings.newest_first}
                    favourites={settings.favourite_games}
                    stereo={settings.stereo}
                    vr={settings.vr}
                    everyGame={everyGame}
                    onEveryGame={setEveryGame}
                  />
                </>
              )}
            </div>
          </main>
        </div>
      </div>
    </div>
  );
}

