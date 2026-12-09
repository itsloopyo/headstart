// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { memo, useState } from "react";
import { ExternalLink, Heart } from "lucide-react";
import { problemOf, t } from "@/lib/i18n";
import { ipc } from "@/lib/ipc";
import { Failed, type Failure } from "./Failed";
import { Problem } from "./OptionControls";

const sites = [
  { site: "patreon", name: "Patreon" },
  { site: "kofi", name: "Ko-fi" },
  { site: "sponsors", name: "GitHub Sponsors" },
] as const;

export const Support = memo(function Support() {
  const [error, setError] = useState<Failure | null>(null);
  const open = (site: (typeof sites)[number]) => {
    setError(null);
    ipc.openSupportPage(site.site).catch((e) => setError({ lead: "support.error", args: { site: site.name }, why: problemOf(e) }));
  };
  return (
    <section className="enter-panel flex max-w-2xl flex-col gap-5 pb-4" aria-labelledby="support-title">
      <header>
        <h1 id="support-title" className="font-display text-2xl font-semibold text-ink">{t("support.title")}</h1>
        <div className="mt-2 space-y-2 text-sm text-muted">
          <p className="font-semibold text-ink">{t("support.free")}</p>
          <p>{t("support.story")}</p>
          <p>{t("support.ask")}</p>
          <p>{t("support.making")}</p>
        </div>
      </header>
      <div className="flex flex-wrap gap-2">
        {sites.map((s) => (
          <button
            key={s.site}
            type="button"
            onClick={() => open(s)}
            className="inline-flex items-center gap-1.5 rounded-lg bg-action px-3 py-1.5 text-sm font-medium text-white transition-colors hover:bg-action/85"
          >
            <Heart className="h-4 w-4" aria-hidden />
            {s.name}
            <ExternalLink className="h-3.5 w-3.5" aria-hidden />
          </button>
        ))}
      </div>
      {error && (
        <Problem>
          <div>
            <Failed {...error} />
          </div>
        </Problem>
      )}
      <p className="text-sm text-muted">{t("support.thanks")}</p>
      <p className="text-xs text-muted">{t("support.licence")}</p>
    </section>
  );
});

