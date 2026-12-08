// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { useRef, useState } from "react";
import { LoaderCircle } from "lucide-react";
import { problemOf, Said, T, t, toldText, type Told } from "@/lib/i18n";
import { ipc, type OldModFailure, type OldModOffer, type OldModUninstalled } from "@/lib/ipc";
import { loadSettings } from "@/lib/settings";
import { Failed, type Failure } from "./Failed";
import { primaryButton, secondaryButton } from "./buttons";
import { useDialogFocus } from "./useDialogFocus";

type Phase =
  | { kind: "ask"; problem: Failure | null }
  | { kind: "keeping" }
  | { kind: "working"; ending: boolean }
  | { kind: "stuck"; reason: OldModFailure["reason"]; problem: Told }
  | { kind: "failed"; problem: Told | Failure }
  | { kind: "done"; result: OldModUninstalled; problem: Failure | null };

function isFailure(e: unknown): e is OldModFailure {
  return typeof e === "object" && e !== null && "step" in e && "still_running" in e && "message" in e;
}

/**
 * Asks what to do about an old standalone head tracking mod found in a running game: take it
 * out (Headstart closes the game, removes the mod, keeps its files and starts the game again) or
 * keep it, in which case Headstart leaves that game alone.
 */
export function OldModDialog({ offer, onClose }: { offer: OldModOffer; onClose: (settled: boolean) => void }) {
  const [phase, setPhase] = useState<Phase>({ kind: "ask", problem: null });
  const dialog = useRef<HTMLDivElement>(null);
  const first = useRef<HTMLButtonElement>(null);
  const busy = phase.kind === "working" || phase.kind === "keeping";
  const settled = phase.kind === "done";

  useDialogFocus(dialog, first, phase.kind, busy ? null : () => onClose(settled), true);

  const uninstall = async (endIt: boolean) => {
    setPhase({ kind: "working", ending: endIt });
    try {
      const result = await ipc.oldmodUninstall(offer.game_key, offer.pid, endIt);
      setPhase({ kind: "done", result, problem: null });
      await loadSettings();
    } catch (e) {
      if (isFailure(e)) setPhase(e.still_running ? { kind: "stuck", reason: e.reason, problem: e.message } : { kind: "failed", problem: e.message });
      else setPhase({ kind: "failed", problem: { lead: "oldmod.error.take_out", why: problemOf(e) } });
    }
  };

  const keep = async () => {
    setPhase({ kind: "keeping" });
    try {
      await ipc.oldmodKeep(offer.game_key);
    } catch (e) {
      setPhase({ kind: "ask", problem: { lead: "oldmod.error.keep", why: problemOf(e) } });
      return;
    }
    onClose(true);
    await loadSettings();
  };

  const showFiles = (result: OldModUninstalled) =>
    void ipc.openPath(result.kept).catch((e) => setPhase({ kind: "done", result, problem: { lead: "oldmod.error.show", why: problemOf(e) } }));

  const problem = "problem" in phase ? phase.problem : null;
  const names = { mod: offer.mod_name, game: offer.game_name };

  return (
    <div className="fixed inset-0 z-[60] flex items-center justify-center bg-black/60 p-6">
      <div
        ref={dialog}
        tabIndex={-1}
        role="dialog"
        aria-modal="true"
        aria-labelledby="oldmod-title"
        aria-describedby="oldmod-what"
        className="scroll-quiet max-h-full w-full max-w-xl space-y-4 overflow-y-auto rounded-2xl border border-line bg-panel p-5 shadow-2xl outline-none"
      >
        <h2 id="oldmod-title" className="font-display text-lg font-semibold text-ink">
          {t(phase.kind === "done" ? "oldmod.title_out" : "oldmod.title", { game: offer.game_name })}
        </h2>

        <div className="space-y-3 text-sm text-ink">
          {phase.kind === "done" ? (
            <div id="oldmod-what" className="space-y-2">
              <p>
                {phase.result.files > 0 ? (
                  <T k="oldmod.out" args={{ ...names, count: phase.result.files, path: <span className="selectable">{phase.result.kept}</span> }} />
                ) : (
                  t("oldmod.nothing", names)
                )}
              </p>
              <p>
                <Said msg={phase.result.started} />
              </p>
            </div>
          ) : (
            <>
              <p id="oldmod-what">{t("oldmod.installed", names)}</p>
              <p className="text-muted">
                <Said msg={offer.both_loaded_note} />
              </p>
              {offer.cannot_remove && (
                <p className="text-caution">
                  <Said msg={offer.cannot_remove} />
                </p>
              )}
              {offer.files.length > 0 && (
                <details className="text-xs text-muted">
                  <summary className="cursor-pointer hover:text-ink">
                    {t("oldmod.files", { count: offer.files.length, place: toldText(offer.place) })}
                  </summary>
                  <ul className="selectable mt-1 space-y-0.5 font-mono">
                    {offer.files.map((f) => (
                      <li key={f}>{f}</li>
                    ))}
                  </ul>
                </details>
              )}
            </>
          )}

          {phase.kind === "working" && (
            <p role="status" className="flex items-center gap-2 text-muted">
              <LoaderCircle className="h-4 w-4 flex-none animate-spin" aria-hidden />
              {t(phase.ending ? "oldmod.ending" : "oldmod.asking", names)}
            </p>
          )}
          {problem && (
            <p role="alert" className="selectable text-fault">
              {typeof problem === "object" && "lead" in problem ? <Failed {...problem} /> : <Said msg={problem} />}
            </p>
          )}
        </div>

        <div className="flex flex-wrap justify-end gap-2">
          {phase.kind === "done" ? (
            <>
              {phase.result.files > 0 && (
                <button type="button" className={secondaryButton} onClick={() => showFiles(phase.result)}>
                  {t("oldmod.show_kept")}
                </button>
              )}
              <button ref={first} type="button" className={primaryButton} onClick={() => onClose(true)}>
                {t("oldmod.done")}
              </button>
            </>
          ) : phase.kind === "failed" ? (
            <button ref={first} type="button" className={primaryButton} onClick={() => onClose(false)}>
              {t("oldmod.close")}
            </button>
          ) : phase.kind === "stuck" ? (
            <>
              <button type="button" className={secondaryButton} onClick={() => onClose(false)}>
                {t("oldmod.later")}
              </button>
              {/* Asking again cannot help a game with no window to ask. */}
              {phase.reason !== "no_window" && (
                <button type="button" className={secondaryButton} onClick={() => void uninstall(false)}>
                  {t("oldmod.retry")}
                </button>
              )}
              <button ref={first} type="button" className={`${primaryButton} bg-fault hover:bg-fault/85`} onClick={() => void uninstall(true)}>
                {t("oldmod.end")}
              </button>
            </>
          ) : (
            <>
              <button type="button" className={secondaryButton} disabled={busy} onClick={() => onClose(false)}>
                {t("oldmod.later")}
              </button>
              <button ref={offer.cannot_remove ? first : undefined} type="button" className={secondaryButton} disabled={busy} onClick={() => void keep()}>
                {t("oldmod.keep")}
              </button>
              {!offer.cannot_remove && (
                <button ref={first} type="button" className={primaryButton} disabled={busy} onClick={() => void uninstall(false)}>
                  {t("oldmod.take_out")}
                </button>
              )}
            </>
          )}
        </div>
        {(phase.kind === "ask" || phase.kind === "keeping") && (
          <p className="text-xs text-muted">
            {t(offer.cannot_remove ? "oldmod.help_keep" : "oldmod.help")}
          </p>
        )}
      </div>
    </div>
  );
}
