// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import type { ReactNode } from "react";

export function Card({
  icon,
  title,
  badge,
  badgeGood = false,
  children,
}: {
  icon: ReactNode;
  title: string;
  badge?: string;
  /** The badge reports a good state, so it is green rather than a muted label. */
  badgeGood?: boolean;
  children: ReactNode;
}) {
  return (
    <div className="space-y-3 rounded-xl border border-line/80 bg-panel/60 px-4 py-4">
      <h2 className="flex items-center gap-2 text-sm font-medium text-ink">
        <span className="text-muted">{icon}</span>
        {title}
        {badge && (
          <span className={`rounded-full px-2 py-px text-xs font-medium ${badgeGood ? "bg-good/15 text-good" : "bg-raised text-muted"}`}>{badge}</span>
        )}
      </h2>
      {children}
    </div>
  );
}
