// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { useRef, useState, type ReactNode } from "react";
import { LoaderCircle, TriangleAlert } from "lucide-react";
import { problemOf, Safety, Said, t, type Key, type Msg } from "@/lib/i18n";
import { ipc } from "@/lib/ipc";
import { Failed, type Failure } from "./Failed";
import { closedFlatpak, type ClosedGame } from "./FlatpakAccess";
import { primaryButton, secondaryButton } from "./buttons";
import { useDialogFocus } from "./useDialogFocus";

/** A game whose profile names an anti-cheat Headstart loads alongside only once the player accepts this warning. */
export interface WarnFor {
  pid: number;
  name: string;
  anticheat: string;
}

/**
 * The warning shown every time the player turns head tracking on in a game with PunkBuster,
 * from its page or the tray's Attach menu. Turn on loads Headstart into the game; Cancel does
 * nothing. Nothing remembers the answer.
 */
export function AnticheatWarning({
  game,
  onClose,
  onFlatpak,
}: {
  game: WarnFor;
  onClose: () => void;
  /** Has the window ask to let this game's Flatpak app see HeadStart's folders. */
  onFlatpak: (game: ClosedGame) => void;
}) {
  const [working, setWorking] = useState(false);
  const [problem, setProblem] = useState<Failure | null>(null);

  const accept = async () => {
    setWorking(true);
    setProblem(null);
    try {
      await ipc.enableGame(game.pid, false, true);
      onClose();
    } catch (e) {
      const why = problemOf(e);
      const closed = closedFlatpak(why);
      if (closed) {
        onFlatpak({ pid: game.pid, closed });
        onClose();
        return;
      }
      setProblem({ lead: "anticheat.warning.failed", why });
      setWorking(false);
    }
  };

  return (
    <Warning
      title={<Safety k="anticheat.warning.title" args={{ game: game.name, anticheat: game.anticheat }} />}
      body={<WarningPoints id="acwarn-what" anticheat={game.anticheat} />}
      working={working}
      problem={problem}
      onEscape={onClose}
      decline={{ label: "anticheat.warning.cancel", act: onClose }}
      accept={{ label: "anticheat.warning.accept", act: () => void accept() }}
    />
  );
}

/**
 * The same warning before Play starts a game with PunkBuster, every time. Start with head
 * tracking starts it and turns Headstart on in it once it comes up; Start without head tracking
 * starts it with Headstart kept out; Escape starts nothing.
 */
export function PlayWarning({
  name,
  anticheat,
  onStart,
  onClose,
}: {
  name: string;
  anticheat: string;
  /** `tracking`: the player accepted the warning. */
  onStart: (tracking: boolean) => void;
  onClose: () => void;
}) {
  return (
    <Warning
      title={<Safety k="anticheat.warning.title" args={{ game: name, anticheat }} />}
      body={<WarningPoints id="acwarn-what" anticheat={anticheat} />}
      working={false}
      problem={null}
      onEscape={onClose}
      decline={{ label: "anticheat.warning.start_without", act: () => onStart(false) }}
      accept={{ label: "anticheat.warning.start_with", act: () => onStart(true) }}
    />
  );
}

/**
 * The warning before Play starts a game whose profile warns about online play, every time.
 * Start with head tracking starts it and turns Headstart on in it once it comes up, without
 * asking again in front of the game; Start without head tracking starts it with Headstart kept
 * out of that run; Escape starts nothing.
 */
export function PlayOnlineWarning({
  name,
  paragraphs,
  onStart,
  onClose,
}: {
  name: string;
  /** The warning, a paragraph each, naming the two buttons. */
  paragraphs: Msg[];
  /** `tracking`: the player accepted the warning. */
  onStart: (tracking: boolean) => void;
  onClose: () => void;
}) {
  return (
    <Warning
      title={<Safety k="alert.online.title" args={{ game: name }} />}
      body={
        <div id="acwarn-what" className="space-y-2 text-sm text-ink">
          {paragraphs.map((p, i) => (
            <p key={i}>
              <Said msg={p} />
            </p>
          ))}
        </div>
      }
      working={false}
      problem={null}
      onEscape={onClose}
      decline={{ label: "anticheat.warning.start_without", act: () => onStart(false) }}
      accept={{ label: "anticheat.warning.start_with", act: () => onStart(true) }}
    />
  );
}

export function Warning({
  title,
  body,
  working,
  problem,
  onEscape,
  decline,
  accept,
}: {
  title: ReactNode;
  /** What the player accepts, with the id the dialog is described by. */
  body: ReactNode;
  working: boolean;
  problem: Failure | null;
  onEscape: () => void;
  decline: { label: Key; act: () => void };
  accept: { label: Key; act: () => void };
}) {
  const dialog = useRef<HTMLDivElement>(null);
  const cancel = useRef<HTMLButtonElement>(null);
  useDialogFocus(dialog, cancel, working, working ? null : onEscape, true);

  return (
    <div className="fixed inset-0 z-[60] flex items-center justify-center bg-black/60 p-6">
      <div
        ref={dialog}
        tabIndex={-1}
        role="alertdialog"
        aria-modal="true"
        aria-labelledby="acwarn-title"
        aria-describedby="acwarn-what"
        className="scroll-quiet max-h-full w-full max-w-lg space-y-4 overflow-y-auto rounded-2xl border border-caution/50 bg-panel p-5 shadow-2xl outline-none"
      >
        <h2 id="acwarn-title" className="flex items-center gap-2 font-display text-lg font-semibold text-ink">
          <TriangleAlert className="h-5 w-5 flex-none text-caution" aria-hidden />
          <span>{title}</span>
        </h2>
        {body}
        {working && (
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
          <button ref={cancel} type="button" className={secondaryButton} disabled={working} onClick={decline.act}>
            <Safety k={decline.label} />
          </button>
          <button type="button" className={`${primaryButton} flex-col !gap-0`} disabled={working} onClick={accept.act}>
            <Safety k={accept.label} />
          </button>
        </div>
      </div>
    </div>
  );
}

/** What the player accepts before Headstart loads into a game with `anticheat`, a point each. */
export function WarningPoints({ id, anticheat }: { id: string; anticheat: string }) {
  return (
    <ul id={id} className="list-disc space-y-2 pl-5 text-sm text-ink">
      <li>
        <Safety k="anticheat.warning.detect" args={{ anticheat }} />
      </li>
      <li>
        <Safety k="anticheat.warning.stays" />
      </li>
      <li>
        <Safety k="anticheat.warning.offline" />
      </li>
    </ul>
  );
}
