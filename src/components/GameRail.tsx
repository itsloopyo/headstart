// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { memo, useState, type ReactNode } from "react";
import { Heart, LibraryBig, ScanFace, SlidersHorizontal, type LucideIcon } from "lucide-react";
import { gameTitle } from "@/lib/game";
import { English, safetyEnglish, t, toldText } from "@/lib/i18n";
import type { GameRow } from "@/lib/ipc";
import { useTip } from "@/lib/tips";
import { isUntested } from "@/lib/untested";
import { Bubble } from "./Bubble";
import { DiscordRow } from "./Discord";

/** The Games button's first-start bubble. */
export const gamesTip = () => t("rail.games.tip");

/** The Tracker button's first-start bubble. */
export function udpTip(port: number): string {
  return t("rail.tracker.tip", { port: String(port) });
}

export const GameRail = memo(function GameRail({
  games,
  selected,
  onSelect,
  loading,
  catalogShown,
  catalogNote,
  onCatalog,
  settingsShown,
  onSettings,
  trackerShown,
  trackerNote,
  onTracker,
  trackerAction = null,
  supportShown,
  onSupport,
  port,
  errors = null,
}: {
  games: GameRow[];
  selected: number | null;
  onSelect: (pid: number) => void;
  loading: boolean;
  catalogShown: boolean;
  catalogNote: string;
  onCatalog: () => void;
  settingsShown: boolean;
  onSettings: () => void;
  trackerShown: boolean;
  trackerNote: string;
  onTracker: () => void;
  /** Beside the Tracker button: the webcam's Start and Stop. */
  trackerAction?: ReactNode;
  supportShown: boolean;
  onSupport: () => void;
  /** Where the tracker port listens, null until known, for the Tracker button's first-start bubble. */
  port: number | null;
  /** What the window cannot do, below the page buttons. Null for nothing, so the rail is not drawn again for it. */
  errors?: ReactNode;
}) {
  const [showAll, setShowAll] = useState(false);
  const tour = useTip();
  const ready = games.filter((g) => g.info?.supported);
  // An engine is no sign of a game: opentrack ships openvr_api.dll among its modules, so every
  // window without a profile goes under the other windows.
  const rest = games.filter((g) => !g.info?.supported);

  return (
    <nav aria-label={t("rail.running.title")} className="contents">
      <div className="flex-none px-5 pb-3 pt-2">
        <h2 className="font-display text-[15px] font-semibold text-ink">{t("rail.running.title")}</h2>
        <p className="mt-0.5 text-xs text-muted">{t("rail.running.help")}</p>
      </div>
      <div className="scroll-quiet min-h-0 flex-none grow basis-24 overflow-y-auto px-3 pb-4">
        {ready.length === 0 && !loading && (
          <div className="mx-2 rounded-xl border border-dashed border-line px-4 py-5 text-sm text-muted">
            {t("rail.running.empty")}
          </div>
        )}
        <ul className="space-y-1">
          {ready.map((g) => (
            <Row key={g.pid} game={g} selected={selected === g.pid} onSelect={onSelect} />
          ))}
        </ul>

        {rest.length > 0 && (
          <button
            type="button"
            onClick={() => setShowAll((v) => !v)}
            className="mx-2 mt-5 text-xs text-muted underline-offset-4 hover:text-ink hover:underline"
            aria-expanded={showAll}
          >
            {showAll ? t("rail.other.hide") : t("rail.other.show", { count: rest.length })}
          </button>
        )}
        {showAll && (
          <ul className="mt-2 space-y-1">
            {rest.map((g) => (
              <Row key={g.pid} game={g} selected={selected === g.pid} onSelect={onSelect} />
            ))}
          </ul>
        )}
      </div>
      <div className="sticky bottom-0 z-10 flex-none space-y-1 border-t border-line/70 bg-base px-3 pb-3 pt-1 [@media(max-height:740px)]:space-y-0">
        <PageButton
          Icon={LibraryBig}
          title={t("rail.games.title")}
          note={catalogNote}
          shown={catalogShown}
          onOpen={onCatalog}
          tipId="rail-games-tip"
          bubble={
            tour.tip === "games" && (
              <Bubble id="rail-games-tip" tour={tour}>
                {gamesTip()}
              </Bubble>
            )
          }
        />
        <PageButton
          Icon={ScanFace}
          title={t("rail.tracker.title")}
          note={trackerNote}
          shown={trackerShown}
          onOpen={onTracker}
          action={trackerAction}
          tipId="rail-udp-tip"
          bubble={
            tour.tip === "udp" &&
            port !== null && (
              <Bubble id="rail-udp-tip" tour={tour}>
                {udpTip(port)}
              </Bubble>
            )
          }
        />
        <PageButton
          Icon={SlidersHorizontal}
          title={t("rail.settings.title")}
          note={t("rail.settings.note")}
          shown={settingsShown}
          onOpen={onSettings}
        />
        <PageButton Icon={Heart} title={t("rail.support.title")} note={t("rail.support.note")} shown={supportShown} onOpen={onSupport} />
        <DiscordRow />
        {errors && <div className="scroll-quiet max-h-40 overflow-y-auto">{errors}</div>}
      </div>
    </nav>
  );
});

/** One of the pages the rail opens, marked while it shows, with its first-start bubble beside it
 * while that shows. */
function PageButton({
  Icon,
  title,
  note,
  shown,
  onOpen,
  tipId,
  action = null,
  bubble = null,
}: {
  Icon: LucideIcon;
  title: string;
  note: string;
  shown: boolean;
  onOpen: () => void;
  tipId?: string;
  /** A control beside the button, kept out of it so the two take their own clicks. */
  action?: ReactNode;
  bubble?: ReactNode;
}) {
  return (
    <div className="relative">
      <button
        type="button"
        onClick={onOpen}
        aria-current={shown || undefined}
        aria-describedby={bubble ? tipId : undefined}
        className={`flex w-full items-center gap-3 rounded-xl px-3 py-2.5 text-left transition-colors [@media(max-height:740px)]:py-1.5 ${
          shown ? "bg-raised" : "hover:bg-white/[0.035]"
        } ${bubble ? "ring-2 ring-action/70" : ""} ${action ? "pr-20" : ""}`}
      >
        <Icon className="h-4 w-4 flex-none text-muted" aria-hidden />
        <span className="min-w-0 flex-1">
          <span className="block text-sm text-ink">{title}</span>
          <span className="block text-xs text-muted [@media(max-height:740px)]:sr-only">{note}</span>
        </span>
      </button>
      {action}
      {bubble}
    </div>
  );
}

/** What the rail says under a running game's name. */
function rowNote(game: GameRow): string {
  const untested = isUntested(game);
  if (game.backend_loaded) return t(untested ? "rail.game.loaded_untested" : "rail.game.loaded");
  if (untested) return t(game.parked ? "rail.game.no_profile" : "rail.game.untested", { engine: game.info!.label });
  if (game.parked) return t("rail.game.prerelease");
  if (game.auto_note) return toldText(game.auto_note);
  if (!game.info) return t("rail.game.unread");
  if (game.info.engine !== "unknown") return game.info.label;
  // A backend that claims the game by its exe runs in it whether or not the engine was recognised.
  if (!game.info.supported) return t("rail.game.engine_unknown");
  // With its modules unread, a backend already in the game does not show; with another mod in it, tracking may be on.
  if (game.probe_error) return t("rail.game.unread");
  return game.installed_mod ? game.info.label : t("rail.game.off");
}

/** The note, cut at two lines. A warning is whole, with the English below it. */
function RowNote({ game }: { game: GameRow }) {
  const note = rowNote(game);
  const msg = game.auto_note !== null && typeof game.auto_note === "object" && note === toldText(game.auto_note) ? game.auto_note : null;
  const warning = msg !== null && safetyEnglish(msg.key, msg.args) !== null;
  return (
    <>
      <span className={`text-xs text-muted ${warning ? "block" : "line-clamp-2"}`}>{note}</span>
      {warning && (
        <span className="block text-muted">
          <English of={msg.key} args={msg.args} />
        </span>
      )}
    </>
  );
}

function Row({ game, selected, onSelect }: { game: GameRow; selected: boolean; onSelect: (pid: number) => void }) {
  const supported = game.info?.supported ?? false;
  return (
    <li>
      <button
        type="button"
        onClick={() => onSelect(game.pid)}
        aria-current={selected || undefined}
        className={`group flex w-full items-center gap-3 rounded-xl px-3 py-2.5 text-left transition-colors ${
          selected ? "bg-raised" : "hover:bg-white/[0.035]"
        }`}
      >
        <span
          className={`h-8 w-1 flex-none rounded-full transition-colors ${
            game.backend_loaded ? "bg-good" : selected ? "bg-action" : "bg-transparent"
          }`}
          aria-hidden
        />
        <span className="min-w-0 flex-1">
          <span className={`block truncate text-sm ${supported ? "text-ink" : "text-muted"}`}>
            {gameTitle(game)}
          </span>
          <RowNote game={game} />
        </span>
      </button>
    </li>
  );
}
