// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// node check-vr-scene.mjs <folder>: whether the pictures scripted_headset kept of uht_java_vr_scene show the room of
// vr_scene.h, each square where the pose and the field of view that the headset was handed with the picture put it.

import { readFileSync } from "node:fs";
import { join } from "node:path";

const MARKERS = { red: [[0, 0, -3], [255, 0, 0]], green: [[-1, 0, -3], [0, 255, 0]], blue: [[1, 0, -3], [0, 0, 255]], yellow: [[0, 0.8, -3], [255, 255, 0]], cyan: [[0.5, -0.5, -1.5], [0, 255, 255]] };
const HALF = 0.06;
const MOST = 1.5;

function tga(path) {
  const file = readFileSync(path);
  const [width, height] = [file.readUInt16LE(12), file.readUInt16LE(14)];
  return { width, height, at: (x, y) => { const i = 18 + (y * width + x) * 4; return [file[i + 2], file[i + 1], file[i], file[i + 3]]; } };
}

const cross = (a, b) => [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]];
function turnedBack([x, y, z, w], v) {
  const u = [-x, -y, -z];
  const once = cross(u, v);
  const twice = cross(u, once);
  return v.map((c, i) => c + 2 * (w * once[i] + twice[i]));
}

function pixel(eye, point) {
  const [x, y, z] = turnedBack(eye.pose.turn, point.map((c, i) => c - eye.pose.at[i]));
  if (z > -0.05) return null;
  const [left, right, up, down] = eye.fov.map(Math.tan);
  return [((x / -z - left) / (right - left)) * eye.size[0], ((up - y / -z) / (up - down)) * eye.size[1]];
}

const near = (a, b) => a.slice(0, 3).every((c, i) => Math.abs(c - b[i]) <= 3);

const folder = process.argv[2];
let wrong = 0;
let checked = 0;
let poses = 0;
for (const pose of JSON.parse(readFileSync(join(folder, "handed.json"), "utf8")).filter((p) => p.left)) {
  poses++;
  for (const side of ["left", "right"]) {
    const eye = pose[side];
    const picture = tga(join(folder, `${pose.name}-${side}.tga`));
    for (const [name, [at, colour]] of Object.entries(MARKERS)) {
      const corners = [[-HALF, -HALF], [HALF, -HALF], [HALF, HALF], [-HALF, HALF]].map(([x, y]) => pixel(eye, [at[0] + x, at[1] + y, at[2]]));
      if (corners.some((c) => !c || c[0] < 0 || c[1] < 0 || c[0] >= eye.size[0] || c[1] >= eye.size[1])) continue;
      let [x, y, n] = [0, 0, 0];
      for (let j = 0; j < picture.height; j++)
        for (let i = 0; i < picture.width; i++)
          if (near(picture.at(i, j), colour)) [x, y, n] = [x + i + 0.5, y + j + 0.5, n + 1];
      // The middle of a square seen at an angle is not that of its corners, so it is found as the picture's is.
      const area = corners.map((c, i) => { const d = corners[(i + 1) % 4]; return c[0] * d[1] - d[0] * c[1]; });
      const sum = area.reduce((a, b) => a + b);
      const want = [0, 1].map((k) => corners.reduce((s, c, i) => s + (c[k] + corners[(i + 1) % 4][k]) * area[i], 0) / (3 * sum));
      const off = n ? Math.hypot(x / n - want[0], y / n - want[1]) : Infinity;
      checked++;
      if (off > MOST) {
        wrong++;
        console.log(`${pose.name}, ${side} eye: the ${name} square is ${n ? `${off.toFixed(1)} pixels off` : "not there"}`);
      }
    }
  }
  const hud = tga(join(folder, `${pose.name}-hud.tga`));
  checked++;
  if (!near(hud.at(1152, 648), [255, 128, 0]) || hud.at(320, 540)[3] !== 0) {
    wrong++;
    console.log(`${pose.name}: the HUD is another`);
  }
}
console.log(`${checked} checked, ${wrong} wrong`);
// Some of the ten squares are outside the picture where the head is turned far, and few of them on the whole.
if (!poses || checked < poses * 6 || wrong) process.exit(1);
