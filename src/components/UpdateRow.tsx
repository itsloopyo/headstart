// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { TriangleAlert } from "lucide-react";
import { useEffect, useRef, useState } from "react";
import { Said, problemOf, t, type Told } from "@/lib/i18n";
import { ipc, type ContentPhase, type UpdateView } from "@/lib/ipc";
import { changeSetting, useSettings } from "@/lib/settings";
import { smallButton } from "./buttons";
import { Failed, type Failure } from "./Failed";
import { Problem, Switch } from "./OptionControls";
import { TestUpdates } from "./TestUpdates";

const RELEASES = "github.com/itsloopyo/headstart/releases";

/** Clicks on where the update stands, which names the running version, that show Test updates. */
const CLICKS_TO_TEST = 7;

type Action = "download" | "install" | "content" | "check";

/** What the row says of where Headstart's own update stands, why when it went wrong, and the one
 * thing the player can do about it. */
export function updateWords(view: UpdateView, automatic: boolean): { text: string; why: Told | null; action: Action | null; label: string } {
  const none = { why: null, action: null, label: "" } as const;
  const { running, phase: p } = view;
  switch (p.state) {
    case "not_installed":
      return { text: t("update.not_installed", { running, url: RELEASES }), ...none };
    case "unchecked":
      return { text: t("update.unchecked", { running }), ...none };
    case "up_to_date":
      return { text: t("update.up_to_date", { running }), ...none };
    case "unreadable":
      return { text: t("update.unreadable", { running, url: RELEASES }), ...none, why: p.why };
    case "available":
      return { text: t("update.available", { version: p.version, running }), why: null, action: "download", label: t("update.action.download") };
    case "downloading":
      return { text: t("update.downloading", { version: p.version, percent: p.total > 0 ? Math.floor((p.done * 100) / p.total) : 0 }), ...none };
    case "ready": {
      const when = automatic ? "next_start" : "by_hand";
      return {
        text: t(`update.ready.${when}${view.asks_password ? "_password" : ""}`, { version: p.version }),
        why: null,
        action: "install",
        label: t("update.action.install"),
      };
    }
    case "waiting":
      return { text: t("update.waiting", { version: p.version, game: p.game }), why: null, action: "install", label: t("update.action.install") };
    case "installing":
      return { text: t("update.installing", { version: p.version }), ...none };
    case "download_failed":
      return { text: t("update.download_failed", { version: p.version }), why: p.why, action: "download", label: t("update.action.retry") };
    case "install_failed":
      return { text: t("update.install_failed", { version: p.version }), why: p.why, action: "download", label: t("update.action.retry") };
  }
}

/** What the row says of the profiles and engines Headstart downloads, or null when there is nothing to say. */
export function contentWords(p: ContentPhase): { text: string; why: Told | null; label: string | null } | null {
  switch (p.state) {
    case "settled":
      return null;
    case "available":
      return { text: t("update.content.available"), why: null, label: t("update.action.download") };
    case "downloading":
      return { text: t("update.content.downloading", { percent: p.total > 0 ? Math.floor((p.done * 100) / p.total) : 0 }), why: null, label: null };
    default:
      return { text: t(`update.content.${p.state}`), why: p.why, label: t("update.action.retry") };
  }
}

/** Headstart's own updates: the switch that has it update itself, where the update stands, and its button. */
export function UpdateRow() {
  const settings = useSettings().state;
  const [view, setView] = useState<UpdateView | null>(null);
  const [busy, setBusy] = useState(false);
  const [clicks, setClicks] = useState(0);
  const [problem, setProblem] = useState<Failure | null>(null);
  // Why the last read of where the update stands failed, gone once a read works again.
  const [readProblem, setReadProblem] = useState<Told | null>(null);
  // A read is numbered when it is asked and a click's answer when it arrives, since the click's
  // stands for where the update is once it is done. An answer numbered below one already shown is
  // dropped: a read asked before a click must not put back what the click's answer replaced.
  const asked = useRef(0);
  const shownAnswer = useRef(0);
  const take = (n: number, v: UpdateView) => {
    if (n < shownAnswer.current) return;
    shownAnswer.current = n;
    setView(v);
  };
  useEffect(() => {
    let shown = true;
    const read = () => {
      const n = ++asked.current;
      return ipc.updateState().then(
        (v) => {
          if (!shown) return;
          take(n, v);
          setReadProblem(null);
        },
        (e) => shown && setReadProblem(problemOf(e)),
      );
    };
    void read();
    const timer = setInterval(() => void read(), 2000);
    return () => {
      shown = false;
      clearInterval(timer);
    };
  }, []);
  const unread = readProblem && (
    <Problem>
      <Failed lead="update.read_failed" why={readProblem} />
    </Problem>
  );
  if (settings?.state !== "ready" || !view) return unread;
  const automatic = settings.view.update_automatically;
  const testing = settings.view.test_updates;
  const test = async (on: boolean) => {
    setProblem(null);
    try {
      await changeSetting(on ? { kind: "set", setting: { key: "test_updates", value: true } } : { kind: "reset", key: { key: "test_updates" } });
    } catch (e) {
      setProblem({ lead: "control.not_saved.setting", why: problemOf(e) });
      return;
    }
    await act("check");
  };
  const change = async (on: boolean) => {
    setProblem(null);
    try {
      await changeSetting(on ? { kind: "reset", key: { key: "update_automatically" } } : { kind: "set", setting: { key: "update_automatically", value: false } });
    } catch (e) {
      setProblem({ lead: "control.not_saved.setting", why: problemOf(e) });
    }
  };
  const words = updateWords(view, automatic);
  const blocked = view.phase.state === "waiting";
  const content = contentWords(view.content);
  const act = async (action: Action) => {
    setProblem(null);
    setBusy(true);
    try {
      const v = await { install: ipc.installUpdate, download: ipc.downloadUpdate, content: ipc.downloadContent, check: ipc.checkForUpdate }[action]();
      take(++asked.current, v);
    } catch (e) {
      setProblem({ lead: action === "install" ? "update.start_failed.install" : "update.start_failed.download", why: problemOf(e) });
    } finally {
      setBusy(false);
    }
  };
  return (
    <div className="space-y-2 rounded-xl border border-line/80 bg-panel/60 px-4 py-3">
      <div className="flex items-start justify-between gap-3">
        <div className="min-w-0">
          <div id="update-label" className="text-sm font-medium text-ink">
            {t("update.label")}
          </div>
          <p id="update-help" className="text-xs text-muted">
            {t("update.help")}
          </p>
          <p
            id="update-status"
            className={blocked ? "selectable mt-2 rounded-lg border border-fault/40 bg-fault/10 px-3 py-2 text-sm text-ink" : "selectable text-xs text-muted"}
            role="status"
            onClick={() => setClicks((n) => n + 1)}
          >
            {blocked && <TriangleAlert className="mr-2 inline h-4 w-4 text-fault" aria-hidden />}
            {words.text}
            {words.why && (
              <span className="mt-0.5 block">
                <Said msg={words.why} />
              </span>
            )}
          </p>
        </div>
        <div className="flex flex-none items-center gap-3">
          {words.action && (
            <button type="button" disabled={busy || blocked} aria-describedby="update-status" onClick={() => void act(words.action!)} className={smallButton}>
              {words.label}
            </button>
          )}
          <Switch on={automatic} labelledBy="update-label" describedBy="update-help" onChange={(v) => void change(v)} />
        </div>
      </div>
      {content && (
        <div className="flex items-start justify-between gap-3">
          <p className="selectable min-w-0 text-xs text-muted" role="status" data-content>
            {content.text}
            {content.why && (
              <span className="mt-0.5 block">
                <Said msg={content.why} />
              </span>
            )}
          </p>
          {content.label && (
            <button type="button" disabled={busy} onClick={() => void act("content")} className={smallButton}>
              {content.label}
            </button>
          )}
        </div>
      )}
      {(testing || clicks >= CLICKS_TO_TEST) && <TestUpdates on={testing} busy={busy} onChange={(on) => void test(on)} onCheck={() => void act("check")} />}
      {view.problem && (
        <Problem>
          <Failed lead="update.problem" why={view.problem} />
        </Problem>
      )}
      {unread}
      {problem && (
        <Problem>
          <Failed {...problem} />
        </Problem>
      )}
    </div>
  );
}
