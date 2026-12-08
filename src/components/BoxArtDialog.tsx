// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { useRef, useState } from "react";
import { createPortal } from "react-dom";
import { LoaderCircle } from "lucide-react";
import { problemOf, Said, t, type Msg, type Told } from "@/lib/i18n";
import type { ArtId, BoxArtDownloaded, BoxArtProgress } from "@/lib/ipc";
import { downloadArt, useArtProgress } from "@/lib/useBoxArt";
import { changeSetting } from "@/lib/settings";
import { primaryButton, secondaryButton } from "./buttons";
import { useDialogFocus } from "./useDialogFocus";

type Phase =
  /** `problem` is why the answer could not be saved; Not now then closes without saving. */
  | { kind: "ask"; problem: Told | null }
  | { kind: "saving" }
  | { kind: "downloading" }
  | { kind: "done"; result: BoxArtDownloaded };

/** How far a box art download has got: games done out of all of them, and a bar. */
export function ArtProgress({ progress }: { progress: BoxArtProgress }) {
  const { done, total, failed } = progress;
  return (
    <div className="space-y-1.5" data-boxart-progress>
      <p className="flex items-center gap-2">
        <LoaderCircle className="h-4 w-4 shrink-0 animate-spin" aria-hidden />
        <span>{failed > 0 ? t("boxart.progress.failed", { done, count: total, failed }) : t("boxart.progress", { done, count: total })}</span>
      </p>
      <div
        role="progressbar"
        aria-label={t("boxart.bar")}
        aria-valuemin={0}
        aria-valuemax={total}
        aria-valuenow={done}
        className="h-1.5 overflow-hidden rounded-full bg-line"
      >
        <div className="h-full bg-action transition-[width]" style={{ width: `${(100 * done) / total}%` }} />
      </div>
    </div>
  );
}

function doneText(got: number, failed: number): string {
  const first = got > 0 ? t("boxart.done.got", { count: got }) : t("boxart.done.none");
  return failed > 0 ? t("text.sentences", { first, second: t("boxart.done.failed", { count: failed }) }) : first;
}

/**
 * Offers to download box art from Steam, the Microsoft Store or GOG's games database for supported games with none on
 * this PC, or only the portrait Steam generated from a landscape banner. Either answer
 * records `missing` as offered, so the page asks again only when a new game has no art.
 * `onDownloaded` gets what downloaded, for the page to show the art and list what did not.
 */
export function BoxArtDialog({
  missing,
  onDownloaded,
  onClose,
}: {
  /** The games with no art on this PC, in order. */
  missing: ArtId[];
  onDownloaded: (result: BoxArtDownloaded) => void;
  onClose: () => void;
}) {
  const [phase, setPhase] = useState<Phase>({ kind: "ask", problem: null });
  const [dontAsk, setDontAsk] = useState(false);
  const progress = useArtProgress();
  const dialog = useRef<HTMLDivElement>(null);
  const first = useRef<HTMLButtonElement>(null);
  const busy = phase.kind === "saving" || phase.kind === "downloading";
  const notNow = () => (phase.kind === "ask" && phase.problem ? onClose() : void answer(false));
  useDialogFocus(dialog, first, phase.kind, busy ? null : phase.kind === "done" ? onClose : notNow);

  /** Records the answer; false when it could not be written, with the reason shown. */
  const record = async (): Promise<boolean> => {
    try {
      await changeSetting({ kind: "set", setting: { key: "box_art_offered", value: missing } });
      if (dontAsk) await changeSetting({ kind: "set", setting: { key: "box_art_ask", value: false } });
      return true;
    } catch (e) {
      setPhase({ kind: "ask", problem: problemOf(e) });
      return false;
    }
  };

  const answer = async (download: boolean) => {
    setPhase({ kind: "saving" });
    if (!(await record())) return;
    if (!download) return onClose();
    setPhase({ kind: "downloading" });
    try {
      const result = await downloadArt(missing);
      onDownloaded(result);
      setPhase({ kind: "done", result });
    } catch (e) {
      const why = problemOf(e);
      const problem: Msg = typeof why === "string" ? { key: "boxart.notDownloaded", detail: why } : why;
      const result = { got: [], failed: [problem] };
      onDownloaded(result);
      setPhase({ kind: "done", result });
    }
  };

  return createPortal(
    <div className="fixed inset-0 z-50 flex items-center justify-center bg-black/60 p-6">
      <div
        ref={dialog}
        tabIndex={-1}
        role="dialog"
        aria-modal="true"
        aria-labelledby="boxart-title"
        aria-describedby="boxart-what"
        className="scroll-quiet max-h-full w-full max-w-lg space-y-4 overflow-y-auto rounded-2xl border border-line bg-panel p-5 shadow-2xl outline-none"
      >
        <h2 id="boxart-title" className="font-display text-lg font-semibold text-ink">
          {t(phase.kind !== "done" ? "boxart.ask.title" : phase.result.got.length > 0 ? "boxart.done.title" : "boxart.done.title.none")}
        </h2>
        <div className="space-y-3 text-sm text-ink">
          {phase.kind === "done" ? (
            <p id="boxart-what">
              {doneText(phase.result.got.length, phase.result.failed.length)}
            </p>
          ) : (
            <>
              <p id="boxart-what">{t("boxart.ask", { count: missing.length })}</p>
              <label className="flex cursor-pointer items-center gap-2 text-sm text-ink">
                <input
                  type="checkbox"
                  checked={dontAsk}
                  disabled={busy}
                  onChange={(e) => setDontAsk(e.target.checked)}
                  className="h-4 w-4 accent-action"
                />
                {t("boxart.dontAsk")}
              </label>
            </>
          )}
          {phase.kind === "done" && phase.result.failed.length > 0 && (
            <ul role="alert" className="selectable max-h-40 list-disc space-y-0.5 overflow-y-auto [overflow-wrap:anywhere] pl-5 text-xs text-muted">
              {phase.result.failed.map((f) => (
                <li key={JSON.stringify(f)}>
                  <Said msg={f} />
                </li>
              ))}
            </ul>
          )}
          {phase.kind === "downloading" && progress && (
            <div role="status" className="text-muted">
              <ArtProgress progress={progress} />
            </div>
          )}
          {phase.kind === "ask" && phase.problem && (
            <div role="alert" className="selectable text-fault">
              <p>{t("boxart.notSaved")}</p>
              <p>
                <Said msg={phase.problem} />
              </p>
            </div>
          )}
        </div>
        <div className="flex flex-wrap justify-end gap-2">
          {phase.kind === "done" ? (
            <button ref={first} type="button" className={primaryButton} onClick={onClose}>
              {t("boxart.done")}
            </button>
          ) : (
            <>
              <button type="button" className={secondaryButton} disabled={busy} onClick={notNow}>
                {t("boxart.notNow")}
              </button>
              <button ref={first} type="button" className={primaryButton} disabled={busy} onClick={() => void answer(true)}>
                {t("boxart.download")}
              </button>
            </>
          )}
        </div>
      </div>
    </div>,
    document.body,
  );
}
