// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using UniversalHeadTracking.Unity.Runtime;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    public class WorldCanvasTests
    {
        [Theory]
        [InlineData(16f / 9f)]
        [InlineData(21f / 9f)]
        [InlineData(32f / 9f)]
        public void On_a_hud_cameras_canvas_the_crosshair_moves_half_the_canvas_per_ndc_unit(float aspect)
        {
            // A HUD camera drawing a canvas that fills its view (orthographic, half height 1, the
            // canvas 5 m out facing it): the move from the view's centre to an aim point is the
            // NDC point times half the canvas, which is what the per-game mod moved it by.
            float[] hud = Mul(Ortho(aspect, 1f, 0.3f, 100f), View(0f, 0f));
            float[] centre = Hit(hud, 0f, 0f, new[] { 0f, 0f, 5f }, new[] { 0f, 0f, 1f });
            float[] aim = Hit(hud, 0.5f, -0.25f, new[] { 0f, 0f, 5f }, new[] { 0f, 0f, 1f });
            Assert.Equal(0.5f * aspect, aim[0] - centre[0], 4);
            Assert.Equal(-0.25f, aim[1] - centre[1], 4);
            Assert.Equal(5f, aim[2], 4);
        }

        [Theory]
        [InlineData(16f / 9f, 25f, 0f, 0f, 0f)]
        [InlineData(16f / 9f, -25f, 0f, 0f, 0f)]
        [InlineData(16f / 9f, 0f, 15f, 0f, 0f)]
        [InlineData(21f / 9f, 25f, 15f, 0f, 0f)]
        [InlineData(32f / 9f, -25f, 15f, 0f, 0f)]
        [InlineData(16f / 9f, 25f, 0f, 0.3f, -0.1f)]
        [InlineData(32f / 9f, -25f, 15f, -0.2f, 0.15f)]
        public void The_moved_crosshair_is_drawn_over_the_clean_aim_in_the_tracked_picture(float aspect, float yaw, float pitch, float gameX, float gameY)
        {
            // The player's camera turned by the head draws the clean aim's point (8 m straight
            // ahead) at some NDC point. The game lays its crosshair out at the HUD view's centre,
            // plus a move of its own (gameX, gameY on the canvas: a grab cursor). Moved by what
            // the HUD camera shows between its centre and that NDC point, the crosshair is drawn
            // there, carrying the game's own move with it.
            float[] tracked = Mul(Perspective(60f, aspect, 0.1f, 500f), View(yaw, pitch));
            float[] aim = Project(tracked, new[] { 0f, 0f, 8f });
            float[] hud = Mul(Ortho(aspect, 1f, 0.3f, 100f), View(0f, 0f));
            float[] canvas = { 0f, 0f, 5f }, facing = { 0f, 0f, 1f };
            float[] from = Hit(hud, 0f, 0f, canvas, facing);
            float[] to = Hit(hud, aim[0], aim[1], canvas, facing);
            float[] placed = { gameX + to[0] - from[0], gameY + to[1] - from[1], 5f };
            float[] drawn = Project(hud, placed);
            float[] gameOwn = Project(hud, new[] { gameX, gameY, 5f });
            Assert.Equal(aim[0] + gameOwn[0], drawn[0], 4);
            Assert.Equal(aim[1] + gameOwn[1], drawn[1], 4);
        }

        [Fact]
        public void On_a_canvas_the_player_camera_draws_in_the_world_the_crosshair_lies_on_the_line_to_the_aim()
        {
            // A world-space canvas 2 m ahead of the clean eye, drawn by the player's camera turned
            // 25 degrees and leaned 10 cm right by the head: the crosshair goes where the line
            // from the tracked eye to the aim point (10 m ahead) crosses the canvas, so it covers
            // that point.
            float[] tracked = Mul(Perspective(70f, 16f / 9f, 0.1f, 500f), View(25f, 0f, 0.1f));
            float[] ndc = Project(tracked, new[] { 0f, 0f, 10f });
            float[] onCanvas = Hit(tracked, ndc[0], ndc[1], new[] { 0f, 0f, 2f }, new[] { 0f, 0f, 1f });
            Assert.Equal(2f, onCanvas[2], 4);
            Assert.Equal(0.08f, onCanvas[0], 4);
            Assert.Equal(0f, onCanvas[1], 4);
        }

        [Fact]
        public void A_point_seen_through_a_turned_and_moved_camera_is_found_on_its_canvas()
        {
            // Near 1 cm and far 10 km, the camera 1 km from the origin, turned 30 and pitched -10:
            // the point a canvas half a metre out shows at an NDC point is the one drawn there.
            float[] view = View(30f, -10f, 1000f);
            float[] vp = Mul(Perspective(60f, 16f / 9f, 0.01f, 10000f), view);
            float[] target = Mul4(Inverse(view), new[] { 0.1f, -0.05f, -0.5f, 1f });
            float[] ndc = Project(vp, target);
            float[] facing = Mul4(Inverse(view), new[] { 0f, 0f, 1f, 0f });
            float[] hit = Hit(vp, ndc[0], ndc[1], new[] { target[0], target[1], target[2] }, new[] { facing[0], facing[1], facing[2] });
            Assert.Equal(target[0], hit[0], 3);
            Assert.Equal(target[1], hit[1], 3);
            Assert.Equal(target[2], hit[2], 3);
        }

        [Fact]
        public void A_canvas_seen_edge_on_places_nothing()
        {
            float[] vp = Mul(Perspective(60f, 16f / 9f, 0.1f, 500f), View(0f, 0f));
            Assert.False(WorldCanvas.PointAt(vp, 0f, 0f, new[] { 1f, 0f, 5f }, new[] { 1f, 0f, 0f }, new float[3]));
        }

        [Fact]
        public void A_canvas_seen_nearly_edge_on_places_nothing()
        {
            // The line of sight meets the plane's normal at a cosine of 5e-4, under the 1e-3 floor.
            float[] vp = Mul(Perspective(60f, 16f / 9f, 0.1f, 500f), View(0f, 0f));
            Assert.False(WorldCanvas.PointAt(vp, 0f, 0f, new[] { 0f, 0f, 5f }, new[] { 1f, 0f, 5e-4f }, new float[3]));
            Assert.True(WorldCanvas.PointAt(vp, 0f, 0f, new[] { 0f, 0f, 5f }, new[] { 1f, 0f, 2e-3f }, new float[3]));
        }

        [Fact]
        public void A_canvas_behind_the_camera_places_nothing()
        {
            float[] vp = Mul(Perspective(60f, 16f / 9f, 0.1f, 500f), View(0f, 0f));
            Assert.False(WorldCanvas.PointAt(vp, 0f, 0f, new[] { 0f, 0f, -5f }, new[] { 0f, 0f, 1f }, new float[3]));
        }

        [Fact]
        public void A_matrix_with_no_inverse_places_nothing()
        {
            Assert.False(WorldCanvas.PointAt(new float[16], 0f, 0f, new[] { 0f, 0f, 5f }, new[] { 0f, 0f, 1f }, new float[3]));
        }

        private static float[] Hit(float[] viewProjection, float x, float y, float[] point, float[] normal)
        {
            float[] hit = new float[3];
            Assert.True(WorldCanvas.PointAt(viewProjection, x, y, point, normal, hit));
            return hit;
        }

        // Unity's conventions: row-major here, column vectors, clip z -1 to 1, the camera looking
        // down +z in the world and -z in view space.
        private static float[] Perspective(float fovY, float aspect, float near, float far)
        {
            float f = 1f / (float)Math.Tan(fovY * Math.PI / 360.0);
            return new[]
            {
                f / aspect, 0f, 0f, 0f,
                0f, f, 0f, 0f,
                0f, 0f, (far + near) / (near - far), 2f * far * near / (near - far),
                0f, 0f, -1f, 0f,
            };
        }

        private static float[] Ortho(float aspect, float halfHeight, float near, float far)
        {
            float halfWidth = halfHeight * aspect;
            return new[]
            {
                1f / halfWidth, 0f, 0f, 0f,
                0f, 1f / halfHeight, 0f, 0f,
                0f, 0f, -2f / (far - near), -(far + near) / (far - near),
                0f, 0f, 0f, 1f,
            };
        }

        // The view matrix of a camera at (x, 0, 0) turned right by yaw and up by pitch.
        private static float[] View(float yaw, float pitch, float x = 0f)
        {
            double y = yaw * Math.PI / 180.0, p = pitch * Math.PI / 180.0;
            float cy = (float)Math.Cos(y), sy = (float)Math.Sin(y), cp = (float)Math.Cos(p), sp = (float)Math.Sin(p);
            // Camera to world: yaw about +y, then pitch up (about -x).
            float[] toWorld =
            {
                cy, -sy * sp, sy * cp, x,
                0f, cp, sp, 0f,
                -sy, -cy * sp, cy * cp, 0f,
                0f, 0f, 0f, 1f,
            };
            float[] flip = { 1f, 0f, 0f, 0f, 0f, 1f, 0f, 0f, 0f, 0f, -1f, 0f, 0f, 0f, 0f, 1f };
            return Mul(flip, Inverse(toWorld));
        }

        private static float[] Project(float[] m, float[] p)
        {
            float[] c = new float[4];
            for (int r = 0; r < 4; r++) c[r] = m[r * 4] * p[0] + m[r * 4 + 1] * p[1] + m[r * 4 + 2] * p[2] + m[r * 4 + 3];
            Assert.True(c[3] > 0f);
            return new[] { c[0] / c[3], c[1] / c[3] };
        }

        private static float[] Mul4(float[] m, float[] v)
        {
            float[] r = new float[4];
            for (int i = 0; i < 4; i++) r[i] = m[i * 4] * v[0] + m[i * 4 + 1] * v[1] + m[i * 4 + 2] * v[2] + m[i * 4 + 3] * v[3];
            return r;
        }

        private static float[] Mul(float[] a, float[] b)
        {
            float[] m = new float[16];
            for (int r = 0; r < 4; r++)
                for (int c = 0; c < 4; c++)
                    for (int k = 0; k < 4; k++) m[r * 4 + c] += a[r * 4 + k] * b[k * 4 + c];
            return m;
        }

        private static float[] Inverse(float[] m)
        {
            double[,] a = new double[4, 8];
            for (int r = 0; r < 4; r++)
            {
                for (int c = 0; c < 4; c++) a[r, c] = m[r * 4 + c];
                a[r, 4 + r] = 1.0;
            }
            for (int col = 0; col < 4; col++)
            {
                int pivot = col;
                for (int r = col + 1; r < 4; r++)
                    if (Math.Abs(a[r, col]) > Math.Abs(a[pivot, col])) pivot = r;
                for (int c = 0; c < 8; c++)
                {
                    double t = a[col, c];
                    a[col, c] = a[pivot, c];
                    a[pivot, c] = t;
                }
                double d = a[col, col];
                for (int c = 0; c < 8; c++) a[col, c] /= d;
                for (int r = 0; r < 4; r++)
                {
                    if (r == col) continue;
                    double f = a[r, col];
                    for (int c = 0; c < 8; c++) a[r, c] -= f * a[col, c];
                }
            }
            float[] inv = new float[16];
            for (int r = 0; r < 4; r++)
                for (int c = 0; c < 4; c++) inv[r * 4 + c] = (float)a[r, 4 + c];
            return inv;
        }
    }
}
