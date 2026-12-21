// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { useEffect, useRef, useState } from "react";
import { LoaderCircle, X } from "lucide-react";
import { problemOf, Said, t, type Told } from "@/lib/i18n";
import { ipc, type GameOptions as Options } from "@/lib/ipc";
import type { CatalogRow } from "@/lib/catalog";
import { GameOptions } from "./GameOptions";
import { Problem } from "./OptionControls";
import { PluginSetup } from "./PluginSetup";
import { useDialogFocus } from "./useDialogFocus";

/** A game's own settings from its tile, whether or not it runs: what it starts with next time,
 * and what it changes to at once while it runs. */
export function GameSettingsDialog({ row, onClose }: { row: CatalogRow; onClose: () => void }) {
  const [options, setOptions] = useState<Options | null>(null);
  const [error, setError] = useState<Told | null>(null);
  const dialog = useRef<HTMLDivElement>(null);
  const close = useRef<HTMLButtonElement>(null);
  useDialogFocus(dialog, close, options === null, onClose);

  useEffect(() => {
    let live = true;
    ipc.catalogGameOptions(row.key).then(
      (o) => live && setOptions(o),
      (e) => live && setError(problemOf(e)),
    );
    return () => {
      live = false;
    };
  }, [row.key]);

  return (
    <div className="fixed inset-0 z-50 flex items-center justify-center bg-black/60 p-6" onMouseDown={(e) => e.target === e.currentTarget && onClose()}>
      <div
        ref={dialog}
        tabIndex={-1}
        role="dialog"
        aria-modal="true"
        aria-labelledby="game-settings-title"
        className="flex max-h-full w-full max-w-2xl flex-col rounded-2xl border border-line bg-panel shadow-2xl outline-none"
      >
        <div className="flex items-start justify-between gap-4 border-b border-line/70 px-5 py-4">
          <div className="min-w-0">
            <h2 id="game-settings-title" className="truncate font-display text-lg font-semibold text-ink">
              {row.name}
            </h2>
            <p className="mt-0.5 text-xs text-muted">{t("games.settings.what")}</p>
          </div>
          <button ref={close} type="button" onClick={onClose} aria-label={t("games.close")} className="flex-none rounded p-1 text-muted hover:bg-raised hover:text-ink">
            <X className="h-4 w-4" aria-hidden />
          </button>
        </div>
        <div className="min-h-0 overflow-y-auto px-5 py-4">
          <PluginSetup gameKey={row.key} />
          {error ? (
            <Problem>
              <p>{t("games.settings.error")}</p>
              <p>
                <Said msg={error} />
              </p>
            </Problem>
          ) : options ? (
            <GameOptions game={{ key: row.key }} options={options} onOptions={setOptions} everything />
          ) : (
            <p className="flex items-center gap-2 text-sm text-muted">
              <LoaderCircle className="h-4 w-4 flex-none animate-spin" aria-hidden />
              {t("games.settings.loading")}
            </p>
          )}
        </div>
      </div>
    </div>
  );
}
