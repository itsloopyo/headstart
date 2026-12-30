// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>
    /// The arithmetic and decisions of [first_person], with no Unity in it so the test project compiles it.
    /// </summary>
    public static class FirstPersonTurn
    {
        /// <summary>
        /// Whether a change of camera leaves the view where it was: at the eye of the same item's
        /// character (Zeepkist's look-back and camera keys each switch to another camera of the
        /// soapbox). Nothing settles then, so first person is not held.
        /// </summary>
        public static bool KeepsEye(bool atEye, bool bodyOnItem, bool hasCamera, object before, object now) =>
            atEye && bodyOnItem && hasCamera && before != null && ReferenceEquals(before, now);

        /// <summary>
        /// The view's yaw one frame on: turned by the mouse at once and by the stick at its rate, right
        /// for a positive axis. Degrees, wrapped to [-180, 180).
        /// </summary>
        public static float Turn(float yaw, float mouse, double degreesPerUnit, float stick, double stickDegreesPerSecond, float deltaTime) =>
            Wrap(yaw + (float)(mouse * degreesPerUnit + stick * stickDegreesPerSecond * deltaTime));

        /// <summary>
        /// The view's pitch one frame on: turned as the yaw is, up for a positive axis, and stopped at
        /// <paramref name="limit"/> degrees above and below level.
        /// </summary>
        public static float Pitch(float pitch, float mouse, double degreesPerUnit, float stick, double stickDegreesPerSecond, float deltaTime, float limit) =>
            Math.Max(-limit, Math.Min(limit, pitch + (float)(mouse * degreesPerUnit + stick * stickDegreesPerSecond * deltaTime)));

        /// <summary>
        /// The move keys as a direction in the view, right and forward, of length 1 while any key moves
        /// it, as a stick pushed all the way; false when they cancel out or none is held.
        /// </summary>
        public static bool Keys(bool forward, bool back, bool left, bool right, out float across, out float along)
        {
            across = (right ? 1f : 0f) - (left ? 1f : 0f);
            along = (forward ? 1f : 0f) - (back ? 1f : 0f);
            if (across == 0f && along == 0f) return false;
            float length = (float)Math.Sqrt(across * across + along * along);
            across /= length;
            along /= length;
            return true;
        }

        /// <summary>
        /// How far a push is from straight ahead in the view, 0 to 180 degrees, from its parts to
        /// the view's right and along its forward.
        /// </summary>
        public static float OffAheadDeg(float across, float along) =>
            (float)(Math.Atan2(Math.Abs(across), along) * 180.0 / Math.PI);

        /// <summary>
        /// Whether a push counts as off straight ahead: past the line to begin with, and from then
        /// on until it is the margin inside the line. A negative push is no push.
        /// </summary>
        public static bool PushedPast(float offAheadDeg, double lineDeg, double marginDeg, bool was) =>
            offAheadDeg > (was ? Math.Max(0, lineDeg - marginDeg) : lineDeg);

        /// <summary>What a step of <paramref name="length"/> metres is multiplied by for a scaled hold:
        /// scale, shortened so the step covers at most maxSpeed * dt (maxSpeed above 0), but never to
        /// less than the game's own step.</summary>
        public static float StepFactor(float length, double scale, double maxSpeed, float dt)
        {
            if (maxSpeed <= 0 || length <= 0) return (float)scale;
            double cap = Math.Max(length, maxSpeed * dt);
            return (float)Math.Min(scale, cap / length);
        }

        /// <summary>The scale a scaled hold eases out by, <paramref name="elapsed"/> seconds into a fade of
        /// <paramref name="fade"/> seconds: scale at the start, 1 at the end and after.</summary>
        public static double FadedScale(double scale, double elapsed, double fade) =>
            elapsed >= fade ? 1 : scale + (1 - scale) * Math.Max(0, elapsed) / fade;

        /// <summary>Turns a step's part across <c>up</c> (a unit vector) to the push's direction across up,
        /// keeping that part's length and the step's part along up. A push with nothing across up
        /// leaves the step as it is.</summary>
        public static void LayAlong(ref float sx, ref float sy, ref float sz, float px, float py, float pz, float ux, float uy, float uz)
        {
            float rise = sx * ux + sy * uy + sz * uz;
            float ax = sx - ux * rise, ay = sy - uy * rise, az = sz - uz * rise;
            float lift = px * ux + py * uy + pz * uz;
            float wx = px - ux * lift, wy = py - uy * lift, wz = pz - uz * lift;
            float way = (float)Math.Sqrt(wx * wx + wy * wy + wz * wz);
            if (way < 1e-3f) return;
            float k = (float)Math.Sqrt(ax * ax + ay * ay + az * az) / way;
            sx = wx * k + ux * rise;
            sy = wy * k + uy * rise;
            sz = wz * k + uz * rise;
        }

        public static float Wrap(float degrees) => degrees - 360f * (float)Math.Floor((degrees + 180f) / 360f);
    }
}
