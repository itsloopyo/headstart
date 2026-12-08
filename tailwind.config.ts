// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import type { Config } from "tailwindcss";
import { palette } from "./src/lib/palette";

const config: Config = {
  content: ["./index.html", "./src/**/*.{ts,tsx}"],
  theme: {
    extend: {
      colors: {
        base: palette.base,
        panel: palette.panel,
        raised: palette.raised,
        line: palette.line,
        ink: palette.ink,
        muted: palette.muted,
        action: palette.action,
        good: palette.good,
        caution: palette.caution,
        fault: palette.fault,
      },
      fontFamily: {
        sans: ["var(--font-quotes)", '"Segoe UI Variable Text"', '"Segoe UI"', "var(--font-script)", "system-ui", "sans-serif"],
        display: ["var(--font-quotes)", '"Segoe UI Variable Display"', '"Segoe UI"', "var(--font-script)", "system-ui", "sans-serif"],
      },
    },
  },
};

export default config;
