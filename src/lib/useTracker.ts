// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { useCallback, useEffect, useMemo, useState } from "react";
import { ipc, type TrackerView } from "@/lib/ipc";
import { PoseFeed } from "@/lib/pose";
import { changeSetting } from "@/lib/settings";

const TRACKER_EVERY_MS = 33;
/** How often a tracker is looked for while none is sending. */
const QUIET_EVERY_MS = 250;

/** The tracker's state while the window is on screen, 30 times a second while a tracker is sending
 * and 4 while none is; nothing while the window is in the tray or minimised. */
export function useTracker(shown: boolean) {
  const [tracker, setTracker] = useState<TrackerView | null>(null);
  const pose = useMemo(() => new PoseFeed(), []);
  const live = !!tracker && (!!tracker.state?.live || tracker.players.some((p) => p.live));
  useEffect(() => {
    if (!shown) return;
    let stopped = false;
    const tick = async () => {
      const t = await ipc.trackerState();
      if (stopped) return;
      pose.set(t.state?.pose ?? null);
      setTracker(t);
    };
    void tick();
    const id = setInterval(() => void tick(), live ? TRACKER_EVERY_MS : QUIET_EVERY_MS);
    return () => {
      stopped = true;
      clearInterval(id);
    };
  }, [shown, live, pose]);
  const setPort = useCallback(async (port: number) => {
    await changeSetting({ kind: "set", setting: { key: "tracker_port", value: port } });
    setTracker(await ipc.trackerState());
  }, []);
  const resetPort = useCallback(async () => {
    await changeSetting({ kind: "reset", key: { key: "tracker_port" } });
    setTracker(await ipc.trackerState());
  }, []);
  const setTracking = useCallback(async (on: boolean) => setTracker(await ipc.setTracking(on)), []);
  return { tracker, pose, setPort, resetPort, setTracking };
}
