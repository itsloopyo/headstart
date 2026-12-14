// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { t } from "@/lib/i18n";
import type { TrackerView } from "@/lib/ipc";
import { portErrorText, trackerLabel } from "@/lib/tracker";

/** The title bar's tracker status. It only reports; a click opens the Tracker page, where
 * the port and Stop are. */
export function TrackerChip({
  tracker,
  webcam,
  onOpen,
}: {
  tracker: TrackerView | null;
  /** The built-in webcam tracker is running. */
  webcam: boolean;
  onOpen: () => void;
}) {
  if (!tracker) return null;
  const live = tracker.state?.live ?? false;
  const label = trackerLabel(tracker, webcam);
  const source = tracker.state?.source;
  const detail = tracker.error ? portErrorText(tracker.error, "elsewhere") : live && source ? t("chip.sending", { source }) : null;
  const title = detail ? t("text.sentences", { first: detail, second: t("chip.open") }) : t("chip.open");

  return (
    <button
      type="button"
      onClick={onOpen}
      title={title}
      aria-label={t("chip.label", { state: label, about: title })}
      className="flex items-center gap-2 rounded-full border border-line bg-panel/70 px-3 py-1 text-xs transition-colors hover:bg-raised"
    >
      <span
        className={`h-2 w-2 rounded-full ${tracker.error ? "bg-fault" : live ? "live-dot bg-good" : "bg-muted/60"}`}
        aria-hidden
      />
      <span className={tracker.error ? "text-fault" : live ? "text-ink" : "text-muted"}>{label}</span>
      {tracker.players
        .filter((p) => p.live || p.error)
        .map((p) => (
          <span
            key={p.player}
            className={`tabular rounded-full px-1.5 py-px font-medium ${p.error ? "bg-fault/15 text-fault" : "bg-good/15 text-good"}`}
            title={p.error ? portErrorText(p.error, "elsewhere") : t("chip.player_live", { player: String(p.player), port: String(p.port) })}
          >
            {t("chip.player", { player: String(p.player) })}
          </span>
        ))}
    </button>
  );
}
