// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { useCallback, useEffect, useLayoutEffect, useRef, useState, type ReactNode } from "react";
import { LoaderCircle, TriangleAlert } from "lucide-react";
import { getCurrentWindow } from "@tauri-apps/api/window";
import { ipc, type AlertShown, type AlertView } from "@/lib/ipc";
import { problemOf, Safety, Said, setLanguage, t, type Key, type Told } from "@/lib/i18n";
import { WarningPoints } from "./AnticheatWarning";
import { PluginOffer } from "./PluginWarning";
import { Failed, type Failure } from "./Failed";
import { primaryButton, secondaryButton } from "./buttons";

/**
 * Headstart's window in front of a game (src-tauri/src/alert.rs): the warning before a load into
 * a game that may ban players online, and why Auto inject left a game alone where the player can
 * do something about it. Shows the alert Rust has up, one at a time.
 */
export function AlertWindow() {
  const [view, setView] = useState<AlertView | null>(null);
  const [error, setError] = useState<Told | null>(null);
  // Reads can come back out of order; only the last one asked for counts.
  const asked = useRef(0);
  const read = useCallback(() => {
    const mine = ++asked.current;
    return ipc.alertState().then(
      (v) => {
        if (mine !== asked.current) return;
        setLanguage(v.language);
        setView(v);
        setError(null);
      },
      (e) => {
        if (mine !== asked.current) return;
        setLanguage("en");
        setError(problemOf(e));
      },
    );
  }, []);
  useEffect(() => {
    let live = true;
    const unlisten = ipc.onAlertChanged(() => {
      if (live) void read();
    });
    unlisten.catch((e) => {
      if (!live) return;
      setLanguage("en");
      setError(problemOf(e));
    });
    void read();
    return () => {
      live = false;
      unlisten.then(
        (f) => f(),
        () => undefined,
      );
    };
  }, [read]);

  if (error)
    return (
      <Frame>
        <p className="selectable text-sm text-fault">
          <Failed lead="alert.read_failed" why={error} />
        </p>
        <div className="flex justify-end">
          {/* Closing answers whatever is up with the button that does not go ahead (alert.rs `closed`). */}
          <button type="button" className={secondaryButton} onClick={() => void getCurrentWindow().close()}>
            {t("alert.ok")}
          </button>
        </div>
      </Frame>
    );
  if (!view?.shown) return <div className="h-full bg-panel" />;
  const { id } = view.shown;
  // Answered: blank until Rust hides the window or names the next alert, unless it named it already.
  const answered = () => setView((v) => (v?.shown?.id === id ? { ...v, shown: null } : v));
  return <Alert key={id} shown={view.shown} onAnswered={answered} />;
}

/** The whole window, measured so Rust can size the window to it. `onFitFailed` hears why it could not. */
function Frame({ id, onFitFailed, children }: { id?: number; onFitFailed?: (why: Told) => void; children: ReactNode }) {
  const body = useRef<HTMLDivElement>(null);
  const failed = useRef(onFitFailed);
  failed.current = onFitFailed;
  useLayoutEffect(() => {
    const el = body.current;
    if (!el || id === undefined) return;
    const fit = () => ipc.alertFit(id, Math.ceil(el.getBoundingClientRect().height)).catch((e) => failed.current?.(problemOf(e)));
    void fit();
    const watch = new ResizeObserver(() => void fit());
    watch.observe(el);
    return () => watch.disconnect();
  }, [id]);
  return (
    <div className="scroll-quiet h-full overflow-y-auto bg-panel">
      <div ref={body} className="space-y-4 border border-caution/50 p-5">
        {children}
      </div>
    </div>
  );
}

function Alert({ shown, onAnswered }: { shown: AlertShown; onAnswered: () => void }) {
  const { id, game, said } = shown;
  const [quiet, setQuiet] = useState(false);
  // Turning Headstart on in the game, or taking the answer.
  const [busy, setBusy] = useState<"turning" | "answering" | null>(null);
  const working = busy !== null;
  const [problem, setProblem] = useState<Failure | null>(null);
  const decline = useRef<HTMLButtonElement>(null);

  const answer = async (accept: boolean) => {
    setBusy("answering");
    setProblem(null);
    try {
      await ipc.alertAnswer(id, accept, quiet);
      onAnswered();
    } catch (e) {
      setProblem({ lead: "alert.answer_failed", why: problemOf(e) });
      setBusy(null);
    }
  };
  // PunkBuster: Headstart goes in here, as from the game's page, and the window stays up with
  // why if it could not.
  const turnOn = async (pid: number) => {
    setBusy("turning");
    setProblem(null);
    try {
      await ipc.enableGame(pid, false, true);
    } catch (e) {
      setProblem({ lead: "anticheat.warning.failed", why: problemOf(e) });
      setBusy(null);
      return;
    }
    await answer(true);
  };

  const setUp = async (key: string) => {
    setBusy("answering");
    setProblem(null);
    try {
      await ipc.pluginSetUp(key);
    } catch (e) {
      setProblem({ lead: "plugin.offer.failed", why: problemOf(e) });
      setBusy(null);
      return;
    }
    await answer(true);
  };

  // The button that does not go ahead has the focus, so a key pressed for the game does nothing.
  useEffect(() => decline.current?.focus(), []);
  useEffect(() => {
    const key = (e: KeyboardEvent) => {
      if (e.key === "Escape" && !working) void answer(false);
    };
    window.addEventListener("keydown", key);
    return () => window.removeEventListener("keydown", key);
  });

  let title: ReactNode;
  let body: ReactNode;
  let buttons: { decline: Key; accept: { label: Key; act: () => void } | null };
  switch (said.kind) {
    case "online":
      title = <Safety k="alert.online.title" args={{ game }} />;
      body = said.paragraphs.map((p, i) => (
        <p key={i} className="text-sm text-ink">
          <Said msg={p} />
        </p>
      ));
      buttons = { decline: "online.button.cancel", accept: { label: "online.button.ok", act: () => void answer(true) } };
      break;
    case "manual":
      title = <Safety k="alert.manual.title" args={{ game }} />;
      body = (
        <>
          <p className="text-sm text-ink">
            <Safety k="alert.manual.why" args={{ game, anticheat: said.anticheat }} />
          </p>
          <WarningPoints id="alert-what" anticheat={said.anticheat} />
          <p className="text-sm text-muted">
            <Safety k="alert.manual.play" args={{ game }} />
          </p>
        </>
      );
      buttons = { decline: "alert.manual.leave", accept: { label: "anticheat.warning.accept", act: () => void turnOn(said.pid) } };
      break;
    case "only_play":
      title = <Safety k="alert.only_play.title" args={{ game }} />;
      body = (
        <>
          <p className="text-sm text-ink">
            <Safety k="alert.only_play.why" args={{ game }} />
          </p>
          <p className="text-sm text-ink">
            <Safety k="alert.only_play.fix" args={{ game }} />
          </p>
        </>
      );
      buttons = { decline: "alert.ok", accept: null };
      break;
    case "set_up":
      title = t("plugin.offer.title", { game });
      body = (
        <>
          <PluginOffer id="alert-what" />
          <p className="text-sm text-ink">{t("plugin.offer.then", { game })}</p>
        </>
      );
      buttons = { decline: "plugin.offer.not_now", accept: { label: "plugin.warning.accept", act: () => void setUp(said.key) } };
      break;
    case "restart":
      title = t("plugin.restart.title", { game });
      body = (
        <>
          <p className="text-sm text-ink">{t("plugin.restart.why", { game })}</p>
          <p className="text-sm text-ink">{t("plugin.restart.closes", { game })}</p>
        </>
      );
      buttons = { decline: "plugin.restart.without", accept: { label: "plugin.restart.with", act: () => void answer(true) } };
      break;
    case "linux_build":
      title = t("alert.linux_build.title", { game });
      body = (
        <>
          <p className="text-sm text-ink">{t("alert.linux_build.why", { game })}</p>
          <p className="text-sm text-ink">{t("alert.linux_build.fix", { game })}</p>
        </>
      );
      buttons = { decline: "alert.ok", accept: null };
      break;
  }

  return (
    <Frame id={id} onFitFailed={(why) => setProblem({ lead: "alert.fit_failed", why })}>
      <div role="alertdialog" aria-modal="true" aria-labelledby="alert-title" className="space-y-4">
        <h1 id="alert-title" data-tauri-drag-region className="flex items-center gap-2 font-display text-lg font-semibold text-ink">
          <TriangleAlert className="pointer-events-none h-5 w-5 flex-none text-caution" aria-hidden />
          <span className="pointer-events-none">{title}</span>
        </h1>
        {shown.minimised && <p className="text-sm text-caution">{t("alert.minimised", { game })}</p>}
        {body}
        {shown.quiet && (
          <label className="flex items-center gap-2 text-sm text-muted">
            <input type="checkbox" checked={quiet} disabled={working} onChange={(e) => setQuiet(e.target.checked)} />
            {t(said.kind === "restart" ? "plugin.restart.remember" : "alert.quiet", { game })}
          </label>
        )}
        {busy === "turning" && (
          <p role="status" className="flex items-center gap-2 text-sm text-muted">
            <LoaderCircle className="h-4 w-4 flex-none animate-spin" aria-hidden />
            {t("anticheat.warning.working")}
          </p>
        )}
        {problem && (
          <p role="alert" className="selectable text-sm text-fault">
            <Failed {...problem} />
          </p>
        )}
        <div className="flex flex-wrap justify-end gap-2">
          <button ref={decline} type="button" className={secondaryButton} disabled={working} onClick={() => void answer(false)}>
            <Safety k={buttons.decline} />
          </button>
          {buttons.accept && (
            <button type="button" className={`${primaryButton} flex-col !gap-0`} disabled={working} onClick={buttons.accept.act}>
              <Safety k={buttons.accept.label} />
            </button>
          )}
        </div>
      </div>
    </Frame>
  );
}
