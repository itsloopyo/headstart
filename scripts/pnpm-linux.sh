#!/usr/bin/env bash
# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# pnpm for Linux, which conda-forge builds only against other Node versions than pixi.toml's:
# the version CI pins (.github/workflows/build.yml), from npm, into .pixi/pnpm, which
# scripts/activate-linux.sh puts on PATH.
set -euo pipefail

version=10.17.0
prefix="$PIXI_PROJECT_ROOT/.pixi/pnpm"
if [[ "$("$prefix/bin/pnpm" --version 2>/dev/null)" == "$version" ]]; then exit 0; fi
npm install --global --prefix "$prefix" --no-fund --no-audit --loglevel=error "pnpm@$version"
