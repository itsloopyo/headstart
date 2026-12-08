// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { useCallback, useEffect, useRef, useState, type RefObject } from "react";
import { Search, X } from "lucide-react";
import { t } from "@/lib/i18n";

const dialogOpen = () => document.querySelector('[aria-modal="true"]') !== null;

/** Ctrl+F opens the finder, or selects its text if it is open; nothing while a dialog is up. */
function useFindKey(open: () => void) {
  useEffect(() => {
    const key = (e: KeyboardEvent) => {
      // By key position, so Ctrl+F works on keyboard layouts where that key is not "f".
      if (!(e.ctrlKey || e.metaKey) || e.altKey || e.shiftKey || e.code !== "KeyF") return;
      // The WebView's own find bar searches text, not games.
      e.preventDefault();
      if (dialogOpen()) return;
      open();
    };
    window.addEventListener("keydown", key);
    return () => window.removeEventListener("keydown", key);
  }, [open]);
}

/** Floats over the top right of the page while it scrolls. Escape or the close button clears it. */
export function Finder({
  query,
  onQuery,
  matches,
  input,
  onClose,
}: {
  query: string;
  onQuery: (q: string) => void;
  matches: number;
  input: RefObject<HTMLInputElement>;
  onClose: () => void;
}) {
  useEffect(() => input.current?.focus(), [input]);
  return (
    <div className="pointer-events-none sticky top-0 z-20 -mb-5 flex h-0 items-start justify-end">
      <div
        role="search"
        className="pointer-events-auto flex w-72 items-center gap-2 rounded-xl border border-action/60 bg-panel px-3 py-2 shadow-lg shadow-black/40"
      >
        <Search className="h-4 w-4 flex-none text-muted" aria-hidden />
        <input
          ref={input}
          type="search"
          value={query}
          onChange={(e) => onQuery(e.target.value)}
          placeholder={t("finder.placeholder")}
          aria-label={t("finder.label")}
          className="min-w-0 flex-1 bg-transparent text-sm text-ink placeholder:text-muted focus:outline-none [&::-webkit-search-cancel-button]:hidden"
        />
        <span role="status" className="tabular flex-none text-xs text-muted">
          {query.trim() ? t("finder.matches", { count: matches }) : ""}
        </span>
        <button type="button" onClick={onClose} aria-label={t("finder.close")} className="flex-none rounded text-muted hover:text-ink">
          <X className="h-4 w-4" aria-hidden />
        </button>
      </div>
    </div>
  );
}

/** The finder's state. Ctrl+F opens it; Escape or its close button clears it and puts the
 * keyboard back where it was. */
export function useFinder() {
  const [query, setQuery] = useState("");
  const [finding, setFinding] = useState(false);
  const input = useRef<HTMLInputElement>(null);
  // Where the keyboard was before Ctrl+F, to go back to when the finder closes.
  const before = useRef<HTMLElement | null>(null);
  const open = useCallback(() => {
    if (!input.current) before.current = document.activeElement instanceof HTMLElement ? document.activeElement : null;
    setFinding(true);
    input.current?.focus();
    input.current?.select();
  }, []);
  useFindKey(open);
  const close = useCallback(() => {
    // A field removed while it holds the focus sends no focusout, and Headstart would go on taking keys as typed.
    input.current?.blur();
    setFinding(false);
    setQuery("");
    if (before.current?.isConnected) before.current.focus();
    before.current = null;
  }, []);
  useEffect(() => {
    if (!finding) return;
    const key = (e: KeyboardEvent) => {
      // Escape while an input method is composing takes back what is being composed.
      if (e.key === "Escape" && !e.isComposing && !dialogOpen()) close();
    };
    window.addEventListener("keydown", key);
    return () => window.removeEventListener("keydown", key);
  }, [finding, close]);
  return { query, setQuery, finding, input, close };
}
