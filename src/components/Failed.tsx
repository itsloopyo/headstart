// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { Said, t, type Key, type Told } from "@/lib/i18n";

/** Something Headstart could not do: the sentence that says so, and why. */
export interface Failure {
  lead: Key;
  args?: Record<string, string>;
  why: Told;
}

export function Failed({ lead, args, why }: Failure) {
  return (
    <>
      <span className="block">{t(lead, args)}</span>
      <span className="selectable mt-0.5 block">
        <Said msg={why} />
      </span>
    </>
  );
}
