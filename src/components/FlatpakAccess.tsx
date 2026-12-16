// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { useState } from "react";
import { problemOf, Said, t, type Told } from "@/lib/i18n";
import { ipc } from "@/lib/ipc";
import { primaryButton } from "./buttons";
import { Failed } from "./Failed";

type Closed = Exclude<Told, string>;

/** `why` when a Flatpak app hides HeadStart's folders from its games, which FlatpakAccess puts right. */
export const closedFlatpak = (why: Told | null | undefined): Closed | null =>
  typeof why === "object" && why?.key === "enable.flatpak_closed" ? why : null;

export function FlatpakAccess({ pid, closed }: { pid: number; closed: Closed }) {
  const [busy, setBusy] = useState(false);
  const [allowed, setAllowed] = useState(false);
  const [error, setError] = useState<Told | null>(null);
  const app = String(closed.args?.app);

  const allow = async () => {
    setBusy(true);
    setError(null);
    try {
      await ipc.allowFlatpak(pid);
      setAllowed(true);
    } catch (e) {
      setError(problemOf(e));
    } finally {
      setBusy(false);
    }
  };

  return (
    <div role="status" className="space-y-2 rounded-xl border border-caution/40 bg-caution/10 px-4 py-3 text-sm text-ink">
      {allowed ? (
        <p>{t("game.flatpak.restart", { app })}</p>
      ) : (
        <>
          <p className="selectable">
            <Said msg={closed} />
          </p>
          <p className="text-muted">{t("game.flatpak.scope", { app })}</p>
          <button type="button" disabled={busy} onClick={() => void allow()} className={primaryButton}>
            {t("game.flatpak.allow")}
          </button>
        </>
      )}
      {error && (
        <p role="alert" className="selectable text-fault">
          <Failed lead="game.flatpak.failed" why={error} />
        </p>
      )}
    </div>
  );
}
