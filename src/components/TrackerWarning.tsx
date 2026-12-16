// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { useState } from "react";
import { problemOf, t } from "@/lib/i18n";
import { ipc, type PortError, type TrackerView } from "@/lib/ipc";
import { changeSetting } from "@/lib/settings";
import { portErrorText } from "@/lib/tracker";
import { Band } from "./Band";
import { primaryButton, secondaryButton } from "./buttons";
import type { Failure } from "./Failed";
import { firewallText, useFirewall } from "./Firewall";

/** Across the top of every page but the Tracker page, which says the same in its own place, from
 * the moment HeadStart opens: what would keep a tracker from reaching it, with the button that
 * puts it right. It goes by itself once the port is free or the firewall lets HeadStart through. */
export function TrackerWarning({
  tracker,
  shown,
  fed,
  quietPort,
  warnFirewall,
}: {
  tracker: TrackerView;
  /** The window is on screen. */
  shown: boolean;
  /** The webcam or a tracker has fed HeadStart since it opened, so this player's tracking works. */
  fed: boolean;
  /** Who has the port is not known to be in the player's way. */
  quietPort: boolean;
  /** The player has not turned the firewall warning off. */
  warnFirewall: boolean;
}) {
  if (tracker.stopped) return null;
  if (tracker.error) return quietPort ? null : <PortWarning error={tracker.error} />;
  return <FirewallWarning watch={shown && warnFirewall && !fed} port={tracker.port} />;
}

function PortWarning({ error }: { error: PortError }) {
  const [busy, setBusy] = useState(false);
  const [failed, setFailed] = useState<Failure | null>(null);
  const retry = async () => {
    setBusy(true);
    setFailed(null);
    try {
      await ipc.retryTracker();
    } catch (e) {
      setFailed({ lead: "tracker.retry_failed", why: problemOf(e) });
    } finally {
      setBusy(false);
    }
  };
  return (
    <Band
      tone="fault"
      error={failed}
      text={
        <>
          <p>{portErrorText(error, "warning")}</p>
          {error.kind === "other" && (
            <p lang="en" className="mt-0.5 text-xs text-muted">
              {error.detail}
            </p>
          )}
        </>
      }
    >
      <button type="button" disabled={busy} onClick={() => void retry()} className={primaryButton}>
        {t("tracker.retry")}
      </button>
    </Band>
  );
}

function FirewallWarning({ watch, port }: { watch: boolean; port: number }) {
  const { firewall, busy, error, allow } = useFirewall(watch, port, true);
  const [notSaved, setNotSaved] = useState<Failure | null>(null);
  if (firewall === null) return null;
  const never = () =>
    changeSetting({ kind: "set", setting: { key: "firewall_warning", value: false } }).catch((e) =>
      setNotSaved({ lead: "control.not_saved.setting", why: problemOf(e) }),
    );
  const letIn = () => {
    setNotSaved(null);
    void allow();
  };
  const fixable = firewall.state === "closed";
  return (
    <Band
      tone="caution"
      error={notSaved ?? (error === null ? null : { lead: "tracker.firewall.failed", why: error })}
      text={
        <>
          <p>{firewallText(firewall)}</p>
          {fixable && <p className="mt-0.5 text-xs text-muted">{t("tracker.firewall.asks")}</p>}
        </>
      }
    >
      {fixable && (
        <button type="button" disabled={busy} onClick={letIn} className={primaryButton}>
          {t("tracker.firewall.allow")}
        </button>
      )}
      <button type="button" disabled={busy} onClick={() => void never()} className={secondaryButton}>
        {t("tracker.firewall.never")}
      </button>
    </Band>
  );
}
