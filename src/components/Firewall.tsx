// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { useEffect, useRef, useState } from "react";
import { problemOf, t, type Told } from "@/lib/i18n";
import { ipc, type FirewallState, type TrackerView } from "@/lib/ipc";
import { useWindowShown } from "@/lib/windowShown";
import { primaryButton } from "./buttons";
import { Failed } from "./Failed";

/** How often Windows Firewall is looked at again: the player may be changing it themselves. */
const LOOK_EVERY_MS = 6000;

type InTheWay = Exclude<FirewallState, { state: "open" }>;

export interface FirewallWatch {
  /** What is in a tracker's way; null when nothing is, or before the first look. */
  firewall: InTheWay | null;
  busy: boolean;
  error: Told | null;
  allow: () => Promise<void>;
}

/** What Windows Firewall has against a tracker on another device, while `watch`. `atOnce` looks
 * straight away and stops once nothing is in the way; without it the first look waits, so a
 * tracker has time to arrive, and the looks go on. */
export function useFirewall(watch: boolean, port: number, atOnce: boolean): FirewallWatch {
  const [firewall, setFirewall] = useState<FirewallState | null>(null);
  const [busy, setBusy] = useState(false);
  const [error, setError] = useState<Told | null>(null);
  // Counts up so that an answer asked for before a newer question is dropped.
  const asked = useRef(0);

  // A rule can be for some ports only, so another port is another question.
  useEffect(() => {
    setFirewall(null);
    setError(null);
  }, [watch, port]);

  const settled = atOnce && firewall?.state === "open";
  useEffect(() => {
    if (!watch || busy || settled) return;
    const look = () => {
      const mine = ++asked.current;
      ipc.firewallState().then(
        (state) => mine === asked.current && setFirewall(state),
        // HeadStart has not started, which the page says where it asks for the port.
        () => mine === asked.current && setFirewall(null),
      );
    };
    if (atOnce) look();
    const id = setInterval(look, LOOK_EVERY_MS);
    return () => {
      clearInterval(id);
      asked.current++;
    };
  }, [watch, busy, settled, atOnce, port]);

  const allow = async () => {
    setBusy(true);
    setError(null);
    try {
      setFirewall(await ipc.allowThroughFirewall());
    } catch (e) {
      setError(problemOf(e));
    } finally {
      setBusy(false);
    }
  };

  return { firewall: !watch || firewall?.state === "open" ? null : firewall, busy, error, allow };
}

export const firewallText = (firewall: InTheWay): string =>
  firewall.state === "rule" ? t("tracker.firewall.rule", { rule: firewall.name }) : t(`tracker.firewall.${firewall.state}`);

/** The Tracker page's firewall notice, while nothing arrives. */
export function Firewall({ tracker }: { tracker: TrackerView }) {
  const { shown } = useWindowShown();
  const { firewall, busy, error, allow } = useFirewall(shown && tracker.state !== null && !tracker.state.live, tracker.port, false);
  if (firewall === null) return null;
  return (
    <div role="status" className="max-w-3xl space-y-2 rounded-xl border border-caution/40 bg-caution/10 px-4 py-3 text-sm text-ink">
      <p className="selectable">{firewallText(firewall)}</p>
      {firewall.state === "closed" && (
        <div className="flex flex-wrap items-center gap-x-3 gap-y-2">
          <button type="button" disabled={busy} onClick={() => void allow()} className={primaryButton}>
            {t("tracker.firewall.allow")}
          </button>
          <span className="text-xs text-muted">{t("tracker.firewall.asks")}</span>
        </div>
      )}
      {error && (
        <p role="alert" className="selectable text-fault">
          <Failed lead="tracker.firewall.failed" why={error} />
        </p>
      )}
    </div>
  );
}
