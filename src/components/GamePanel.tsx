// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { memo, useEffect, useState } from "react";
import { Check, ClipboardCopy, FlaskConical, FolderOpen, Hand, LoaderCircle, Minus, Power, TriangleAlert } from "lucide-react";
import { problemOf, Safety, Said, t, type Told } from "@/lib/i18n";
import { ipc, type GameOptions as Options, type GameRow, type GameStatus, type OldModOffer } from "@/lib/ipc";
import { hotkeySummary } from "@/lib/options";
import { aimFailures, featureTitle } from "@/lib/features";
import { gameTitle } from "@/lib/game";
import { backendSteps, type Step } from "@/lib/steps";
import { isUntested, profileRequest } from "@/lib/untested";
import { problemReport } from "@/lib/report";
import { unlessSame } from "@/lib/same";
import { useSettings } from "@/lib/settings";
import { onWindows } from "@/lib/system";
import { manualAnticheat, warnName } from "@/lib/manual";
import type { WarnFor } from "./AnticheatWarning";
import { DiscordLink } from "./Discord";
import { Failed, type Failure } from "./Failed";
import { closedFlatpak, type ClosedGame } from "./FlatpakAccess";
import { GameOptions } from "./GameOptions";
import { PluginSetup } from "@/components/PluginSetup";
import { MouseLook } from "./MouseLook";

/** How often the page asks for the backend's progress in the game. */
const STATUS_EVERY_MS = 1000;
// Reads in a row that find a game closed to HeadStart before the page stops asking.
const CLOSED_READS = 3;
/** How often the page looks for an old head tracking mod in the game. */
const OLD_MOD_EVERY_MS = 5000;

export const GamePanel = memo(function GamePanel({
  game,
  shown,
  trackerLive,
  port,
  onOldMod,
  onWarn,
  onFlatpak,
}: {
  game: GameRow;
  /** Headstart's window is on screen. Off screen the page asks the game nothing and keeps what it had. */
  shown: boolean;
  trackerLive: boolean;
  port: number;
  /** Opens the old mod dialog for this game's old mod. */
  onOldMod: (offer: OldModOffer) => void;
  /** Opens the warning a game with PunkBuster needs accepted before Headstart turns it on. */
  onWarn: (game: WarnFor) => void;
  /** Has the window ask to let this game's Flatpak app see HeadStart's folders. */
  onFlatpak: (game: ClosedGame) => void;
}) {
  const oldMod = useOldMod(game, shown);
  const [status, setStatus] = useState<GameStatus | null>(null);
  const [enabling, setEnabling] = useState(false);
  const [error, setError] = useState<Failure | null>(null);
  // Apart from `error`, so a poll that reads again clears its own failure and not a Turn on's.
  const [pollError, setPollError] = useState<Told | null>(null);
  const [options, setOptions] = useState<Options | null>(null);
  const [optionsError, setOptionsError] = useState<Told | null>(null);

  // Read again on focus: the backend writes the file itself when a mode hotkey is pressed in game.
  useEffect(() => {
    setOptions(null);
    setOptionsError(null);
    if (!game.info?.supported || game.package) return;
    let live = true;
    const read = () =>
      ipc.gameOptions(game.pid).then(
        (o) => {
          if (!live) return;
          // A game that has ended keeps the options last read until the games list drops it.
          if (o === null) {
            setOptionsError(null);
            return;
          }
          setOptions(o);
          setOptionsError(null);
        },
        (e) => live && setOptionsError(problemOf(e)),
      );
    void read();
    window.addEventListener("focus", read);
    return () => {
      live = false;
      window.removeEventListener("focus", read);
    };
  }, [game.pid, game.info?.supported, game.package]);

  useEffect(() => {
    setStatus(null);
    setError(null);
    setPollError(null);
  }, [game.pid, game.info?.supported]);

  useEffect(() => {
    if (!shown || !game.info?.supported) return;
    let stopped = false;
    let closedReads = 0;
    const poll = async () => {
      try {
        const s = await ipc.gameStatus(game.pid);
        if (stopped) return;
        // The game has ended: what was last read stays until the games list drops it, a moment
        // later, rather than a failed read showing as a problem.
        if (s === null) {
          setPollError(null);
          stopped = true;
          clearInterval(id);
          return;
        }
        setStatus(unlessSame<GameStatus | null>(s));
        setPollError(null);
        // A game part way through closing can read as closed to HeadStart for a moment.
        closedReads = s.closed ? closedReads + 1 : 0;
        if (closedReads === CLOSED_READS) {
          stopped = true;
          clearInterval(id);
        }
      } catch (e) {
        if (!stopped) setPollError(problemOf(e));
      }
    };
    void poll();
    const id = setInterval(poll, STATUS_EVERY_MS);
    return () => {
      stopped = true;
      clearInterval(id);
    };
  }, [game.pid, game.info?.supported, shown]);

  const enable = async (tryUntested: boolean) => {
    setEnabling(true);
    setError(null);
    try {
      await ipc.enableGame(game.pid, tryUntested);
      const s = await ipc.gameStatus(game.pid);
      if (s !== null) setStatus(s);
      if (!game.package) {
        const o = await ipc.gameOptions(game.pid);
        if (o !== null) setOptions(o);
      }
    } catch (e) {
      const why = problemOf(e);
      const closed = closedFlatpak(why);
      if (closed) onFlatpak({ pid: game.pid, closed });
      else setError({ lead: "game.error.turn_on", why });
    } finally {
      setEnabling(false);
    }
  };

  const settings = useSettings().state;
  const exe = `${game.name}.exe`;
  const loaded = status?.loaded ?? game.backend_loaded;
  const closed = status?.closed ?? null;
  const aimFailed = loaded && status?.status ? aimFailures(status.status.features) : [];
  const untested = isUntested(game);
  // The backend knows only once it is in the game: one game of its engine can draw in a way it has no second eye for.
  const seen3d = loaded ? status?.status?.features.find((f) => f.name === "stereo") : undefined;
  const works3d = seen3d ? seen3d.off === null : game.info?.stereo;
  // A package says it once it runs in the game, and one from before it had VR never does.
  const seenVr = loaded ? status?.status?.features.find((f) => f.name === "vr") : undefined;
  const worksVr = seenVr ? seenVr.off === null : game.info?.packaged ? status?.status?.phase.state !== "running" : works3d;
  const view = settings?.state === "ready" && game.info?.supported && !game.parked ? settings.view : null;
  const no3d = !works3d && !!view?.stereo.enabled;
  const noVr = !worksVr && onWindows() && !!view?.vr.enabled;
  const refused = no3d || noVr ? seen3d?.renderer : null;
  const elsewhere = (no3d || noVr) && seen3d?.why === "others_server" ? "status.why.others_server" : null;
  const hdr = (no3d || noVr) && seen3d?.why === "hdr";
  const manual = manualAnticheat(game);
  // Auto head tracking's note for such a game says what the page already shows.
  const autoNote = manual && typeof game.auto_note === "object" && game.auto_note?.key === "auto.manual" ? null : game.auto_note;
  const noteKey = typeof game.auto_note === "object" ? game.auto_note?.key : undefined;
  // Set up here, in place of a note sending the player elsewhere for it. It stays up once done,
  // with the note that the game wants a start with Play.
  // Which profile the player loaded is not known, so this stands only until the game reads one.
  const aboutControls = noteKey === "plugin.no_controls" || noteKey === "plugin.controls_unread";
  const unread = autoNote && aboutControls && !status?.status?.view;
  const plugin = noteKey === "plugin.needed" || noteKey === "plugin.not_played" ? game.info?.plugin : null;
  const failed: Failure | null = error ?? (pollError === null ? null : { lead: "game.error.status", why: pollError });
  const pending = game.info?.supported && game.info.profile?.state === "pending" ? game.info.profile.reason : null;
  const prerelease = game.info?.profile?.state === "named" ? (game.info.profile.prerelease ?? null) : null;

  return (
    <section key={game.pid} className="enter-panel flex min-h-0 flex-col gap-5" aria-labelledby="game-title">
      <header className="flex items-start justify-between gap-6">
        <div className="min-w-0">
          <h1 id="game-title" className="truncate font-display text-2xl font-semibold text-ink">
            {gameTitle(game)}
          </h1>
          <p className="mt-1 truncate text-sm text-muted">
            {game.info && game.info.engine !== "unknown"
              ? t("game.exe_engine", { exe, engine: game.info.label })
              : game.info?.supported
                ? exe
                : t("game.exe_engine_unknown", { exe })}
          </p>
        </div>
        {game.info?.supported && !game.info.plugin && !loaded && !untested && !pending && !game.parked && !closed && (
          <button
            type="button"
            onClick={() => (manual ? onWarn({ pid: game.pid, name: warnName(game), anticheat: manual }) : void enable(false))}
            disabled={enabling}
            className="flex flex-none items-center gap-2 rounded-xl bg-action px-5 py-3 text-sm font-semibold text-white shadow-[0_8px_24px_-8px_rgba(61,139,234,0.7)] transition-[transform,background-color] hover:bg-[#4E98F0] active:translate-y-px disabled:opacity-70"
          >
            {enabling ? <LoaderCircle className="h-4 w-4 flex-none animate-spin" aria-hidden /> : <Power className="h-4 w-4" aria-hidden />}
            {t(enabling ? "game.turning_on" : "game.turn_on")}
          </button>
        )}
      </header>

      {failed && (
        <div role="alert" className="selectable flex gap-3 rounded-xl border border-fault/40 bg-fault/10 px-4 py-3 text-sm text-ink">
          <TriangleAlert className="mt-0.5 h-4 w-4 flex-none text-fault" aria-hidden />
          <span>
            <Failed {...failed} />
          </span>
        </div>
      )}

      {plugin && <PluginSetup gameKey={plugin} reload={noteKey} />}

      {unread && (
        <div role="note" className="selectable flex gap-3 rounded-xl border border-caution/40 bg-caution/10 px-4 py-3 text-sm text-ink">
          <TriangleAlert className="mt-0.5 h-4 w-4 flex-none text-caution" aria-hidden />
          <span>
            <Said msg={autoNote} />
          </span>
        </div>
      )}

      {autoNote && !aboutControls && !(plugin && noteKey === "plugin.needed") && !closed && !closedFlatpak(autoNote) && !(untested && !loaded) && !game.parked && (
        <p className="selectable text-sm text-muted">
          <Said msg={autoNote} />
        </p>
      )}

      {closed && (
        <div role="note" className="selectable flex gap-3 rounded-xl border border-line px-4 py-3 text-sm text-ink">
          <TriangleAlert className="mt-0.5 h-4 w-4 flex-none text-caution" aria-hidden />
          <span>
            <Said msg={closed} />
          </span>
        </div>
      )}

      {aimFailed.length > 0 && (
        <div role="alert" className="selectable flex gap-3 rounded-xl border border-caution/40 bg-caution/10 px-4 py-3 text-sm text-ink">
          <TriangleAlert className="mt-0.5 h-4 w-4 flex-none text-caution" aria-hidden />
          <div className="space-y-1">
            <p className="font-semibold">{t("game.aim_failed.title")}</p>
            {aimFailed.map((what) => (
              <p key={what}>{what}</p>
            ))}
            <p className="text-muted">{t("game.aim_failed.next")}</p>
          </div>
        </div>
      )}

      {prerelease && (
        <div role="note" className="flex gap-3 rounded-xl border border-caution/40 bg-caution/10 px-4 py-3 text-sm text-ink">
          <FlaskConical className="mt-0.5 h-4 w-4 flex-none text-caution" aria-hidden />
          <div className="selectable space-y-1">
            <p className="font-semibold">{t(game.parked ? "game.prerelease.parked_title" : "game.prerelease.title")}</p>
            <p lang="en">{prerelease}</p>
            {game.parked && <p className="text-muted">{t("game.prerelease.parked")}</p>}
          </div>
        </div>
      )}

      {manual && (
        <div role="note" className="flex gap-3 rounded-xl border border-caution/40 bg-caution/10 px-4 py-3 text-sm text-ink">
          <Hand className="mt-0.5 h-4 w-4 flex-none text-caution" aria-hidden />
          <div className="space-y-1">
            <p className="font-semibold">
              <Safety k={loaded ? "anticheat.manual.on" : "anticheat.manual.note"} args={{ anticheat: manual }} />
            </p>
            <p>
              <Safety k={loaded ? "anticheat.manual.loaded" : "anticheat.manual.how"} args={{ anticheat: manual }} />
            </p>
          </div>
        </div>
      )}

      {oldMod.offer && (
        <div role="note" className="flex flex-wrap items-center justify-between gap-3 rounded-xl border border-caution/40 bg-caution/10 px-4 py-3 text-sm text-ink">
          <span className="min-w-0">{t("game.oldmod.installed", { mod: oldMod.offer.mod_name })}</span>
          <button type="button" onClick={() => onOldMod(oldMod.offer!)} className="flex-none rounded-lg border border-line px-3 py-1.5 text-sm text-ink transition-colors hover:bg-raised">
            {t(oldMod.offer.cannot_remove ? "game.oldmod.about" : "game.oldmod.take_out")}
          </button>
        </div>
      )}
      {oldMod.error && (
        <p className="text-sm text-fault">
          <Failed lead="game.error.oldmod" why={oldMod.error} />
        </p>
      )}

      {untested && !loaded && !closed && game.parked && (
        <div role="note" className="flex flex-col gap-3 rounded-xl border border-caution/40 bg-caution/10 px-4 py-4 text-sm text-ink">
          <div className="flex gap-3">
            <FlaskConical className="mt-0.5 h-4 w-4 flex-none text-caution" aria-hidden />
            <div className="space-y-2">
              <p className="font-semibold">{t("game.untested.title")}</p>
              <p>{t("game.untested.parked")}</p>
            </div>
          </div>
          <div className="flex flex-wrap items-center gap-3 pl-7">
            <CopyRequest game={game} log={null} />
            <DiscordLink />
          </div>
        </div>
      )}

      {untested && !loaded && !closed && !game.parked && (
        <div role="note" className="flex flex-col gap-3 rounded-xl border border-caution/40 bg-caution/10 px-4 py-4 text-sm text-ink">
          <div className="flex gap-3">
            <FlaskConical className="mt-0.5 h-4 w-4 flex-none text-caution" aria-hidden />
            <div className="space-y-2">
              <p className="font-semibold">{t("game.untested.title")}</p>
              <p>{t("game.untested.try_help", { engine: game.info!.label })}</p>
              <p className="text-muted">
                <Safety k="anticheat.untested" />
              </p>
            </div>
          </div>
          <div className="flex flex-wrap items-center gap-3 pl-7">
            <button
              type="button"
              onClick={() => void enable(true)}
              disabled={enabling}
              className="flex items-center gap-2 rounded-xl border border-caution/60 px-4 py-2.5 text-sm font-semibold text-ink transition-colors hover:bg-caution/15 disabled:opacity-70"
            >
              {enabling ? <LoaderCircle className="h-4 w-4 flex-none animate-spin" aria-hidden /> : <Power className="h-4 w-4" aria-hidden />}
              {t(enabling ? "game.turning_on" : "game.untested.try")}
            </button>
            <CopyRequest game={game} log={null} />
            <DiscordLink />
          </div>
        </div>
      )}

      {untested && loaded && (
        <div className="flex flex-wrap items-center gap-3 text-sm text-muted">
          <span className="flex items-center gap-2">
            <FlaskConical className="h-4 w-4 flex-none text-caution" aria-hidden />
            {t("game.untested.loaded")}
          </span>
          <CopyRequest game={game} log={status?.log ?? null} />
          <DiscordLink />
        </div>
      )}

      {pending && (
        <p className="text-sm text-muted">
          <Failed lead="game.pending" why={pending} />
        </p>
      )}

      {game.installed_mod && (
        <div role="note" className="flex gap-3 rounded-xl border border-caution/40 bg-caution/10 px-4 py-3 text-sm text-ink">
          <TriangleAlert className="mt-0.5 h-4 w-4 flex-none text-caution" aria-hidden />
          <span>{t("game.installed_mod", { mod: game.installed_mod })}</span>
        </div>
      )}

      {game.probe_error && !closed && (
        <p className="rounded-xl border border-line px-4 py-3 text-sm text-muted">
          <Failed lead="game.error.read" why={game.probe_error} />
        </p>
      )}

      {game.info && !game.info.supported && (
        <p className="text-sm text-muted">
          {game.info.engine === "unknown"
            ? t("game.unsupported.unknown")
            : t("game.unsupported.engine", { engine: game.info.label })}
        </p>
      )}

      {game.info && !game.info.supported && !game.probe_error && <MouseLook game={game} shown={shown} />}

      {game.info?.supported && !loaded && !trackerLive && !game.parked && !closed && (
        <p className="text-sm text-muted">{t("game.no_tracker", { port: String(port) })}</p>
      )}

      {refused && (
        <div role="note" className="selectable flex gap-3 rounded-xl border border-caution/40 bg-caution/10 px-4 py-3 text-sm text-ink">
          <TriangleAlert className="mt-0.5 h-4 w-4 flex-none text-caution" aria-hidden />
          <span>{t(status?.play_picks_renderer ? "game.renderer.unsupported" : "game.renderer.unusable", { renderer: refused })}</span>
        </div>
      )}
      {hdr && (
        <div role="note" className="selectable flex gap-3 rounded-xl border border-caution/40 bg-caution/10 px-4 py-3 text-sm text-ink">
          <TriangleAlert className="mt-0.5 h-4 w-4 flex-none text-caution" aria-hidden />
          <span>{t("status.why.hdr")}</span>
        </div>
      )}
      {elsewhere && (
        <p className="text-sm text-muted">
          <Safety k={elsewhere} />
        </p>
      )}
      {!refused && !elsewhere && !hdr && no3d && <p className="text-sm text-muted">{t("game.stereo.unsupported")}</p>}
      {!refused && !elsewhere && !hdr && noVr && <p className="text-sm text-muted">{t("game.vr.unsupported")}</p>}

      {status && loaded && (
        <div className="grid gap-5 lg:grid-cols-[minmax(0,1fr)_minmax(0,1fr)]">
          <ol className="space-y-3" aria-label={t("game.progress")}>
            {backendSteps(status).map((s) => (
              <StepRow key={s.id} step={s} />
            ))}
          </ol>
          {options && (
            <dl className="space-y-2 text-sm" aria-label={t("game.hotkeys")}>
              {hotkeySummary(options).map(({ id, keys, what }) => (
                <div key={id} className="flex flex-col">
                  <dt className="text-ink">{keys}</dt>
                  <dd className="text-muted">{what}</dd>
                </div>
              ))}
            </dl>
          )}
        </div>
      )}

      {status?.status && loaded && status.status.features.length > 0 && (
        <ul className="space-y-1.5 text-sm" aria-label={t("game.features")}>
          {status.status.features.map((f) => (
            <li key={f.name} className="flex gap-2.5">
              {f.off === null ? (
                <Check className="mt-0.5 h-4 w-4 flex-none text-good" aria-hidden />
              ) : (
                <Minus className="mt-0.5 h-4 w-4 flex-none text-muted" aria-hidden />
              )}
              <span className="min-w-0">
                <span className={f.off === null ? "text-ink" : "text-muted"}>
                  {f.off === null ? featureTitle(f) : t("game.feature_off", { feature: featureTitle(f) })}
                </span>
                {f.off !== null && <span lang="en" className="selectable block text-xs text-muted">{f.off}</span>}
              </span>
            </li>
          ))}
        </ul>
      )}

      {status && loaded && (
        <div className="flex flex-wrap items-center gap-x-5 gap-y-2">
          <button
            type="button"
            onClick={() => {
              setError(null);
              ipc.openPath(status.log).catch((e) => setError({ lead: "game.error.log", why: problemOf(e) }));
            }}
            className="flex w-fit items-center gap-2 text-xs text-muted underline-offset-4 hover:text-ink hover:underline"
          >
            <FolderOpen className="h-3.5 w-3.5" aria-hidden />
            {t("game.show_log")}
          </button>
          {game.info?.profile?.state === "named" && (
            <>
              <CopyReport game={game} status={status} />
              <DiscordLink />
            </>
          )}
        </div>
      )}

      {game.package && (
        <p className="text-sm text-muted">{t("game.package")}</p>
      )}
      {optionsError && (
        <p className="text-sm text-fault">
          <Failed lead="game.error.options" why={optionsError} />
        </p>
      )}
      {options && <GameOptions game={{ pid: game.pid }} options={options} onOptions={setOptions} />}

      {game.engine && game.info && game.engine.evidence.length > 0 && (
        <details className="text-xs text-muted">
          <summary className="w-fit hover:text-ink">{t("game.evidence", { engine: game.info.label })}</summary>
          <ul lang="en" className="selectable mt-2 list-disc space-y-1 pl-5">
            {game.engine.evidence.map((e) => (
              <li key={e}>{e}</li>
            ))}
          </ul>
        </details>
      )}
    </section>
  );
});

/** A link that copies the text `details` makes, and says so, or why it could not. */
function CopyDetails({ label, details }: { label: string; details: () => string | Promise<string> }) {
  const [copied, setCopied] = useState(false);
  const [problem, setProblem] = useState<Told | null>(null);
  const copy = async () => {
    try {
      const text = details();
      await navigator.clipboard.writeText(typeof text === "string" ? text : await text);
      setCopied(true);
      setProblem(null);
    } catch (e) {
      setCopied(false);
      setProblem(problemOf(e));
    }
  };
  return (
    <span className="flex items-center gap-2">
      <button
        type="button"
        onClick={() => void copy()}
        className="flex items-center gap-1.5 text-xs text-muted underline-offset-4 hover:text-ink hover:underline"
      >
        <ClipboardCopy className="h-3.5 w-3.5" aria-hidden />
        {copied ? t("game.copied") : label}
      </button>
      {problem && (
        <span className="text-xs text-fault">
          <Failed lead="game.error.copy" why={problem} />
        </span>
      )}
    </span>
  );
}

function CopyReport({ game, status }: { game: GameRow; status: GameStatus }) {
  return (
    <CopyDetails
      label={t("game.copy_report")}
      details={async () => problemReport(game, status, await ipc.reportFiles(game.pid))}
    />
  );
}

function CopyRequest({ game, log }: { game: GameRow; log: string | null }) {
  return <CopyDetails label={t("game.copy_request")} details={() => ipc.shownText(profileRequest(game, log))} />;
}

/** The old head tracking mod in this game, looked for while its page is open: the backend
 * knows it only once the game's profile is settled, and it can be taken out or kept meanwhile. */
function useOldMod(game: GameRow, shown: boolean) {
  const [offer, setOffer] = useState<OldModOffer | null>(null);
  const [error, setError] = useState<Told | null>(null);
  useEffect(() => {
    setOffer(null);
    setError(null);
  }, [game.pid, game.info?.supported]);
  useEffect(() => {
    if (!shown || !game.info?.supported) return;
    let live = true;
    const look = () =>
      ipc.oldmodCheck(game.pid).then(
        (o) => {
          if (!live) return;
          setOffer(o);
          setError(null);
        },
        (e) => live && setError(problemOf(e)),
      );
    void look();
    const id = setInterval(() => void look(), OLD_MOD_EVERY_MS);
    return () => {
      live = false;
      clearInterval(id);
    };
  }, [game.pid, game.info?.supported, shown]);
  return { offer, error };
}

function StepRow({ step }: { step: Step }) {
  const icon = {
    done: <Check className="h-3.5 w-3.5 text-base" aria-hidden />,
    active: <LoaderCircle className="h-3.5 w-3.5 flex-none animate-spin text-action" aria-hidden />,
    waiting: null,
    failed: <TriangleAlert className="h-3.5 w-3.5 text-fault" aria-hidden />,
  }[step.state];
  const ring = {
    done: "bg-good border-good",
    active: "border-action/60",
    waiting: "border-line",
    failed: "border-fault/60",
  }[step.state];
  return (
    <li className="flex gap-3">
      <span className={`mt-0.5 flex h-5 w-5 flex-none items-center justify-center rounded-full border ${ring}`}>{icon}</span>
      <span className="min-w-0">
        <span className={`block text-sm ${step.state === "waiting" ? "text-muted" : "text-ink"}`}>{t(step.title)}</span>
        {step.why && (
          <span className="block text-xs text-muted">
            <Safety k={step.why} />
          </span>
        )}
        {step.detail && (
          <span lang="en" className="selectable block text-xs text-muted">
            {step.detail}
          </span>
        )}
      </span>
    </li>
  );
}
