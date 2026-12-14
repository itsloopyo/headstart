// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { useEffect, useMemo, useState, useSyncExternalStore, type ReactNode } from "react";
import { artMissing, catalogRows } from "@/lib/catalog";
import { Said, num, problemOf, t, toldText, type Told } from "@/lib/i18n";
import { ipc, type BoxArtDownloaded, type CatalogBackend, type StartupView } from "@/lib/ipc";
import { LanguageRow } from "./LanguageRow";
import { changeSetting, useSettings } from "@/lib/settings";
import { smallButton } from "./buttons";
import { Failed, type Failure } from "./Failed";
import { Problem, Switch } from "./OptionControls";
import { UpdateRow } from "./UpdateRow";
import { downloadArt, useArtProgress, useBoxArt } from "@/lib/useBoxArt";
import { ArtProgress } from "./BoxArtDialog";

/** Headstart's own settings, which are not a game's. `catalog` is every backend's games, null
 * until read. */
export function HeadstartGroup({ catalog }: { catalog: CatalogBackend[] | null }) {
  const [startup, setStartup] = useState<StartupView | null>(null);
  const [problem, setProblem] = useState<Failure | null>(null);
  useEffect(() => {
    ipc.startWithWindows().then(setStartup, (e) => setProblem({ lead: "settings.startup.read_failed", why: problemOf(e) }));
  }, []);
  const change = async (on: boolean) => {
    setProblem(null);
    try {
      setStartup(await ipc.setStartWithWindows(on));
    } catch (e) {
      setProblem({ lead: "settings.startup.change_failed", why: problemOf(e) });
    }
  };
  return (
    <div className="space-y-2">
      <h2 className="text-xs font-medium uppercase tracking-wide text-muted">HeadStart</h2>
      <LanguageRow />
      <div className="flex items-start justify-between gap-3 rounded-xl border border-line/80 bg-panel/60 px-4 py-3">
        <div className="min-w-0">
          <div id="startup-label" className="text-sm font-medium text-ink">
            {t("settings.startup.label")}
          </div>
          <p id="startup-help" className="text-xs text-muted">
            {t("settings.startup.help")}
          </p>
          {startup?.other && <p className="selectable text-xs text-muted">{t("settings.startup.other", { path: startup.other })}</p>}
        </div>
        {startup && (
          <Switch on={startup.on} labelledBy="startup-label" describedBy="startup-help" onChange={(on) => void change(on)} />
        )}
      </div>
      {problem && (
        <Problem>
          <Failed {...problem} />
        </Problem>
      )}
      <CloseToTrayRow />
      <QuietGamesRow />
      <UpdateRow />
      <BoxArtRow catalog={catalog} />
      <AskCameraRow />
      <FirewallWarningRow />
      <PackagesRow />
    </div>
  );
}

/** What the downloads take on disk, in MB or GB. */
function sizeText(bytes: number): string {
  const mb = bytes / (1024 * 1024);
  if (mb >= 1024) return t("settings.packages.size.gb", { size: num(mb / 1024, 1) });
  return mb >= 1 ? t("settings.packages.size.mb", { size: num(mb, 0) }) : t("settings.packages.size.small");
}

/** The head tracking Headstart downloaded for games that have a package, and a button that deletes all of it. */
function PackagesRow() {
  const [bytes, setBytes] = useState<number | null>(null);
  const [deleting, setDeleting] = useState(false);
  const [deleted, setDeleted] = useState(false);
  const [problem, setProblem] = useState<Failure | null>(null);
  const read = () => ipc.packagesSize().then(setBytes, (e) => setProblem({ lead: "settings.packages.read_failed", why: problemOf(e) }));
  useEffect(() => {
    void read();
  }, []);
  const remove = async () => {
    setProblem(null);
    setDeleted(false);
    setDeleting(true);
    try {
      await ipc.deletePackages();
      setDeleted(true);
    } catch (e) {
      setProblem({ lead: "settings.packages.delete_failed", why: problemOf(e) });
    } finally {
      setDeleting(false);
      await read();
    }
  };
  return (
    <div className="space-y-2 rounded-xl border border-line/80 bg-panel/60 px-4 py-3">
      <div className="flex items-start justify-between gap-3">
        <div className="min-w-0">
          <div className="text-sm font-medium text-ink">{t("settings.packages.label")}</div>
          <p id="packages-help" className="text-xs text-muted">
            {t("settings.packages.help")}
          </p>
          <p className="text-xs text-muted" role="status">
            {bytes === null ? "" : bytes === 0 ? (deleted ? t("settings.packages.deleted") : t("settings.packages.none")) : sizeText(bytes)}
          </p>
        </div>
        <button type="button" disabled={!bytes || deleting} onClick={() => void remove()} aria-describedby="packages-help" className={`flex-none ${smallButton}`}>
          {t("settings.packages.delete")}
        </button>
      </div>
      {problem && (
        <Problem>
          <Failed {...problem} />
        </Problem>
      )}
    </div>
  );
}

/** The games whose message in front of the game the player turned off, each with a button that
 * turns it back on: why Auto inject left the game alone, by its game key, and that it runs its Linux
 * build, by its game key after "linux:" (src-tauri/src/linux_build.rs). Shown only while there are some. */
function QuietGamesRow() {
  const settings = useSettings().state;
  const [problem, setProblem] = useState<Told | null>(null);
  if (settings?.state !== "ready" || settings.view.quiet_games.length === 0) return null;
  const again = async (game: string) => {
    setProblem(null);
    try {
      await changeSetting({ kind: "reset", key: { key: "quiet_game", game } });
    } catch (e) {
      setProblem(problemOf(e));
    }
  };
  return (
    <div className="space-y-2 rounded-xl border border-line/80 bg-panel/60 px-4 py-3">
      <div id="quiet-label" className="text-sm font-medium text-ink">
        {t("settings.quiet.label")}
      </div>
      <p className="text-xs text-muted">{t("settings.quiet.help")}</p>
      <ul aria-labelledby="quiet-label" className="space-y-1">
        {settings.view.quiet_games.map((key) => {
          // A game key is "<backend>/<game name>"; the Linux build's message puts "linux:" before it.
          const game = key.slice(key.indexOf("/") + 1);
          const name = key.startsWith("linux:") ? t("settings.quiet.linux", { game }) : game;
          return (
            <li key={key} className="flex items-center justify-between gap-3 text-sm text-ink">
              <span className="min-w-0 truncate">{name}</span>
              <button type="button" className={smallButton} aria-label={t("settings.quiet.again_for", { game: name })} onClick={() => void again(key)}>
                {t("settings.quiet.again")}
              </button>
            </li>
          );
        })}
      </ul>
      {problem && (
        <Problem>
          <Failed lead="control.not_saved.setting" why={problem} />
        </Problem>
      )}
    </div>
  );
}

/** Whether the window's close button keeps Headstart running in the tray or quits it. */
function CloseToTrayRow() {
  const settings = useSettings().state;
  const [problem, setProblem] = useState<Told | null>(null);
  if (settings?.state !== "ready") return null;
  const change = async (on: boolean) => {
    setProblem(null);
    try {
      await changeSetting(on ? { kind: "reset", key: { key: "close_to_tray" } } : { kind: "set", setting: { key: "close_to_tray", value: false } });
    } catch (e) {
      setProblem(problemOf(e));
    }
  };
  return (
    <SwitchRow
      id="closetotray"
      title={t("settings.tray.label")}
      help={t("settings.tray.help")}
      on={settings.view.close_to_tray}
      problem={problem}
      onChange={(v) => void change(v)}
    />
  );
}

type Step =
  | { kind: "idle" }
  | { kind: "looking" }
  | { kind: "downloading"; count: number; problems: Told[] }
  | { kind: "done"; result: BoxArtDownloaded; problems: Told[] }
  | { kind: "failed"; problem: Failure; problems: Told[] };

// Outlives Settings, so a download that runs on after the page is left still shows how it went
// when the page is back. Looking needs the page, so it is the page's own state.
let lastStep: Step = { kind: "idle" };
let mounts = 0;
const stepListeners = new Set<() => void>();
function setLastStep(step: Step) {
  lastStep = step;
  for (const f of stepListeners) f();
}
const subscribeStep = (f: () => void) => {
  stepListeners.add(f);
  return () => stepListeners.delete(f);
};

/** Puts the button back to where a fresh window starts, for tests. */
export function resetDownloadNow() {
  lastStep = { kind: "idle" };
  mounts = 0;
}

function ToldList({ of }: { of: Told[] }) {
  return (
    <ul className="selectable mt-1 list-disc space-y-0.5 pl-5">
      {of.map((told) => (
        <li key={toldText(told)}>
          <Said msg={told} />
        </li>
      ))}
    </ul>
  );
}

/** How a finished box art download went. `problems` are the games whose art could not be read
 * before it. */
function Downloaded({ result: { got, failed }, problems }: { result: BoxArtDownloaded; problems: Told[] }) {
  if (got.length === 0 && failed.length === 0) {
    return problems.length === 0 ? t("settings.box_art.none_missing") : t("settings.box_art.none_found");
  }
  return (
    <>
      <p>{got.length > 0 ? t("settings.box_art.got", { count: got.length }) : t("settings.box_art.got_none")}</p>
      {failed.length > 0 && (
        <>
          <p>{t("settings.box_art.failed", { count: failed.length })}</p>
          <ToldList of={failed} />
        </>
      )}
    </>
  );
}

/** Downloads box art for every supported game with none on this PC, or only the stand-in Steam
 * makes from a wide banner, whether or not the Games page asked about it before. */
function DownloadBoxArtNow({ catalog }: { catalog: CatalogBackend[] | null }) {
  const stored = useSyncExternalStore(subscribeStep, () => lastStep);
  const progress = useArtProgress();
  // A download the Games page started.
  const elsewhere = stored.kind !== "downloading" ? progress : null;
  const [looking, setLooking] = useState(false);
  const step: Step = looking ? { kind: "looking" } : stored;
  const rows = useMemo(() => catalogRows(catalog ?? []), [catalog]);
  const { art, onPc, generatedProblems, error, ids } = useBoxArt(rows, looking);
  useEffect(() => {
    const mount = ++mounts;
    return () => {
      // A result shown when the page is left goes with it; one that comes in later waits for the
      // page. The check waits a turn, since StrictMode mounts the page again at once.
      const shown = lastStep.kind === "done" || lastStep.kind === "failed" ? lastStep : null;
      setTimeout(() => {
        if (shown && mounts === mount && lastStep === shown) setLastStep({ kind: "idle" });
      });
    };
  }, []);
  useEffect(() => {
    if (!looking) return;
    if (error) {
      setLooking(false);
      setLastStep({ kind: "failed", problem: { lead: "settings.box_art.look_failed", why: error }, problems: [] });
      return;
    }
    if (onPc === null || art === null) return;
    const problems = [...art.problems, ...generatedProblems];
    const missing = artMissing(ids, onPc);
    setLooking(false);
    if (missing.length === 0) {
      setLastStep({ kind: "done", result: { got: [], failed: [] }, problems });
      return;
    }
    setLastStep({ kind: "downloading", count: missing.length, problems });
    void (async () => {
      try {
        // The games are answered for, as a yes to the Games page's offer would.
        await changeSetting({ kind: "set", setting: { key: "box_art_offered", value: missing } });
      } catch (e) {
        setLastStep({ kind: "failed", problem: { lead: "settings.box_art.save_failed", why: problemOf(e) }, problems });
        return;
      }
      try {
        setLastStep({ kind: "done", result: await downloadArt(missing), problems });
      } catch (e) {
        setLastStep({ kind: "failed", problem: { lead: "settings.box_art.download_failed", why: problemOf(e) }, problems });
      }
    })();
  }, [looking, error, art, onPc, generatedProblems, ids]);
  const busy = step.kind === "looking" || step.kind === "downloading" || elsewhere !== null;
  let said: ReactNode = null;
  if (catalog === null) said = t("settings.box_art.waiting");
  else if (elsewhere) said = <ArtProgress progress={elsewhere} />;
  else if (step.kind === "looking") said = t("settings.box_art.looking");
  else if (step.kind === "downloading") said = <ArtProgress progress={progress ?? { done: 0, total: step.count, failed: 0 }} />;
  else if (step.kind === "done") said = <Downloaded result={step.result} problems={step.problems} />;
  const problems = step.kind === "downloading" || step.kind === "done" || step.kind === "failed" ? step.problems : [];
  return (
    <div className="space-y-2 border-t border-line/60 pt-2">
      <button
        type="button"
        className={smallButton}
        disabled={busy || catalog === null}
        onClick={() => {
          setLastStep({ kind: "idle" });
          setLooking(true);
        }}
      >
        {t("settings.box_art.now")}
      </button>
      {said && (
        <div role="status" data-boxart-now className="text-xs text-muted">
          {said}
        </div>
      )}
      {problems.length > 0 && (
        <Problem>
          {t("settings.box_art.unread")}
          <ToldList of={problems} />
        </Problem>
      )}
      {step.kind === "failed" && (
        <Problem>
          <Failed {...step.problem} />
        </Problem>
      )}
    </div>
  );
}

/** Whether the Games page offers to download missing box art, and a button that downloads it now. */
function BoxArtRow({ catalog }: { catalog: CatalogBackend[] | null }) {
  const settings = useSettings().state;
  const [problem, setProblem] = useState<Told | null>(null);
  if (settings?.state !== "ready") return null;
  const on = settings.view.box_art.ask;
  const change = async (ask: boolean) => {
    setProblem(null);
    try {
      if (ask) {
        // Asks about every game with no box art again, not only new ones.
        await changeSetting({ kind: "reset", key: { key: "box_art_offered" } });
        await changeSetting({ kind: "reset", key: { key: "box_art_ask" } });
      } else {
        await changeSetting({ kind: "set", setting: { key: "box_art_ask", value: false } });
      }
    } catch (e) {
      setProblem(problemOf(e));
    }
  };
  return (
    <SwitchRow
      id="boxart"
      title={t("settings.box_art.label")}
      help={t("settings.box_art.help")}
      on={on}
      problem={problem}
      onChange={(v) => void change(v)}
    >
      <DownloadBoxArtNow catalog={catalog} />
    </SwitchRow>
  );
}

/** Whether the window asks the player to pick a webcam when several are plugged in and none was chosen, or the chosen one is not plugged in. */
function AskCameraRow() {
  const settings = useSettings().state;
  const [problem, setProblem] = useState<Told | null>(null);
  if (settings?.state !== "ready") return null;
  const change = async (ask: boolean) => {
    setProblem(null);
    try {
      await changeSetting(
        ask ? { kind: "reset", key: { key: "webcam_ask_camera" } } : { kind: "set", setting: { key: "webcam_ask_camera", value: false } },
      );
    } catch (e) {
      setProblem(problemOf(e));
    }
  };
  return (
    <SwitchRow
      id="askcamera"
      title={t("settings.ask_camera.label")}
      help={t("settings.ask_camera.help")}
      on={settings.view.webcam.ask_camera}
      problem={problem}
      onChange={(v) => void change(v)}
    />
  );
}

/** Turns the Windows Firewall warning back on. Shown once the player has turned it off, where it
 * showed, and then until they leave the page. */
function FirewallWarningRow() {
  const settings = useSettings().state;
  const [problem, setProblem] = useState<Told | null>(null);
  const on = settings?.state !== "ready" || settings.view.firewall_warning;
  const [wasOff, setWasOff] = useState(!on);
  if (!on && !wasOff) setWasOff(true);
  if (!wasOff) return null;
  const change = async (warn: boolean) => {
    setProblem(null);
    try {
      await changeSetting(warn ? { kind: "reset", key: { key: "firewall_warning" } } : { kind: "set", setting: { key: "firewall_warning", value: false } });
    } catch (e) {
      setProblem(problemOf(e));
    }
  };
  return (
    <SwitchRow id="firewall" title={t("settings.firewall.label")} help={t("settings.firewall.help")} on={on} problem={problem} onChange={(v) => void change(v)} />
  );
}

/** One of Headstart's settings that is on or off, with its help and why a change to it failed. */
function SwitchRow({
  id,
  title,
  help,
  on,
  problem,
  onChange,
  children,
}: {
  /** Starts the ids of the title and the help, which name and describe the switch. */
  id: string;
  title: string;
  help: string;
  on: boolean;
  problem: Told | null;
  onChange: (on: boolean) => void;
  /** More of the setting, under the switch. */
  children?: ReactNode;
}) {
  return (
    <div className="space-y-2 rounded-xl border border-line/80 bg-panel/60 px-4 py-3">
      <div className="flex items-start justify-between gap-3">
        <div className="min-w-0">
          <div id={`${id}-label`} className="text-sm font-medium text-ink">
            {title}
          </div>
          <p id={`${id}-help`} className="text-xs text-muted">
            {help}
          </p>
        </div>
        <Switch on={on} labelledBy={`${id}-label`} describedBy={`${id}-help`} onChange={onChange} />
      </div>
      {problem && (
        <Problem>
          <Failed lead="control.not_saved.setting" why={problem} />
        </Problem>
      )}
      {children}
    </div>
  );
}
