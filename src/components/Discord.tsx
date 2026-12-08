// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { useState } from "react";
import { ExternalLink, MessagesSquare } from "lucide-react";
import { problemOf, t } from "@/lib/i18n";
import { ipc } from "@/lib/ipc";
import { Failed, type Failure } from "./Failed";

function useDiscord() {
  const [error, setError] = useState<Failure | null>(null);
  const open = () => {
    setError(null);
    ipc.openSupportPage("discord").catch((e) => setError({ lead: "game.error.discord", why: problemOf(e) }));
  };
  return { open, error };
}

export function DiscordRow() {
  const { open, error } = useDiscord();
  return (
    <>
      <button
        type="button"
        onClick={open}
        className="flex w-full items-center gap-3 rounded-xl px-3 py-2.5 [@media(max-height:740px)]:py-1.5 text-left transition-colors hover:bg-white/[0.035]"
      >
        <MessagesSquare className="h-4 w-4 flex-none text-muted" aria-hidden />
        <span className="min-w-0 flex-1">
          <span className="block text-sm text-ink">Discord</span>
          <span className="block text-xs text-muted [@media(max-height:740px)]:sr-only">{t("rail.discord.note")}</span>
        </span>
        <ExternalLink className="h-3.5 w-3.5 flex-none text-muted" aria-hidden />
      </button>
      {error && (
        <p role="alert" className="selectable px-3 text-xs text-fault">
          <Failed {...error} />
        </p>
      )}
    </>
  );
}

export function DiscordLink() {
  const { open, error } = useDiscord();
  return (
    <span className="flex items-center gap-2">
      <button
        type="button"
        onClick={open}
        className="flex items-center gap-1.5 text-xs text-muted underline-offset-4 hover:text-ink hover:underline"
      >
        <MessagesSquare className="h-3.5 w-3.5" aria-hidden />
        {t("game.discord")}
        <ExternalLink className="h-3 w-3" aria-hidden />
      </button>
      {error && (
        <span role="alert" className="selectable text-xs text-fault">
          <Failed {...error} />
        </span>
      )}
    </span>
  );
}
