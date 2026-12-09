// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { useEffect, useState } from "react";
import { getCurrentWindow } from "@tauri-apps/api/window";
import { Copy, Minus, Square, X } from "lucide-react";
import { languageKnown, t, type Key } from "@/lib/i18n";
import { ipc } from "@/lib/ipc";
import { palette } from "@/lib/palette";

const appWindow = getCurrentWindow();

function useMaximized() {
  const [maximized, setMaximized] = useState(false);
  useEffect(() => {
    let off: (() => void) | undefined;
    let disposed = false;
    const sync = () => void appWindow.isMaximized().then(setMaximized);
    sync();
    void appWindow.onResized(sync).then((u) => {
      if (disposed) u();
      else off = u;
    });
    return () => {
      disposed = true;
      off?.();
    };
  }, []);
  return maximized;
}

export function TitleBar({ children }: { children?: React.ReactNode }) {
  const maximized = useMaximized();
  const [version, setVersion] = useState<string | null>(null);
  useEffect(() => {
    void ipc.version().then(setVersion);
  }, []);
  return (
    <header data-tauri-drag-region className="flex h-10 flex-none items-center justify-between pl-4">
      <div data-tauri-drag-region className="flex items-center gap-2.5">
        <Mark />
        <span data-tauri-drag-region className="font-display text-[13px] font-semibold text-ink">
          HeadStart
        </span>
        {version && (
          <span data-tauri-drag-region className="text-[11px] tabular-nums text-muted">
            {version}
          </span>
        )}
      </div>
      <div className="flex items-center gap-3">
        {children}
        <div className="flex">
          <Caption k="app.window.minimize" onClick={() => void appWindow.minimize()}>
            <Minus className="h-4 w-4" aria-hidden />
          </Caption>
          <Caption k={maximized ? "app.window.restore" : "app.window.maximize"} onClick={() => void appWindow.toggleMaximize()}>
            {maximized ? <Copy className="h-3.5 w-3.5" aria-hidden /> : <Square className="h-3.5 w-3.5" aria-hidden />}
          </Caption>
          <Caption k="app.window.close" danger onClick={() => void appWindow.close()}>
            <X className="h-4 w-4" aria-hidden />
          </Caption>
        </div>
      </div>
    </header>
  );
}

function Mark({ size = 18 }: { size?: number }) {
  return (
    <svg width={size} height={size} viewBox="0 0 64 64" aria-hidden>
      <circle cx="32" cy="30" r="17" fill="none" stroke={palette.action} strokeWidth="5" />
      <path d="M12 34 C 20 26, 44 26, 52 34" fill="none" stroke={palette.caution} strokeWidth="5" strokeLinecap="round" />
      <path d="M24 54 L 32 46 L 40 54" fill="none" stroke={palette.action} strokeWidth="5" strokeLinecap="round" strokeLinejoin="round" />
    </svg>
  );
}

function Caption({
  k,
  danger,
  onClick,
  children,
}: {
  k: Key;
  danger?: boolean;
  onClick: () => void;
  children: React.ReactNode;
}) {
  return (
    <button
      type="button"
      // The bar shows before the settings say the language.
      aria-label={languageKnown() ? t(k) : undefined}
      onClick={onClick}
      className={`flex h-10 w-12 items-center justify-center text-muted transition-colors hover:text-ink ${
        danger ? "hover:bg-fault hover:text-white" : "hover:bg-white/5"
      }`}
    >
      {children}
    </button>
  );
}

type ResizeDirection = "North" | "South" | "East" | "West" | "NorthEast" | "NorthWest" | "SouthEast" | "SouthWest";

const EDGES: { dir: ResizeDirection; className: string }[] = [
  { dir: "North", className: "left-2 right-2 top-0 h-1 cursor-ns-resize" },
  { dir: "South", className: "left-2 right-2 bottom-0 h-1 cursor-ns-resize" },
  { dir: "West", className: "top-2 bottom-2 left-0 w-1 cursor-ew-resize" },
  { dir: "East", className: "top-2 bottom-2 right-0 w-1 cursor-ew-resize" },
  { dir: "NorthWest", className: "left-0 top-0 h-2 w-2 cursor-nwse-resize" },
  { dir: "NorthEast", className: "right-0 top-0 h-2 w-2 cursor-nesw-resize" },
  { dir: "SouthWest", className: "left-0 bottom-0 h-2 w-2 cursor-nesw-resize" },
  { dir: "SouthEast", className: "right-0 bottom-0 h-2 w-2 cursor-nwse-resize" },
];

/**
 * A transparent window has no OS resize frame, so these strips hand edge drags to the
 * compositor.
 */
export function ResizeEdges() {
  const maximized = useMaximized();
  if (maximized) return null;
  return (
    <div className="pointer-events-none fixed inset-0 z-40">
      {EDGES.map((e) => (
        <div
          key={e.dir}
          onMouseDown={(ev) => {
            if (ev.button === 0) void appWindow.startResizeDragging(e.dir);
          }}
          className={`pointer-events-auto absolute ${e.className}`}
        />
      ))}
    </div>
  );
}
