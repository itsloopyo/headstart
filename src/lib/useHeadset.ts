// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { useEffect, useState } from "react";
import { problemOf, type Told } from "@/lib/i18n";
import { ipc, type HeadsetView } from "@/lib/ipc";
import { unlessSame } from "@/lib/same";

const HEADSET_EVERY_MS = 1000;

/** What the VR headset shows, once a second while `wanted`. */
export function useHeadset(wanted: boolean) {
  const [headset, setHeadset] = useState<HeadsetView | null>(null);
  const [error, setError] = useState<Told | null>(null);
  useEffect(() => {
    if (!wanted) return;
    let stopped = false;
    const tick = () =>
      ipc.headsetState().then(
        (h) => {
          if (stopped) return;
          setHeadset(unlessSame<HeadsetView | null>(h));
          setError(null);
        },
        (e) => !stopped && setError(problemOf(e)),
      );
    void tick();
    const id = setInterval(() => void tick(), HEADSET_EVERY_MS);
    return () => {
      stopped = true;
      clearInterval(id);
    };
  }, [wanted]);
  return { headset, error };
}
