#!/bin/sh
# SPDX-License-Identifier: LicenseRef-Headstart
# Copyright (c) 2026 itsloopyo

# The .deb's prerm ("remove" or "upgrade") and the .rpm's %preun (the number of versions left).
# Takes HeadStart Camera out with the last HeadStart. A camera that cannot be taken out must not
# keep the package from going: what went wrong is on the terminal.
case "$1" in
remove | 0) /usr/lib/Headstart/bin/headstart-cli camera-remove || true ;;
esac
