// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { useEffect, useState } from "react";
import { LoaderCircle, Mouse, Square } from "lucide-react";
import { numTyped, parseNumber, problemOf, Said, t, type Key, type Msg } from "@/lib/i18n";
import { ipc, type GameRow, type MouseLookKey, type MouseLookSettings, type MouseLookView } from "@/lib/ipc";
import { unlessSame } from "@/lib/same";
import { changeSetting, useSettings } from "@/lib/settings";
import { Failed, type Failure } from "./Failed";
import { ResetButton, Switch } from "./OptionControls";

const TOGGLES = [
  ["invert_yaw", "mouselook.invert_yaw"],
  ["invert_pitch", "mouselook.invert_pitch"],
  ["pause_on_cursor", "mouselook.pause_on_cursor"],
] as const;

/** How often the page asks whether mouse look still runs, while the window is on screen. */
const STATE_EVERY_MS = 500;

/**
 * Mouse look for a game no backend can load into: the head turns the view by moving
 * the mouse, so it turns the aim as well.
 */
export function MouseLook({ game, shown }: { game: GameRow; shown: boolean }) {
  const [values, setValues] = useState<MouseLookSettings | null>(null);
  const [counts, setCounts] = useState<string | null>(null);
  const [view, setView] = useState<MouseLookView | null>(null);
  const [busy, setBusy] = useState(false);
  const [error, setError] = useState<Failure | Msg | null>(null);

  // Asked for again whenever Headstart's settings change, such as after Load it.
  const settings = useSettings().state;
  useEffect(() => {
    let live = true;
    setError(null);
    ipc.mouseLookTuning(game.pid).then(
      (v) => live && setValues(v),
      (e) => live && setError({ lead: "mouselook.error.read", why: problemOf(e) }),
    );
    return () => {
      live = false;
    };
  }, [game.pid, settings]);

  useEffect(() => {
    if (!shown) return;
    let live = true;
    const poll = () =>
      ipc.mouseLookState().then(
        (v) => live && setView(unlessSame(v)),
        (e) => live && setError({ lead: "mouselook.error.state", why: problemOf(e) }),
      );
    void poll();
    const id = setInterval(poll, STATE_EVERY_MS);
    return () => {
      live = false;
      clearInterval(id);
    };
  }, [shown]);

  const here = view !== null && view.pid === game.pid;
  const running = here && view.ended === null;

  const act = async (failed: Key, f: () => Promise<unknown>) => {
    setBusy(true);
    setError(null);
    try {
      await f();
      setView(await ipc.mouseLookState());
    } catch (e) {
      setError({ lead: failed, why: problemOf(e) });
    } finally {
      setBusy(false);
    }
  };

  const problem = error && <p className="selectable text-sm text-fault">{"lead" in error ? <Failed {...error} /> : <Said msg={error} />}</p>;
  if (!values) return problem;
  const { tuning, exe } = values;

  const edit = async (f: () => Promise<unknown>) => {
    setError(null);
    try {
      await f();
    } catch (e) {
      setError({ lead: "mouselook.error.save", why: problemOf(e) });
    }
  };
  const setBool = (key: "invert_yaw" | "invert_pitch" | "pause_on_cursor", value: boolean) =>
    void edit(() => changeSetting({ kind: "set", setting: { key: "mouse_look", value: { exe, field: { key, value } } } }));
  const reset = (field: MouseLookKey) => void edit(() => changeSetting({ kind: "reset", key: { key: "mouse_look", exe, field } }));
  const commitCounts = () => {
    if (counts === null) return;
    const value = parseNumber(counts);
    setCounts(null);
    if (value === null || value <= 0) {
      setError({ key: "mouselook.counts.bad", args: { typed: counts } });
      return;
    }
    // A value the player picked is kept even when it is the default's.
    if (values.set.counts_per_degree && counts === numTyped(tuning.counts_per_degree)) return;
    void edit(() =>
      changeSetting({ kind: "set", setting: { key: "mouse_look", value: { exe, field: { key: "counts_per_degree", value } } } }),
    );
  };

  return (
    <section aria-labelledby="mouse-look-title" className="space-y-3 rounded-xl border border-line px-4 py-4 text-sm">
      <div className="flex items-start justify-between gap-4">
        <div className="space-y-1">
          <h2 id="mouse-look-title" className="font-semibold text-ink">
            {t("mouselook.title")}
          </h2>
          <p className="text-muted">{t("mouselook.help")}</p>
        </div>
        {running ? (
          <button
            type="button"
            disabled={busy}
            onClick={() => void act("mouselook.error.stop", ipc.stopMouseLook)}
            className="flex flex-none items-center gap-2 rounded-xl border border-line px-4 py-2.5 font-semibold text-ink hover:bg-white/[0.05] disabled:opacity-70"
          >
            {busy ? <LoaderCircle className="h-4 w-4 flex-none animate-spin" aria-hidden /> : <Square className="h-4 w-4" aria-hidden />}
            {t("mouselook.stop")}
          </button>
        ) : (
          <button
            type="button"
            disabled={busy}
            onClick={() => void act("mouselook.error.start", () => ipc.startMouseLook(game.pid))}
            className="flex flex-none items-center gap-2 rounded-xl bg-action px-4 py-2.5 font-semibold text-white hover:bg-[#4E98F0] disabled:opacity-70"
          >
            {busy ? <LoaderCircle className="h-4 w-4 flex-none animate-spin" aria-hidden /> : <Mouse className="h-4 w-4" aria-hidden />}
            {t("mouselook.start")}
          </button>
        )}
      </div>

      <div className="grid gap-3 sm:grid-cols-2">
        <label className="flex flex-col gap-1">
          <span className="text-ink">{t("mouselook.counts.label")}</span>
          <span className="flex items-center gap-2">
            <input
              type="text"
              inputMode="decimal"
              value={counts ?? numTyped(tuning.counts_per_degree)}
              disabled={running}
              onChange={(e) => setCounts(e.target.value)}
              onBlur={commitCounts}
              onKeyDown={(e) => {
                if (e.key === "Enter") commitCounts();
                if (e.key === "Escape") setCounts(null);
                const step = e.key === "ArrowUp" ? 1 : e.key === "ArrowDown" ? -1 : 0;
                const from = parseNumber(counts ?? numTyped(tuning.counts_per_degree));
                if (step === 0 || from === null) return;
                e.preventDefault();
                if (from + step > 0) setCounts(numTyped(Number((from + step).toFixed(6))));
              }}
              className="w-32 rounded-lg border border-line bg-transparent px-2 py-1.5 text-ink disabled:opacity-60"
            />
            {values.set.counts_per_degree && (
              <ResetButton label={t("mouselook.counts.label")} disabled={running} onReset={() => reset("counts_per_degree")} />
            )}
          </span>
          <span className="text-xs text-muted">{t("mouselook.counts.help")}</span>
        </label>
        <div className="flex flex-col gap-2">
          {TOGGLES.map(([key, label]) => (
            <div key={key} className="flex items-center gap-2">
              <label className="flex items-center gap-2 text-ink">
                <Switch on={tuning[key]} disabled={running} onChange={(on) => setBool(key, on)} />
                {t(label)}
              </label>
              {values.set[key] && <ResetButton label={t(label)} disabled={running} onReset={() => reset(key)} />}
            </div>
          ))}
        </div>
      </div>

      {running && <p className="text-muted">{view.held ? <Failed lead="mouselook.paused" why={view.held} /> : t("mouselook.turning")}</p>}
      {here && view.ended !== null && (
        <p className="text-muted">
          <Failed lead="mouselook.ended" why={view.ended} />
        </p>
      )}
      {problem}
    </section>
  );
}
