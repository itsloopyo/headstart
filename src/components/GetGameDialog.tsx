// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { useEffect, useRef, useState } from "react";
import { LoaderCircle, X } from "lucide-react";
import { problemOf, Said, t, type Told } from "@/lib/i18n";
import { ipc, type StoreOffer, type StoreOffers } from "@/lib/ipc";
import type { CatalogRow } from "@/lib/catalog";
import { smallButton } from "./buttons";
import { Problem } from "./OptionControls";
import { useDialogFocus } from "./useDialogFocus";

/** Where to get a game that is not installed: the stores its profile names, owned ones first. */
export function GetGameDialog({ row, onClose }: { row: CatalogRow; onClose: () => void }) {
  const [offers, setOffers] = useState<StoreOffers | null>(null);
  const [error, setError] = useState<Told | null>(null);
  const [openError, setOpenError] = useState<Told | null>(null);
  // A link on its way: GOG's page is looked up on the web first, which can take seconds.
  const [opening, setOpening] = useState(false);
  const dialog = useRef<HTMLDivElement>(null);
  const close = useRef<HTMLButtonElement>(null);
  useDialogFocus(dialog, close, offers === null, onClose);

  useEffect(() => {
    let live = true;
    ipc.storeOffers(row.key).then(
      (o) => live && setOffers(o),
      (e) => live && setError(problemOf(e)),
    );
    return () => {
      live = false;
    };
  }, [row.key]);

  const open = (o: StoreOffer, link: "install" | "page") => {
    setOpenError(null);
    setOpening(true);
    ipc
      .openStoreOffer(row.key, o.store, link)
      .catch((e) => setOpenError(problemOf(e)))
      .finally(() => setOpening(false));
  };

  return (
    <div className="fixed inset-0 z-50 flex items-center justify-center bg-black/60 p-6" onMouseDown={(e) => e.target === e.currentTarget && onClose()}>
      <div
        ref={dialog}
        tabIndex={-1}
        role="dialog"
        aria-modal="true"
        aria-labelledby="get-game-title"
        className="flex max-h-full w-full max-w-lg flex-col rounded-2xl border border-line bg-panel shadow-2xl outline-none"
      >
        <div className="flex items-start justify-between gap-4 border-b border-line/70 px-5 py-4">
          <div className="min-w-0">
            <h2 id="get-game-title" className="truncate font-display text-lg font-semibold text-ink">
              {row.name}
            </h2>
            <p className="mt-0.5 text-xs text-muted">{t("getgame.notInstalled")}</p>
          </div>
          <button ref={close} type="button" onClick={onClose} aria-label={t("games.close")} className="flex-none rounded p-1 text-muted hover:bg-raised hover:text-ink">
            <X className="h-4 w-4" aria-hidden />
          </button>
        </div>
        <div className="min-h-0 space-y-3 overflow-y-auto px-5 py-4">
          {error ? (
            <Problem>
              <p>{t("getgame.error.offers")}</p>
              <p>
                <Said msg={error} />
              </p>
            </Problem>
          ) : offers === null ? (
            <p className="flex items-center gap-2 text-sm text-muted">
              <LoaderCircle className="h-4 w-4 flex-none animate-spin" aria-hidden />
              {t("getgame.loading")}
            </p>
          ) : offers.offers.length === 0 ? (
            <p className="text-sm text-muted">{t("getgame.none")}</p>
          ) : (
            <>
              {openError && (
                <div role="alert" className="selectable rounded-xl border border-fault/40 bg-fault/10 px-3 py-2 text-sm text-ink">
                  <p>{t("getgame.error.open")}</p>
                  <p>
                    <Said msg={openError} />
                  </p>
                </div>
              )}
              <ul className="divide-y divide-line/60" aria-label={t("getgame.stores")}>
                {offers.offers.map((o) => (
                  <li key={o.store} className="flex items-center justify-between gap-4 py-2.5">
                    <div className="min-w-0">
                      <p className="text-sm text-ink">
                        {o.label}
                        {o.owned && <span className="ml-2 text-xs font-medium text-good">{t("getgame.owned")}</span>}
                      </p>
                      {!o.client && <p className="text-xs text-muted">{t("getgame.noClient", { store: o.label })}</p>}
                    </div>
                    <div className="flex flex-wrap justify-end gap-2">
                      {o.install !== null && (
                        <button type="button" className={smallButton} disabled={opening} onClick={() => open(o, "install")}>
                          {t("getgame.install")}
                        </button>
                      )}
                      {o.page !== null && (
                        <button type="button" className={smallButton} disabled={opening} onClick={() => open(o, "page")}>
                          {t(o.page.kind === "search" ? "getgame.search" : "getgame.page")}
                        </button>
                      )}
                    </div>
                  </li>
                ))}
              </ul>
              <p className="text-xs text-muted">
                {t("getgame.ownedNote")}
              </p>
              {offers.problems.map((p) => (
                <p key={JSON.stringify(p)} className="selectable text-xs text-muted">
                  <Said msg={p} />
                </p>
              ))}
            </>
          )}
        </div>
      </div>
    </div>
  );
}
