// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { describe, expect, it } from "vitest";
import { unlessSame } from "./same";

type Plays = { starting: string[]; failed: { key: string; message: string }[] };
type Status = { loaded: boolean } | null;

describe("unlessSame", () => {
  it("keeps the held answer when the new one says the same, and takes one that differs", () => {
    const held: Plays = { starting: ["unreal/Thief"], failed: [{ key: "a", message: "m" }] };
    const again: Plays = { starting: ["unreal/Thief"], failed: [{ key: "a", message: "m" }] };
    expect(unlessSame<Plays>(again)(held)).toBe(held);
    const other: Plays = { starting: [], failed: held.failed };
    expect(unlessSame<Plays>(other)(held)).toBe(other);
  });

  it("takes the first answer over nothing, and nothing over an answer", () => {
    const first: Status = { loaded: false };
    expect(unlessSame<Status>(first)(null)).toBe(first);
    expect(unlessSame<Status>(null)(first)).toBeNull();
    const none: string[] = [];
    expect(unlessSame<string[]>([])(none)).toBe(none);
  });
});
