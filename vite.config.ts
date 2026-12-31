// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

/// <reference types="vitest/config" />
import { defineConfig, normalizePath } from "vite";
import react from "@vitejs/plugin-react";
import path from "node:path";

export default defineConfig({
  plugins: [react()],
  resolve: {
    alias: { "@": path.resolve(__dirname, "./src") },
  },
  clearScreen: false,
  // Vite otherwise scans every .html in the tree, headshot-runtime's demo pages too.
  optimizeDeps: { entries: ["index.html"] },
  server: {
    port: 1440,
    strictPort: true,
    watch: { ignored: [normalizePath(path.resolve(__dirname, ".lab/**")), "**/.pixi/**", "**/src-tauri/**", "**/target/**", "**/native/**"] },
  },
  // The app loads its one bundle from disk, so splitting it buys nothing.
  build: { chunkSizeWarningLimit: 1200 },
  test: {
    include: ["src/**/*.test.{ts,tsx}"],
    setupFiles: ["src/testSetup.ts"],
  },
});
