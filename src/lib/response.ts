// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { num, t, type Key } from "./i18n";
import type { Axis, ResponseSide, ResponseView } from "./ipc";

/** The Tracking response card's wording. The curves and every rule for changing one are
 * headshot-runtime's, reached through `ipc.webcamResponse` and `editResponse`. */

export const AXES: Axis[] = ["yaw", "pitch", "roll", "x", "y", "z"];

/** The sensitivity slider, over the range the settings take. */
export const SENSITIVITY = { min: 0.1, max: 5, step: 0.05 };

/** What the card calls each of headshot-runtime's presets, by the preset's id, and says of it. */
const PRESETS: Record<string, { label: Key; help: Key }> = {
  even: { label: "webcam.response.even", help: "webcam.response.preset.help.even" },
  cockpit: { label: "webcam.response.preset.cockpit", help: "webcam.response.preset.help.cockpit" },
  "look-behind": { label: "webcam.response.preset.look_behind", help: "webcam.response.preset.help.look_behind" },
};

function presetText(id: string) {
  const text = PRESETS[id];
  if (!text) throw new Error(`the response preset ${id} has no name on the card`);
  return text;
}

export const presetLabel = (id: string): string => t(presetText(id).label);

/** The line under the presets: what the one set does, or that the curves are the player's own. */
export const presetHelp = (id: string | null): string => t(id === null ? "webcam.response.preset.help.custom" : presetText(id).help);

export type SideName = "left" | "right" | "down" | "up" | "back" | "forward";

/**
 * Which way the head went when an axis reads below zero (`neg`) and above it (`pos`), as the
 * webcam sends them. Each comes from the code, not from OpenTrack's name for the axis:
 *
 * - yaw, a turn to the right above zero: headstart-core's freelook.rs ("Yaw right and pitch up
 *   are positive, as every backend reads the OpenTrack packet") and headshot's handheld.rs ("yaw
 *   positive turning right"). HeadView.tsx turns its head, which faces the viewer, to the head's
 *   own right for a yaw above zero.
 * - pitch and y, up above zero: HeadView.tsx turns the head up for a pitch above zero and moves
 *   it up for a y above zero; headstart-core's freelook.rs and cameraunlock-core's
 *   position_processor.h say the same.
 * - z, back above zero: headshot's tracker.rs sends the head's depth from the camera less the
 *   centre's, HeadView.tsx moves the head away for a z above zero, and cameraunlock-core holds
 *   "negative z is the forward lean" throughout.
 * - roll, the top of the head to its left above zero: headshot's handheld.rs ("roll the top of
 *   the head to its left").
 * - x, the head's left above zero: headshot's tracker.rs gives an x above zero to a face on the
 *   right of the camera's picture, which is not mirrored, and handheld.rs says the same.
 *   HeadView.tsx moves its head to that head's own left for an x above zero.
 */
export const SIDES: Record<Axis, Record<ResponseSide, SideName>> = {
  yaw: { neg: "left", pos: "right" },
  pitch: { neg: "down", pos: "up" },
  roll: { neg: "right", pos: "left" },
  x: { neg: "right", pos: "left" },
  y: { neg: "down", pos: "up" },
  z: { neg: "forward", pos: "back" },
};

const DRAWN_FIRST: SideName[] = ["left", "down", "back"];

/** The two sides in the order the graph and the pickers show them: left, down or back first. */
export function sidesInOrder(axis: Axis): [ResponseSide, ResponseSide] {
  return DRAWN_FIRST.includes(SIDES[axis].neg) ? ["neg", "pos"] : ["pos", "neg"];
}

/** Yaw, pitch and roll turn, in degrees; x, y and z move, in centimetres. */
export const turns = (axis: Axis): boolean => axis === "yaw" || axis === "pitch" || axis === "roll";

/** An amount of head or of what is sent, with its unit: whole degrees, or centimetres to a tenth. */
export const amount = (axis: Axis, v: number): string => (turns(axis) ? `${num(v, 0)}°` : t("webcam.response.cm", { value: num(Math.round(v * 10) / 10) }));

/** The amount and which way, by the sign `v` has on this axis. */
export const amountAt = (axis: Axis, v: number): string => t(`webcam.response.at.${SIDES[axis][v < 0 ? "neg" : "pos"]}`, { amount: amount(axis, Math.abs(v)) });

/** What is set on an axis, in plain words. */
export function sentence(axis: Axis, view: ResponseView): string {
  const how = turns(axis) ? "turn" : "move";
  const gain = num(view.sensitivity);
  const far = (side: ResponseSide) => {
    const outermost = view[side].handles.at(-1)!;
    return { head: amount(axis, outermost.x), game: amount(axis, outermost.y) };
  };
  if (view.linked) {
    return view.pos.even ? t(`webcam.response.says.even.${how}`, { gain }) : t(`webcam.response.says.curved.${how}`, { gain, ...far("pos") });
  }
  const said = (side: ResponseSide) => {
    const name = t(`webcam.response.side.${SIDES[axis][side]}`);
    return view[side].even ? t("webcam.response.says.side_even", { side: name }) : t("webcam.response.says.side", { side: name, ...far(side) });
  };
  const [first, second] = sidesInOrder(axis);
  const sides = t("text.sentences", { first: said(first), second: said(second) });
  return t("text.sentences", { first: t(`webcam.response.says.small.${how}`, { gain }), second: sides });
}
