// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

/**
 * A state update for an answer polled from the backend: the state it already holds when the
 * answer says the same, so a poll that found nothing new renders nothing. The answers are JSON
 * off the wire, so two that read the same as JSON are the same.
 */
export function unlessSame<T>(next: T): (current: T) => T {
  return (current) => (JSON.stringify(current) === JSON.stringify(next) ? current : next);
}
