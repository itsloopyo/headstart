# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# pixi's activation on Linux (pixi.toml): puts on PATH the pnpm get-pnpm installs, and
# rustup's ~/.cargo/bin, which a shell only has once it has read ~/.cargo/env.
export PATH="$PIXI_PROJECT_ROOT/.pixi/pnpm/bin:$PATH"
if [ -d "${CARGO_HOME:-$HOME/.cargo}/bin" ]; then
    case ":$PATH:" in
        *":${CARGO_HOME:-$HOME/.cargo}/bin:"*) ;;
        *) export PATH="$PATH:${CARGO_HOME:-$HOME/.cargo}/bin" ;;
    esac
fi
