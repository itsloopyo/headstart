#!/usr/bin/env bash
# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# Runs the ignored tests that load into a stand-in for Flatpak's sandbox and the Steam Linux
# Runtime's. They need bwrap, and a system that lets a user make user namespaces.
set -euo pipefail

bwrap=$(command -v bwrap) || { echo "test-sandbox: bwrap is not installed: sudo apt install bubblewrap" >&2; exit 1; }

# Ubuntu's AppArmor profile for /usr/bin/bwrap refuses a sandbox within a sandbox, so a copy runs.
copy=$PWD/target/test-sandbox
mkdir -p "$copy"
install -m755 "$bwrap" "$copy/bwrap"
export PATH="$copy:$PATH"
bwrap --unshare-user --bind / / true || {
    echo "test-sandbox: this system lets no user make user namespaces. On Ubuntu: sudo sysctl kernel.apparmor_restrict_unprivileged_userns=0" >&2
    exit 1
}

# By module, as the crate has other ignored tests. The count catches one that has moved.
wanted=$(grep -rhF 'pixi run test-sandbox"]' crates/headstart-core/src | wc -l)
said=$(cargo test -p headstart-core --lib -- --ignored inject::tests sandbox::tests | tee >(cat >&2))
if ! grep -q "^test result: ok. $wanted passed" <<<"$said"; then
    echo "test-sandbox: $wanted tests are marked for this task, and not just those ran" >&2
    exit 1
fi
