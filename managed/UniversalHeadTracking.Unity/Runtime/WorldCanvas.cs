// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>The arithmetic of a crosshair on a world-space canvas (CanvasElement), kept free of Unity for the tests.</summary>
    public static class WorldCanvas
    {
        // The cosine between the line of sight and the plane's normal below which the canvas is
        // too near edge on to place anything: a small turn would throw the element across it.
        private const double Grazing = 1e-3;

        // Per thread, so a call each frame allocates nothing and the tests may run side by side.
        [ThreadStatic] private static double[] _inverse;
        [ThreadStatic] private static double[,] _work;

        /// <summary>
        /// The point on a plane that a camera draws at an NDC point (+-1 at the view's edges): the
        /// line through that point from the near plane (clip z -1) to the far one (z 1), met with the
        /// plane through <paramref name="planePoint"/> facing <paramref name="planeNormal"/>. False
        /// when the line runs (nearly) along the plane, meets it nearer than the near plane, or the
        /// matrix has no inverse.
        /// </summary>
        /// <param name="viewProjection">projection * view, row-major (m00, m01, ... m33).</param>
        /// <param name="hit">Three floats, written with the point.</param>
        public static bool PointAt(float[] viewProjection, float ndcX, float ndcY, float[] planePoint, float[] planeNormal, float[] hit)
        {
            double[] inverse = _inverse ?? (_inverse = new double[16]);
            if (!Invert(viewProjection, inverse)) return false;
            Unproject(inverse, ndcX, ndcY, -1.0, out double nx, out double ny, out double nz);
            Unproject(inverse, ndcX, ndcY, 1.0, out double fx, out double fy, out double fz);
            double dx = fx - nx, dy = fy - ny, dz = fz - nz;
            double along = dx * planeNormal[0] + dy * planeNormal[1] + dz * planeNormal[2];
            double length = Math.Sqrt(dx * dx + dy * dy + dz * dz);
            double normal = Math.Sqrt(planeNormal[0] * planeNormal[0] + planeNormal[1] * planeNormal[1] + planeNormal[2] * planeNormal[2]);
            if (Math.Abs(along) <= Grazing * length * normal) return false;
            double t = ((planePoint[0] - nx) * planeNormal[0] + (planePoint[1] - ny) * planeNormal[1] + (planePoint[2] - nz) * planeNormal[2]) / along;
            if (t < 0.0) return false;
            hit[0] = (float)(nx + dx * t);
            hit[1] = (float)(ny + dy * t);
            hit[2] = (float)(nz + dz * t);
            return true;
        }

        private static void Unproject(double[] m, double x, double y, double z, out double wx, out double wy, out double wz)
        {
            double w = m[12] * x + m[13] * y + m[14] * z + m[15];
            wx = (m[0] * x + m[1] * y + m[2] * z + m[3]) / w;
            wy = (m[4] * x + m[5] * y + m[6] * z + m[7]) / w;
            wz = (m[8] * x + m[9] * y + m[10] * z + m[11]) / w;
        }

        // Gauss-Jordan with partial pivoting; false for a singular matrix.
        private static bool Invert(float[] m, double[] inverse)
        {
            double[,] a = _work ?? (_work = new double[4, 8]);
            for (int r = 0; r < 4; r++)
                for (int c = 0; c < 4; c++)
                {
                    a[r, c] = m[r * 4 + c];
                    a[r, 4 + c] = r == c ? 1.0 : 0.0;
                }
            for (int col = 0; col < 4; col++)
            {
                int pivot = col;
                for (int r = col + 1; r < 4; r++)
                    if (Math.Abs(a[r, col]) > Math.Abs(a[pivot, col])) pivot = r;
                if (a[pivot, col] == 0.0) return false;
                for (int c = 0; c < 8; c++)
                {
                    double swap = a[col, c];
                    a[col, c] = a[pivot, c];
                    a[pivot, c] = swap;
                }
                double d = a[col, col];
                for (int c = 0; c < 8; c++) a[col, c] /= d;
                for (int r = 0; r < 4; r++)
                {
                    if (r == col) continue;
                    double f = a[r, col];
                    if (f == 0.0) continue;
                    for (int c = 0; c < 8; c++) a[r, c] -= f * a[col, c];
                }
            }
            for (int r = 0; r < 4; r++)
                for (int c = 0; c < 4; c++) inverse[r * 4 + c] = a[r, 4 + c];
            return true;
        }
    }
}
