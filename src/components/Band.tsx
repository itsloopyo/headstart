// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import type { ReactNode } from "react";
import { Failed, type Failure } from "./Failed";

/** A warning across the top of the window, on whatever page is open. */
export function Band({ tone, text, children, error }: { tone: "fault" | "caution"; text: ReactNode; children?: ReactNode; error: Failure | null }) {
  return (
    <div
      role="alert"
      className={`flex flex-none flex-wrap items-center gap-x-6 gap-y-3 border-b px-8 py-3 text-sm ${tone === "fault" ? "border-fault/50 bg-fault/15" : "border-caution/40 bg-caution/10"}`}
    >
      <div className="selectable min-w-[280px] flex-1 text-ink">{text}</div>
      {children && <div className="flex flex-none flex-wrap items-center gap-2">{children}</div>}
      {error && (
        <p className="selectable w-full text-fault">
          <Failed {...error} />
        </p>
      )}
    </div>
  );
}
