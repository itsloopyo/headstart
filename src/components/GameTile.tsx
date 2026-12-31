// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { useState, type ReactNode } from "react";
import { Download, Heart, LoaderCircle, Play, Settings2 } from "lucide-react";
import { Safety, safetyEnglish, T, t, toldText, type Arg, type Key, type Msg, type Told } from "@/lib/i18n";
import { boxArtUrl, type PackageView } from "@/lib/ipc";
import { GENERATED_BAND } from "@/lib/boxart";
import { artNotLoaded, type CatalogRow, type RowAction } from "@/lib/catalog";

/** Shown on a tile while its game starts, or while the head tracking Play starts it with downloads first. */
function Starting({ downloading }: { downloading: boolean }) {
  return (
    <span
      className="absolute left-2 top-2 flex items-center gap-1.5 rounded-full bg-black/70 px-2 py-0.5 text-[11px] text-white/85 backdrop-blur-sm"
      aria-hidden
    >
      <LoaderCircle className="h-3 w-3 flex-none animate-spin" aria-hidden />
      {t(downloading ? "tile.downloading" : "tile.starting")}
    </span>
  );
}

/** Where a game's head tracking download is: coming in, failed, or behind the catalog. Nothing
 * is said of one not downloaded yet, which Play downloads before it starts the game. A dev
 * build's tile names the build, with its version, and offers it while an earlier dev build is
 * the one here. A pre-release the player chose to get is named too. */
function PackageLine({ pkg, onDownload }: { pkg: PackageView; onDownload: (pkg: PackageView) => void }) {
  const behind = pkg.dev && pkg.here !== null && pkg.here !== pkg.latest;
  if (pkg.downloading) {
    const [done, total] = pkg.downloading;
    const percent = total > 0 ? Math.floor((done * 100) / total) : null;
    return (
      <p className="-mt-0.5 flex items-center gap-1 text-[11px] text-muted" role="status">
        <LoaderCircle className="h-3 w-3 flex-none animate-spin" aria-hidden />
        {pkg.dev
          ? percent === null
            ? t("tile.package.downloading.dev", { version: pkg.latest })
            : t("tile.package.downloading.dev.percent", { version: pkg.latest, percent })
          : percent === null
            ? t("tile.package.downloading")
            : t("tile.package.downloading.percent", { percent })}
      </p>
    );
  }
  const download = (label: ReactNode) => (
    <button type="button" onClick={() => onDownload(pkg)} className="font-medium text-ink underline underline-offset-4 hover:text-ink">
      {label}
    </button>
  );
  if (pkg.error) {
    return (
      <p className="-mt-0.5 text-[11px] text-caution" title={toldText(pkg.error)}>
        <T k="tile.package.failed" tags={{ retry: download }} />
      </p>
    );
  }
  if (behind) {
    return (
      <p className="-mt-0.5 text-[11px] text-muted">
        <T k="tile.package.behind" args={{ here: pkg.here, latest: pkg.latest }} tags={{ download }} />
      </p>
    );
  }
  if (pkg.dev) {
    return <p className="-mt-0.5 text-[11px] text-muted">{t("tile.package.dev", { version: pkg.here ?? pkg.latest })}</p>;
  }
  if (pkg.here !== null && pkg.here_prerelease) {
    return <p className="-mt-0.5 text-[11px] text-muted">{t("tile.package.prerelease", { version: pkg.here })}</p>;
  }
  return null;
}

/** Safety text in a tooltip, with the English below it until a native speaker has checked it. */
function safetyTip(key: Key, args: Record<string, Arg>): string {
  const english = safetyEnglish(key, args);
  return english ? `${t(key, args)}\n${english}` : t(key, args);
}

/** What Play does, and whether it turns head tracking on, for its button's tooltip. */
function playTip(row: CatalogRow, store: Told, pkg: PackageView | null): string {
  const start = { game: row.name, store };
  if (row.neverLoads) return safetyTip("tile.play.tip.never", { ...start, anticheat: row.neverLoads });
  if (row.manualAnticheat) return safetyTip("tile.play.tip.manual", { ...start, anticheat: row.manualAnticheat });
  if (pkg?.dev) return t("tile.play.tip.dev", { ...start, version: pkg.latest, package: pkg.name });
  if (pkg) return t("tile.play.tip.package", { ...start, package: pkg.name });
  return t("tile.play.tip", start);
}

/** One game: its box art, or its name on a plain card, with what it offers along the bottom. */
export function GameTile({
  row,
  art,
  artVersion,
  generated,
  installed,
  linuxBuild,
  needsProton,
  action,
  onPlay,
  onGet,
  onSelect,
  favourite,
  onFavourite,
  onSettings,
  pkg,
  onDownload,
  onProblem,
}: {
  row: CatalogRow;
  /** The game has box art on this PC. */
  art: boolean;
  /** Goes up when downloaded art may have replaced what the tile shows. */
  artVersion: number;
  /** The art is a portrait Steam generated for a game with only landscape art: shown as its
   * header band over a darkened blur of itself. */
  generated: boolean;
  /** A store lists the game as installed on this PC, or it is running; null until the stores
   * have been read, or when they could not be. */
  installed: boolean | null;
  /** Steam installed the game's own Linux build, which Headstart cannot load into. */
  linuxBuild: boolean;
  needsProton: boolean;
  action: RowAction;
  onPlay: () => void;
  /** Shows where to get a game no store has installed. */
  onGet: () => void;
  onSelect: (pid: number) => void;
  /** The player marked the game with the heart, so the page lists it before the others. */
  favourite: boolean;
  onFavourite: (favourite: boolean) => void;
  /** Opens the game's settings, or for a game with a package what of it is on this PC; null
   * for a game whose settings file is known only once it runs. */
  onSettings: (() => void) | null;
  /** The catalog package that is the game's head tracking, when it has one: its dev build for
   * a dev build's tile. */
  pkg: PackageView | null;
  onDownload: (pkg: PackageView) => void;
  /** The art could not be shown, for the page's list. */
  onProblem: (problem: Msg) => void;
}) {
  // The art's version that would not load: a later version (downloaded art) is tried again.
  const [brokenAt, setBrokenAt] = useState<number | null>(null);
  const shown = art && row.art !== null && brokenAt !== artVersion;
  const src = shown ? boxArtUrl(row.art!, artVersion) : "";
  const top = GENERATED_BAND.top * 1.5 * 100;
  const play = action.kind === "play" ? action : null;
  const get = installed === false && action.kind === "none";
  // Kept a button while the game starts, so the keyboard focus a click or Enter left on it stays.
  const pressable = play !== null || get || action.kind === "starting";
  const box = "group relative block aspect-[2/3] w-full overflow-hidden rounded-xl border border-line/70 bg-panel shadow-sm";
  const picture = (
    <>
      {/* The art is dimmed for a game that is not installed; the sign over it is not. */}
      <span className={`block h-full w-full ${installed === false ? "opacity-40 grayscale" : ""}`}>
        {shown ? (
          <>
            <img
              src={src}
              alt=""
              loading="lazy"
              crossOrigin="anonymous"
              draggable={false}
              onError={() => {
                // Also where a response without the CORS header lands: the image is refused.
                onProblem(artNotLoaded(row.name, row.art!, src));
                setBrokenAt(artVersion);
              }}
              className={`h-full w-full object-cover ${generated ? "scale-110 blur-xl brightness-50" : ""}`}
            />
            {generated && (
              <span className="absolute inset-0 flex items-center" data-generated>
                <span className="block w-full overflow-hidden shadow-lg" style={{ aspectRatio: `1 / ${(GENERATED_BAND.bottom - GENERATED_BAND.top) * 1.5}` }}>
                  <img src={src} alt="" crossOrigin="anonymous" draggable={false} className="block w-full" style={{ marginTop: `-${top}%` }} />
                </span>
              </span>
            )}
          </>
        ) : (
          <span className="flex h-full items-center justify-center bg-gradient-to-b from-raised to-panel p-4 text-center">
            <span
              className={`${play || get ? "transition-opacity duration-150 group-hover:opacity-0 group-focus-visible:opacity-0 " : pressable ? "" : "selectable "}font-display text-base font-semibold leading-snug text-ink/90`}
            >
              {row.name}
            </span>
          </span>
        )}
      </span>
      {(play || get) && (
        // Nothing over the art at rest; on hover or keyboard focus it darkens under a play or get sign.
        <span
          className="pointer-events-none absolute inset-0 flex flex-col items-center justify-center gap-2 bg-black/55 opacity-0 transition-opacity duration-150 group-hover:opacity-100 group-focus-visible:opacity-100"
          aria-hidden
        >
          <span className="flex h-12 w-12 items-center justify-center rounded-full bg-white/95 text-black shadow-lg">
            {play ? <Play className="ml-0.5 h-5 w-5 fill-current" /> : <Download className="h-5 w-5" />}
          </span>
          {/* A name card has no caption, so its name moves under the sign. */}
          <span className="px-3 text-center text-xs font-semibold leading-snug text-white">
            {shown ? t(play ? "tile.play" : "tile.get") : t(play ? "tile.play.game" : "tile.get.game", { game: row.name })}
          </span>
        </span>
      )}
    </>
  );
  return (
    <figure
      className="group/tile relative min-w-0"
      onContextMenu={
        onSettings
          ? (e) => {
              e.preventDefault();
              onSettings();
            }
          : undefined
      }
    >
      {pressable ? (
        <button
          type="button"
          onClick={play ? onPlay : get ? onGet : undefined}
          aria-disabled={play || get ? undefined : true}
          title={play ? playTip(row, play.store, pkg) : get ? t("tile.get.tip", { game: row.name }) : undefined}
          aria-label={
            play ? t("tile.play.label", { game: row.name, store: play.store }) : t(get ? "tile.get.game" : "tile.starting.label", { game: row.name })
          }
          className={`${box} text-left ${play || get ? "active:scale-[0.99]" : "cursor-default"}`}
        >
          {picture}
          {action.kind === "starting" && <Starting downloading={pkg?.downloading != null} />}
        </button>
      ) : (
        <div className={box}>
          {picture}
          {action.kind === "running" && (
            <button
              type="button"
              onClick={() => onSelect(action.pid)}
              className="absolute left-2 top-2 flex items-center gap-1.5 rounded-full bg-black/70 px-2 py-0.5 text-[11px] font-medium text-good underline-offset-4 backdrop-blur-sm hover:underline"
            >
              <span className="h-1.5 w-1.5 rounded-full bg-good" aria-hidden />
              {t("tile.running")}
            </button>
          )}
        </div>
      )}
      <button
        type="button"
        onClick={() => onFavourite(!favourite)}
        aria-pressed={favourite}
        aria-label={t("tile.favourite", { game: row.name })}
        title={t(favourite ? "tile.favourite.remove" : "tile.favourite.add", { game: row.name })}
        data-favourite={row.key}
        className={`absolute right-2 top-2 flex h-7 w-7 items-center justify-center rounded-full bg-black/70 backdrop-blur-sm transition-opacity duration-150 hover:bg-black/85 ${
          favourite
            ? "text-fault"
            : "text-white/90 opacity-0 hover:text-white focus-visible:opacity-100 group-hover/tile:opacity-100 group-focus-within/tile:opacity-100"
        }`}
      >
        <Heart className={`h-4 w-4 ${favourite ? "fill-current" : ""}`} aria-hidden />
      </button>
      {onSettings && (
        <button
          type="button"
          onClick={onSettings}
          aria-label={t("tile.settings", { game: row.name })}
          title={t("tile.settings.tip", { game: row.name })}
          className="absolute right-2 top-11 flex h-7 w-7 items-center justify-center rounded-full bg-black/70 text-white/90 opacity-0 backdrop-blur-sm transition-opacity duration-150 hover:bg-black/85 hover:text-white focus-visible:opacity-100 group-hover/tile:opacity-100 group-focus-within/tile:opacity-100"
        >
          <Settings2 className="h-4 w-4" aria-hidden />
        </button>
      )}
      {/* Mounted with the tile, so the change to "Starting" is announced. */}
      <span className="sr-only" role="status">
        {action.kind === "starting" ? t("tile.starting.game", { game: row.name }) : ""}
      </span>
      {/* A name card already shows the name; its caption only keeps the rows even. */}
      <figcaption
        aria-hidden={shown ? undefined : true}
        className={`mt-1.5 truncate text-xs text-muted ${shown ? "selectable" : "invisible"}`}
        title={shown ? row.name : undefined}
      >
        {row.name}
      </figcaption>
      {installed === false && <p className="-mt-0.5 text-[11px] text-muted">{t("tile.notInstalled")}</p>}
      {needsProton && <p className="-mt-0.5 text-[11px] text-caution">{t("tile.protonVr")}</p>}
      {linuxBuild && (
        <p className="-mt-0.5 text-[11px] text-caution" title={t("tile.linuxBuild.tip", { game: row.name })}>
          {t("tile.linuxBuild")}
          {/* The tooltip's instructions, for a screen reader, which mostly leaves a title unsaid. */}
          <span className="sr-only"> {t("tile.linuxBuild.tip", { game: row.name })}</span>
        </p>
      )}
      {row.manualAnticheat && (
        <p className="-mt-0.5 text-[11px] text-caution">
          <Safety k="anticheat.manual.note" args={{ anticheat: row.manualAnticheat }} />
        </p>
      )}
      {row.prerelease && <p className="-mt-0.5 text-[11px] text-caution">{t("tile.prerelease")}</p>}
      {pkg && <PackageLine pkg={pkg} onDownload={onDownload} />}
    </figure>
  );
}
