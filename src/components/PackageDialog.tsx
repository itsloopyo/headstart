// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { useRef, useState } from "react";
import { X } from "lucide-react";
import { problemOf, Said, t, type Told } from "@/lib/i18n";
import { ipc, type PackageView } from "@/lib/ipc";
import type { CatalogRow } from "@/lib/catalog";
import { secondaryButton } from "./buttons";
import { Problem, Switch } from "./OptionControls";
import { PackageSettings } from "./PackageSettings";
import { useDialogFocus } from "./useDialogFocus";

/** A game whose head tracking is a package, from its tile: what of the package is on this PC,
 * a button that deletes it, whether it takes pre-releases, and the settings it lists for itself. `pkg` is null while Headstart has not read its packages. */
export function PackageDialog({
  row,
  pkg,
  onAsked,
  onClose,
}: {
  row: CatalogRow;
  pkg: PackageView | null;
  /** Something was asked of Headstart: the packages are read again once it is answered. */
  onAsked: (asked: Promise<unknown>) => void;
  onClose: () => void;
}) {
  const [deleting, setDeleting] = useState(false);
  const [deleted, setDeleted] = useState(false);
  const [error, setError] = useState<Told | null>(null);
  const dialog = useRef<HTMLDivElement>(null);
  const close = useRef<HTMLButtonElement>(null);
  useDialogFocus(dialog, close, null, onClose);

  const remove = (p: PackageView) => {
    setError(null);
    setDeleted(false);
    setDeleting(true);
    const asked = ipc.deletePackage(p.id, p.dev);
    onAsked(asked);
    asked.then(
      () => setDeleted(true),
      (e) => setError(problemOf(e)),
    ).finally(() => setDeleting(false));
  };
  const status = (p: PackageView) => {
    const name = p.dev ? t("package.devName", { package: p.name }) : p.name;
    if (p.downloading) return t("package.status.downloading", { package: name });
    if (p.error !== null) return t("package.status.failed", { package: name });
    if (p.here !== null) return t("package.status.here", { package: name, version: p.here });
    return t(deleted ? "package.status.deleted" : "package.status.notHere", { package: name });
  };

  return (
    <div className="fixed inset-0 z-50 flex items-center justify-center bg-black/60 p-6" onMouseDown={(e) => e.target === e.currentTarget && onClose()}>
      <div
        ref={dialog}
        tabIndex={-1}
        role="dialog"
        aria-modal="true"
        aria-labelledby="package-title"
        className="flex max-h-full w-full max-w-2xl flex-col rounded-2xl border border-line bg-panel shadow-2xl outline-none"
      >
        <div className="flex items-start justify-between gap-4 border-b border-line/70 px-5 py-4">
          <h2 id="package-title" className="truncate font-display text-lg font-semibold text-ink">
            {row.name}
          </h2>
          <button ref={close} type="button" onClick={onClose} aria-label={t("games.close")} className="flex-none rounded p-1 text-muted hover:bg-raised hover:text-ink">
            <X className="h-4 w-4" aria-hidden />
          </button>
        </div>
        {pkg === null ? (
          <p className="px-5 py-4 text-sm text-muted">{t("package.unknown")}</p>
        ) : (
          <div className="min-h-0 space-y-3 overflow-y-auto px-5 py-4">
            <div className="flex items-start justify-between gap-3">
              <div className="min-w-0">
                <div className="text-sm font-medium text-ink">{t("package.title")}</div>
                <div id="package-help" className="text-xs text-muted" role="status">
                  <p>{status(pkg)}</p>
                  {!pkg.downloading && pkg.error !== null && (
                    <p className="selectable mt-0.5">
                      <Said msg={pkg.error} />
                    </p>
                  )}
                </div>
              </div>
              <button type="button" disabled={(pkg.here === null && pkg.error === null) || deleting || pkg.downloading !== null} onClick={() => remove(pkg)} aria-describedby="package-help" className={`flex-none ${secondaryButton}`}>
                {t("package.delete")}
              </button>
            </div>
            {error && (
              <Problem>
                <p>{t("package.delete.error")}</p>
                <p>
                  <Said msg={error} />
                </p>
              </Problem>
            )}
            {!pkg.dev && <Prereleases pkg={pkg} onAsked={onAsked} />}
            {pkg.here !== null && <PackageSettings pkg={pkg} />}
          </div>
        )}
      </div>
    </div>
  );
}

/** Whether the package takes its pre-releases, and the one that is out. */
function Prereleases({ pkg, onAsked }: { pkg: PackageView; onAsked: (asked: Promise<unknown>) => void }) {
  const [changing, setChanging] = useState(false);
  const [error, setError] = useState<Told | null>(null);
  const change = (on: boolean) => {
    setError(null);
    setChanging(true);
    const asked = ipc.followPrereleases(pkg.id, on);
    onAsked(asked);
    asked.catch((e) => setError(problemOf(e))).finally(() => setChanging(false));
  };
  return (
    <>
      <div className="flex items-start justify-between gap-3">
        <div className="min-w-0">
          <div id="prereleases-label" className="text-sm font-medium text-ink">
            {t("package.prerelease.label")}
          </div>
          <div id="prereleases-help" className="text-xs text-muted">
            <p>{t("package.prerelease.help")}</p>
            <p className="mt-0.5">{pkg.prerelease === null ? t("package.prerelease.none") : t("package.prerelease.out", { version: pkg.prerelease })}</p>
          </div>
        </div>
        <Switch on={pkg.prereleases} disabled={changing || pkg.downloading !== null} labelledBy="prereleases-label" describedBy="prereleases-help" onChange={change} />
      </div>
      {error && (
        <Problem>
          <p>{t("package.prerelease.error")}</p>
          <p>
            <Said msg={error} />
          </p>
        </Problem>
      )}
    </>
  );
}
