// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { useEffect, useState } from "react";
import { LoaderCircle } from "lucide-react";
import { problemOf, Safety, Said, t, type Told } from "@/lib/i18n";
import { ipc, type PluginState } from "@/lib/ipc";
import { Warning } from "./AnticheatWarning";
import { smallButton } from "./buttons";
import { Problem } from "./OptionControls";

/** Setting a game that loads HeadStart's plugin itself up for Play, once the player has accepted the
 * warning about TruckersMP, or removing it again. Nothing for the other games, or one no store has
 * installed. */
export function PluginSetup({ gameKey }: { gameKey: string }) {
  const [state, setState] = useState<PluginState | null>(null);
  const [error, setError] = useState<Told | null>(null);
  const [busy, setBusy] = useState(false);
  const [asking, setAsking] = useState(false);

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
      // What failed can have changed some of it.
      await ipc.pluginState(gameKey).then(setState, () => {});
    } finally {
      setBusy(false);
    }
  };

  if (!state && !error) return null;
  const removable = !!state && (state.set_up || state.in_game);
  return (
    <section aria-labelledby="plugin-title" className="mb-5 space-y-2 rounded-xl border border-line bg-raised/40 px-4 py-3 text-sm">
      <div className="flex flex-wrap items-center justify-between gap-3">
        <h3 id="plugin-title" className="font-semibold text-ink">
          {t("plugin.title")}
        </h3>
        {state && (
          <button type="button" disabled={busy} onClick={() => (removable ? void change(ipc.pluginTakeOut) : setAsking(true))} className={`${smallButton} flex-none`}>
            {busy && <LoaderCircle className="h-3.5 w-3.5 flex-none animate-spin" aria-hidden />}
            {t(removable ? "plugin.take_out" : "plugin.set_up")}
          </button>
        )}
      </div>
      {state && (
        <>
          <p role="status" className="text-ink">
            {t(state.set_up ? "plugin.on" : "plugin.off")}
          </p>
          {state.in_game && (
            <p className="text-caution">
              <Safety k="plugin.in_game" />
            </p>
          )}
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
      {asking && (
        <Warning
          title={<Safety k="plugin.warning.title" />}
          body={
            <ul id="acwarn-what" className="list-disc space-y-2 pl-5 text-sm text-ink">
              <li>
                <Safety k="plugin.warning.never" />
              </li>
              <li>
                <Safety k="plugin.warning.stays" />
              </li>
              <li>
                <Safety k="plugin.warning.remove" />
              </li>
            </ul>
          }
          working={false}
          problem={null}
          onEscape={() => setAsking(false)}
          decline={{ label: "anticheat.warning.cancel", act: () => setAsking(false) }}
          accept={{
            label: "plugin.warning.accept",
            act: () => {
              setAsking(false);
              void change(ipc.pluginSetUp);
            },
          }}
        />
      )}
    </section>
  );
}
