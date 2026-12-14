// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { execFileSync } from "node:child_process";

// SSL.com bills for every signature, so nothing is signed unless the repository variable
// CODE_SIGNING, which the release workflows hand on, is on.
export const signing = process.env.CODE_SIGNING === "on";

// Tauri signs what the installer carries as it makes it. What a pack carries instead is signed
// by a step of its own, and this is what stops one going out without.
export function requireSigned(files) {
  if (!signing) return;
  const script = "$env:PSModulePath = Join-Path $PSHOME 'Modules'; $bad = @($input | Where-Object { $_ } | Where-Object { (Get-AuthenticodeSignature -LiteralPath $_).Status -ne 'Valid' }); if ($bad) { [Console]::Error.WriteLine('not signed: ' + ($bad -join ', ')); exit 1 }";
  execFileSync("powershell", ["-NoProfile", "-Command", script], { input: files.join("\n"), stdio: ["pipe", "inherit", "inherit"] });
}
