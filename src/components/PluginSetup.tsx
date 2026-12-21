// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { useEffect, useState } from "react";
import { LoaderCircle } from "lucide-react";
import { problemOf, Safety, Said, t, type Told } from "@/lib/i18n";
import { ipc, type PluginState } from "@/lib/ipc";
import { smallButton } from "./buttons";
import { Problem } from "./OptionControls";

/** Setting up HeadStart's plugin in a game that loads it itself, or taking it out. Nothing for the
 * other games, or one no store has installed. */
export function PluginSetup({ gameKey }: { gameKey: string }) {
  const [state, setState] = useState<PluginState | null>(null);
  const [error, setError] = useState<Told | null>(null);
  const [busy, setBusy] = useState(false);

  useEffect(() => {
    let live = true;
    ipc.pluginState(gameKey).then(
      (s) => live && setState(s),
      (e) => live && setError(problemOf(e)),
    );
    return () => {
      live = false;
    };
  }, [gameKey]);

  const change = async (to: (key: string) => Promise<PluginState>) => {
    setBusy(true);
    setError(null);
    try {
      setState(await to(gameKey));
    } catch (e) {
      setError(problemOf(e));
    } finally {
      setBusy(false);
    }
  };

  if (!state && !error) return null;
  return (
    <section aria-labelledby="plugin-title" className="mb-5 space-y-2 rounded-xl border border-line bg-raised/40 px-4 py-3 text-sm">
      <div className="flex flex-wrap items-center justify-between gap-3">
        <h3 id="plugin-title" className="font-semibold text-ink">
          {t("plugin.title")}
        </h3>
        {state && (
          <button type="button" disabled={busy} onClick={() => void change(state.set_up ? ipc.pluginTakeOut : ipc.pluginSetUp)} className={`${smallButton} flex-none`}>
            {busy && <LoaderCircle className="h-3.5 w-3.5 flex-none animate-spin" aria-hidden />}
            {t(state.set_up ? "plugin.take_out" : "plugin.set_up")}
          </button>
        )}
      </div>
      {state && (
        <>
          <p role="status" className="text-ink">
            {t(state.set_up ? "plugin.on" : "plugin.off")}
          </p>
          {state.set_up && state.profiles === 0 && state.skipped.length === 0 && <p className="text-caution">{t("plugin.no_profile")}</p>}
          {state.skipped.map((file) => (
            <p key={file} className="selectable text-caution">
              {t("plugin.controls_unread", { file })}
            </p>
          ))}
          <p className="text-muted">{t("plugin.what")}</p>
          <p className="text-muted">{t("plugin.prompt")}</p>
          <p className="text-muted">
            <Safety k="plugin.truckersmp" />
          </p>
        </>
      )}
      {error && (
        <Problem>
          <Said msg={error} />
        </Problem>
      )}
    </section>
  );
}
