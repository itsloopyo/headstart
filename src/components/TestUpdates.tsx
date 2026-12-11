// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { smallButton } from "./buttons";
import { Switch } from "./OptionControls";

/** The hidden switch that has Headstart update to pre-releases too. Only whoever releases Headstart
 * looks for it, so it is in English alone. */
export function TestUpdates({ on, busy, onChange, onCheck }: { on: boolean; busy: boolean; onChange: (on: boolean) => void; onCheck: () => void }) {
  return (
    <div className="flex items-center justify-between gap-3">
      <span id="test-updates-label" className="text-sm font-medium text-ink">
        Test updates
      </span>
      <div className="flex flex-none items-center gap-3">
        {on && (
          <button type="button" disabled={busy} onClick={onCheck} className={smallButton}>
            Check now
          </button>
        )}
        <Switch on={on} labelledBy="test-updates-label" onChange={onChange} />
      </div>
    </div>
  );
}
