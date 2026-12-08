// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { useEffect, useRef, useState } from "react";
import { ChevronDown } from "lucide-react";
import { languageCode, languageName, languages, problemOf, t, type Told } from "@/lib/i18n";
import { changeSetting, useSettings } from "@/lib/settings";
import { Failed } from "./Failed";
import { Problem } from "./OptionControls";

const SYSTEM = "system";

// Picking a language starts the page again; the picker takes the focus back once it is there.
let picked = false;

/** The language picker, first on the Settings page. The globe finds it for someone who cannot
 * read the language shown. */
export function LanguageRow() {
  const settings = useSettings().state;
  const [problem, setProblem] = useState<Told | null>(null);
  const select = useRef<HTMLSelectElement>(null);
  useEffect(() => {
    if (!picked) return;
    picked = false;
    select.current?.focus();
  }, []);
  if (settings?.state !== "ready") return null;
  const { language, language_set, system_language } = settings.view;
  const pick = async (code: string) => {
    setProblem(null);
    picked = true;
    try {
      const view = await changeSetting(code === SYSTEM ? { kind: "reset", key: { key: "language" } } : { kind: "set", setting: { key: "language", value: code } });
      // The same language as before starts nothing again, so the focus is still here.
      if (view.language === language) picked = false;
    } catch (e) {
      picked = false;
      setProblem(problemOf(e));
    }
  };
  return (
    <div className="space-y-2 rounded-xl border border-line/80 bg-panel/60 px-4 py-3">
      <div className="flex flex-wrap items-start justify-between gap-3">
        <div className="flex min-w-0 gap-3">
          <svg viewBox="0 0 24 24" aria-hidden className="mt-0.5 h-6 w-6 flex-none text-action" fill="none" stroke="currentColor" strokeWidth="1.6">
            <circle cx="12" cy="12" r="9" />
            <path d="M3 12h18M12 3c3 3 4 6 4 9s-1 6-4 9c-3-3-4-6-4-9s1-6 4-9z" />
          </svg>
          <div className="min-w-0">
            <label htmlFor="language" className="text-sm font-medium text-ink">
              {t("settings.language.label")}
              {languageCode() !== "en" && (
                <span lang="en" className="text-muted">
                  {" / Language"}
                </span>
              )}
            </label>
            <p className="text-xs text-muted">{t("settings.language.help")}</p>
          </div>
        </div>
        <span className="relative inline-flex max-w-full">
          <select
            id="language"
            ref={select}
            value={language_set ? language : SYSTEM}
            onChange={(e) => void pick(e.target.value)}
            className="w-full appearance-none rounded-lg border border-line bg-raised py-1.5 pl-3 pr-8 text-sm text-ink"
          >
            <option value={SYSTEM}>{t("settings.language.system", { language: languageName(system_language) })}</option>
            {languages.map(({ code, name }) => (
              <option key={code} value={code} lang={code}>
                {name}
              </option>
            ))}
          </select>
          <ChevronDown className="pointer-events-none absolute right-2 top-1/2 h-4 w-4 -translate-y-1/2 text-muted" aria-hidden />
        </span>
      </div>
      {problem && (
        <Problem>
          <Failed lead="settings.language.failed" why={problem} />
        </Problem>
      )}
    </div>
  );
}
