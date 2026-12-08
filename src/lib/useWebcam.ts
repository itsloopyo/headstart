// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { useEffect, useState } from "react";
import { problemOf, type Told } from "@/lib/i18n";
import { ipc, type WebcamView } from "@/lib/ipc";
import { unlessSame } from "@/lib/same";

const WEBCAM_EVERY_MS = 250;

/** The webcam's state four times a second while the window is on screen. */
export function useWebcam(shown: boolean) {
  const [webcam, setWebcam] = useState<WebcamView | null>(null);
  const [error, setError] = useState<Told | null>(null);
  useEffect(() => {
    if (!shown) return;
    let stopped = false;
    const tick = () =>
      ipc.webcamState().then(
        (w) => {
          if (stopped) return;
          setWebcam(unlessSame<WebcamView | null>(w));
          setError(null);
        },
        (e) => !stopped && setError(problemOf(e)),
      );
    void tick();
    const id = setInterval(() => void tick(), WEBCAM_EVERY_MS);
    return () => {
      stopped = true;
      clearInterval(id);
    };
  }, [shown]);
  return { webcam, setWebcam, error };
}
