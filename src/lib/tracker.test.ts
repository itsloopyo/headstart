// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { describe, expect, it } from "vitest";
import type { PortError, ReceiverState, TrackerView } from "./ipc";
import { arrivalText, portErrorText, senderName, trackerLabel } from "./tracker";

describe("portErrorText", () => {
  type Kind = PortError["kind"];
  type Who = PortError["who"];
  const error = (kind: Kind, who: Who): PortError => ({
    port: 4242,
    kind,
    who,
    owner: who === "program" ? { pid: 812, exe: "opentrack.exe" } : who === "unnamed" ? { pid: 4, exe: null } : null,
    advice: kind === "other" ? "none" : who === "headstart" || (kind === "refused" && who === "unknown") ? "pick_another" : "close_or_change",
    detail: "os error",
  });
  const CLOSE_HERE = "Close it and press Try again, or change the port here and in your tracker.";
  const CLOSE = "Close it and press Try again on the Tracker page, or change the port there and in your tracker.";
  const NAMED = "opentrack.exe (PID 812) is using UDP port 4242.";
  const UNNAMED = "A program Windows won't name (PID 4) is using UDP port 4242.";
  const OWN = "HeadStart already has UDP port 4242 open for another of its own sockets.";
  it.each([
    ["in_use", "program", "here", `${NAMED} ${CLOSE_HERE}`],
    ["in_use", "program", "elsewhere", `${NAMED} ${CLOSE}`],
    ["in_use", "unnamed", "here", `${UNNAMED} ${CLOSE_HERE}`],
    ["in_use", "headstart", "here", `${OWN} Pick another port here.`],
    ["in_use", "unknown", "here", `Another program is using UDP port 4242, and Windows did not say which. ${CLOSE_HERE}`],
    ["refused", "program", "here", `${NAMED} ${CLOSE_HERE}`],
    ["refused", "unnamed", "elsewhere", `${UNNAMED} ${CLOSE}`],
    ["refused", "headstart", "elsewhere", `${OWN} Pick another port on the Tracker page.`],
    ["refused", "unknown", "elsewhere", "Windows refused UDP port 4242 (error 10013). Pick another port on the Tracker page."],
    ["in_use", "program", "warning", `${NAMED} Close it and press Try again. If you need it open, change "Listen on port" on the left, then set your tracker to the same port.`],
    ["refused", "unknown", "warning", 'Windows refused UDP port 4242 (error 10013). Change "Listen on port" on the left, then set your tracker to the same port.'],
    ["other", "unknown", "here", "UDP port 4242 could not be opened."],
  ] as const)("says %s by %s %s", (kind, who, where, text) => {
    expect(portErrorText(error(kind, who), where)).toBe(text);
  });

  it.each([
    ["in_use", "Port in use"],
    ["refused", "Port refused"],
    ["other", "Port failed"],
  ] as const)("labels a %s error %s", (kind, label) => {
    const tracker: TrackerView = { port: 4242, error: error(kind, "unknown"), stopped: false, for_page: false, idle: false, state: null, players: [], smoothing_error: null };
    expect(trackerLabel(tracker, false)).toBe(label);
  });
});

describe("arrivalText", () => {
  const state = (packets: number, source: string | null): ReceiverState => ({
    port: 4242,
    pose: null,
    packets,
    live: packets > 0,
    recenters: 0,
    short_datagrams: 0,
    source,
    forward_ports: [],
  });

  it("says nothing has arrived before the first packet", () => {
    expect(arrivalText(state(0, null), null)).toBe("Nothing has arrived yet.");
    expect(arrivalText(state(0, null), 0)).toBe("Nothing has arrived yet.");
  });

  it("names the sender before the page has counted twice, live or not", () => {
    expect(arrivalText(state(12, "192.168.1.40:50122"), null)).toBe("Receiving packets from 192.168.1.40.");
    expect(arrivalText({ ...state(12, "192.168.1.40:50122"), live: false }, null)).toBe(
      "Nothing is arriving now; the last packets came from 192.168.1.40.",
    );
  });

  it("gives the packets a second and names this PC", () => {
    expect(arrivalText(state(900, "192.168.1.40:50122"), 29.6)).toBe("Receiving 30 packets a second from 192.168.1.40.");
    expect(arrivalText(state(900, "127.0.0.1:60001"), 1.2)).toBe("Receiving 1 packet a second from 127.0.0.1 (this PC).");
    expect(arrivalText(state(900, "[::1]:60001"), 250)).toBe("Receiving 250 packets a second from ::1 (this PC).");
    expect(arrivalText(state(900, "[fe80::1]:60001"), 60)).toBe("Receiving 60 packets a second from fe80::1.");
  });

  it("says when packets stopped, with the last sender", () => {
    expect(arrivalText({ ...state(900, "192.168.1.40:50122"), live: false }, 0)).toBe("Nothing is arriving now; the last packets came from 192.168.1.40.");
    expect(arrivalText(state(900, "192.168.1.40:50122"), 0.2)).toBe("Receiving under 1 packet a second from 192.168.1.40.");
  });

  it("refuses packets with no sender and a sender with no port", () => {
    expect(() => arrivalText(state(3, null), 1)).toThrow("the tracker counted 3 packets with no sender");
    expect(() => senderName("192.168.1.40")).toThrow("no port");
  });
});
