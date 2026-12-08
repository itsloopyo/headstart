// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>
    /// A camera drawn at a projection of its own over the world (a held weapon's), turned so the
    /// clean aim lands on it where the world's projection puts it: native/unity-il2cpp's
    /// WeaponView (unity_math.cpp), as cameraunlock-core's viewmodel WeaponTurn. A narrower
    /// projection magnifies the clean-to-drawn angle by the ratio of the half-angle tangents, so a
    /// gun drawn through it would slide that many times as far as the world on a head turn. Kept
    /// free of Unity for the tests.
    /// </summary>
    public static class WeaponView
    {
        // The aim's share of the view's forward below which it is too far off the view to turn onto.
        private const double MinForward = 0.05;

        /// <summary>
        /// Turns <paramref name="view"/>, a Unity world-to-camera matrix (row major, 16, the camera
        /// looking down -z), in place: in its frame the aim's two lateral parts are scaled by
        /// <paramref name="scaleX"/> and <paramref name="scaleY"/> (the world projection's m00 and
        /// m11 over the camera's own), and the view is turned by the shortest arc onto that. Roll is
        /// left. False, and the view as it was, when the aim is not in front of the view.
        /// </summary>
        public static bool Turn(float[] view, double aimX, double aimY, double aimZ, double scaleX, double scaleY)
        {
            double ax = view[0] * aimX + view[1] * aimY + view[2] * aimZ;
            double ay = view[4] * aimX + view[5] * aimY + view[6] * aimZ;
            double az = view[8] * aimX + view[9] * aimY + view[10] * aimZ;
            double la = Math.Sqrt(ax * ax + ay * ay + az * az);
            if (!(la > 0) || !(-az / la > MinForward)) return false;
            double bx = ax * scaleX, by = ay * scaleY, bz = az;
            double lb = Math.Sqrt(bx * bx + by * by + bz * bz);
            ax /= la;
            ay /= la;
            az /= la;
            bx /= lb;
            by /= lb;
            bz /= lb;
            // Rodrigues' rotation by the shortest arc from a to b: I + [v]x + [v]x^2 / (1 + a.b), v = a x b,
            // with [v]x^2 = v v' - |v|^2 I. Both point down -z, so a.b is above 0.
            double vx = ay * bz - az * by, vy = az * bx - ax * bz, vz = ax * by - ay * bx;
            double k = 1.0 / (1.0 + ax * bx + ay * by + az * bz);
            double vv = vx * vx + vy * vy + vz * vz;
            double t00 = 1 + k * (vx * vx - vv), t01 = -vz + k * vx * vy, t02 = vy + k * vx * vz;
            double t10 = vz + k * vy * vx, t11 = 1 + k * (vy * vy - vv), t12 = -vx + k * vy * vz;
            double t20 = -vy + k * vz * vx, t21 = vx + k * vz * vy, t22 = 1 + k * (vz * vz - vv);
            for (int c = 0; c < 4; c++)
            {
                double r0 = view[c], r1 = view[4 + c], r2 = view[8 + c];
                view[c] = (float)(t00 * r0 + t01 * r1 + t02 * r2);
                view[4 + c] = (float)(t10 * r0 + t11 * r1 + t12 * r2);
                view[8 + c] = (float)(t20 * r0 + t21 * r1 + t22 * r2);
            }
            return true;
        }
    }
}
