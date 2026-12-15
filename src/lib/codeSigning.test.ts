// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo
// @vitest-environment node

// SSL.com bills for every signature, so nothing may be signed unless CODE_SIGNING is on.
import { spawnSync } from "node:child_process";
import { readdirSync, readFileSync } from "node:fs";
import { describe, expect, it } from "vitest";

const workflows = readdirSync(".github/workflows").map((name) => ({ name, text: readFileSync(`.github/workflows/${name}`, "utf8") }));

describe("code signing", () => {
  it("hands no workflow step the signing credentials while it is off", () => {
    const lines = workflows.flatMap(({ name, text }) => text.split(/\r?\n/).filter((l) => /^\s*ESIGNER_\w+:/.test(l)).map((l) => `${name}: ${l.trim()}`));
    expect(lines.length).toBeGreaterThan(0);
    expect(lines.filter((l) => !/: \$\{\{ vars\.CODE_SIGNING == 'on' && secrets\.ESIGNER_\w+ \|\| '' \}\}$/.test(l))).toEqual([]);
  });

  it.runIf(process.platform === "win32")("refuses to sign while it is off, with every credential there", () => {
    for (const value of [undefined, "", "off"]) {
      const env = { ...process.env, ESIGNER_USERNAME: "x", ESIGNER_PASSWORD: "x", ESIGNER_CREDENTIAL_ID: "x", ESIGNER_TOTP_SECRET: "x", CODE_SIGNING: value };
      const ran = spawnSync("powershell", ["-NoProfile", "-ExecutionPolicy", "Bypass", "-File", "scripts/sign-windows.ps1", "package.json"], { encoding: "utf8", env });
      expect(ran.status).not.toBe(0);
      expect(ran.stderr).toContain("Signing is off");
    }
  }, 60_000);

  it.runIf(process.platform === "win32")("takes no webcam pack signed up to v0.1.6, and keeps signed and unsigned ones apart", () => {
    const tag = (value: string) => {
      const ran = spawnSync("node", ["scripts/webcam-pack.mjs", "tag"], { encoding: "utf8", env: { ...process.env, CODE_SIGNING: value } });
      expect(ran.stderr).toBe("");
      return ran.stdout.trim();
    };
    const signedUpToV016 = ["webcam-windows-81a5ec898163f95f", "webcam-windows-94f9673fa1ec2aeb"];
    expect(tag("off")).toMatch(/^webcam-windows-[0-9a-f]{16}$/);
    expect(signedUpToV016).not.toContain(tag("off"));
    expect(tag("on")).not.toBe(tag("off"));
  }, 60_000);
});
