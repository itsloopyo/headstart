// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { useState } from "react";
import { FolderOpen, LoaderCircle, RotateCcw } from "lucide-react";
import { problemOf, Said, t, type Told } from "@/lib/i18n";
import { ipc, type SettingsProblem } from "@/lib/ipc";
import { reloadSettings, startWithDefaults } from "@/lib/settings";
import { Failed, type Failure } from "./Failed";

const button =
  "flex items-center gap-2 rounded-xl border border-line px-4 py-2.5 text-sm font-semibold text-ink hover:bg-white/[0.05] disabled:opacity-70";

/** The one screen Headstart opens to when settings.toml does not read. Nothing else runs
 * until the file reads again or is moved aside. */
export function SettingsError({ problem }: { problem: SettingsProblem }) {
  const [busy, setBusy] = useState<"retry" | "defaults" | null>(null);
  const [error, setError] = useState<Failure | null>(null);

  const act = async (which: "retry" | "defaults", f: () => Promise<void>) => {
    setBusy(which);
    setError(null);
    try {
      await f();
    } catch (e) {
      setError({ lead: `settingserror.error.${which}`, why: problemOf(e) });
    } finally {
      setBusy(null);
    }
  };

  return (
    <section aria-labelledby="settings-error-title" className="mx-auto max-w-2xl space-y-4 px-8 py-10">
      <h1 id="settings-error-title" className="text-xl font-semibold text-ink">
        {t("settingserror.title")}
      </h1>
      <p className="selectable break-all text-sm text-muted">{problem.path}</p>
      {problem.kind === "newer" ? (
        <p role="alert" className="text-sm text-ink">
          {t("settingserror.newer")}
        </p>
      ) : (
        <>
          <pre role="alert" className="selectable whitespace-pre-wrap rounded-xl border border-fault/40 bg-fault/10 px-4 py-3 text-sm text-ink">
            <Said msg={problem.message} />
          </pre>
          <p className="text-sm text-muted">{t("settingserror.fix")}</p>
        </>
      )}
      <div className="flex flex-wrap gap-2">
        <button type="button" className={button} onClick={() => void ipc.openPath(problem.path).catch((e) => setError({ lead: "settingserror.error.show", why: problemOf(e) }))}>
          <FolderOpen className="h-4 w-4" aria-hidden />
          {t("settingserror.show")}
        </button>
        <button type="button" className={button} disabled={busy !== null} onClick={() => void act("retry", reloadSettings)}>
          {busy === "retry" ? <LoaderCircle className="h-4 w-4 flex-none animate-spin" aria-hidden /> : <RotateCcw className="h-4 w-4" aria-hidden />}
          {t("settingserror.retry")}
        </button>
        {problem.kind === "unreadable" && (
          <button type="button" className={button} disabled={busy !== null} onClick={() => void act("defaults", startWithDefaults)}>
            {busy === "defaults" && <LoaderCircle className="h-4 w-4 flex-none animate-spin" aria-hidden />}
            {t("settingserror.defaults")}
          </button>
        )}
      </div>
      {error && (
        <p className="text-sm text-fault">
          <Failed {...error} />
        </p>
      )}
    </section>
  );
}

/** Shown after a change was refused because settings.toml was edited by hand. */
export function SettingsChangedOutside({ message, path }: { message: Told; path: string }) {
  const [error, setError] = useState<Failure | null>(null);
  return (
    <div role="alert" className="flex flex-wrap items-center gap-3 border-b border-caution/40 bg-caution/10 px-8 py-2.5 text-sm">
      <span className="text-ink">
        <Said msg={message} />
      </span>
      <span className="flex items-center gap-1">
        <button
          type="button"
          className="rounded-lg px-2 py-1 font-semibold text-ink underline-offset-2 hover:underline"
          onClick={() => void reloadSettings().catch((e) => setError({ lead: "settingserror.error.retry", why: problemOf(e) }))}
        >
          {t("settingserror.load")}
        </button>
        <button
          type="button"
          className="rounded-lg px-2 py-1 text-muted hover:text-ink"
          onClick={() => void ipc.openPath(path).catch((e) => setError({ lead: "settingserror.error.show", why: problemOf(e) }))}
        >
          {t("settingserror.show")}
        </button>
      </span>
      {error && (
        <span className="text-fault">
          <Failed {...error} />
        </span>
      )}
    </div>
  );
}
