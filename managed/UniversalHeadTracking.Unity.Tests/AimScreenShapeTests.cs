// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using UniversalHeadTracking.Unity.Runtime;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    /// <summary>
    /// The crosshair on a uGUI canvas and the held weapon's camera at 16:9, 21:9 and 32:9, each
    /// checked against a pinhole camera worked out here in pixels: a direction (x, y, z) in the
    /// drawn view lands f * x / z pixels from the middle of the camera's own pixels, f being half
    /// its height in pixels over tan(vfov / 2).
    /// </summary>
    public class AimScreenShapeTests
    {
        private const double WorldVFov = 70;
        private const double Tolerance = 0.5;

        public static readonly int[][] Screens = { new[] { 1920, 1080 }, new[] { 3440, 1440 }, new[] { 5120, 1440 } };

        // A head turn of 25 degrees right and 10 up: the clean aim (straight ahead before the turn)
        // in the drawn view, x right, y up, z forward.
        private static void AimInDrawnView(out double x, out double y, out double z)
        {
            Turned(25, 10, out double[] r);
            // The drawn view's camera-to-world is r and the aim is world forward, so in the view it is r' * (0, 0, 1).
            x = r[6];
            y = r[7];
            z = r[8];
        }

        // Camera-to-world rotation (row major, 3x3) of a camera yawed right then pitched up, in
        // Unity's frame (x right, y up, z forward).
        private static void Turned(double yawDeg, double pitchDeg, out double[] r)
        {
            double y = yawDeg * Math.PI / 180, p = pitchDeg * Math.PI / 180;
            double cy = Math.Cos(y), sy = Math.Sin(y), cp = Math.Cos(p), sp = Math.Sin(p);
            // Ry(yaw) * Rx(-pitch): pitch up turns forward towards +y.
            r = new[]
            {
                cy, -sy * sp, sy * cp,
                0, cp, sp,
                -sy, -cy * sp, cy * cp,
            };
        }

        private static double Tan(double fovDeg) => Math.Tan(fovDeg * Math.PI / 360);

        // The scale factor Unity's CanvasScaler gives an overlay canvas (CanvasScaler.HandleScaleWithScreenSize
        // and HandleConstantPixelSize, as Unity's manual gives them), reference 1920x1080.
        public static IEnumerable<object[]> Scalers()
        {
            foreach (int[] s in Screens)
            {
                foreach (string mode in new[] { "match 0", "match 0.5", "match 1", "constant", "expand", "shrink" })
                    yield return new object[] { s[0], s[1], mode };
            }
        }

        private static double ScaleFactor(string mode, int w, int h)
        {
            const double refW = 1920, refH = 1080;
            switch (mode)
            {
                case "constant": return 1.25;
                case "expand": return Math.Min(w / refW, h / refH);
                case "shrink": return Math.Max(w / refW, h / refH);
            }
            double match = double.Parse(mode.Substring(6), System.Globalization.CultureInfo.InvariantCulture);
            double logW = Math.Log(w / refW, 2), logH = Math.Log(h / refH, 2);
            return Math.Pow(2, logW + (logH - logW) * match);
        }

        // Where the host moves a crosshair that is a child of `parentScale` under an overlay canvas
        // scaled `scale`, in screen pixels from where the game draws it.
        private static void HostMove(double ndcX, double ndcY, double camW, double camH, double texW, double texH, int screenW, int screenH, double scale,
            double parentScale, out double px, out double py)
        {
            float canvasW = (float)(screenW / scale), canvasH = (float)(screenH / scale);
            Assert.True(ScreenOffset.CameraShare((float)camW, (float)camH, (float)texW, (float)texH, false, canvasW, canvasH, (float)scale,
                out float shareX, out float shareY));
            Assert.True(ScreenOffset.OnCanvas((float)(ndcX * shareX), (float)(ndcY * shareY), canvasW, canvasH, (float)scale, (float)scale,
                (float)parentScale, (float)parentScale, out float x, out float y));
            px = x * parentScale;
            py = y * parentScale;
        }

        // The NDC the aim's projection gives a direction in a camera camW x camH pixels.
        private static void Ndc(double x, double y, double z, double camW, double camH, out double ndcX, out double ndcY)
        {
            ndcX = x / z / (Tan(WorldVFov) * camW / camH);
            ndcY = y / z / Tan(WorldVFov);
        }

        [Theory]
        [MemberData(nameof(Scalers))]
        public void A_full_screen_camera_puts_the_crosshair_on_the_pinhole(int w, int h, string scaler)
        {
            AimInDrawnView(out double x, out double y, out double z);
            double f = h / 2.0 / Tan(WorldVFov);
            Ndc(x, y, z, w, h, out double ndcX, out double ndcY);
            foreach (double parent in new[] { 1.0, 0.5 })
            {
                double scale = ScaleFactor(scaler, w, h);
                HostMove(ndcX, ndcY, w, h, 0, 0, w, h, scale, scale * parent, out double px, out double py);
                Assert.InRange(px - f * x / z, -Tolerance, Tolerance);
                Assert.InRange(py - f * y / z, -Tolerance, Tolerance);
            }
        }

        [Theory]
        [MemberData(nameof(Scalers))]
        public void A_16_by_9_camera_between_bars_puts_the_crosshair_on_the_pinhole(int w, int h, string scaler)
        {
            AimInDrawnView(out double x, out double y, out double z);
            double camW = Math.Round(h * 16.0 / 9.0), camH = h;
            double f = camH / 2.0 / Tan(WorldVFov);
            Ndc(x, y, z, camW, camH, out double ndcX, out double ndcY);
            double scale = ScaleFactor(scaler, w, h);
            HostMove(ndcX, ndcY, camW, camH, 0, 0, w, h, scale, scale, out double px, out double py);
            Assert.InRange(px - f * x / z, -Tolerance, Tolerance);
            Assert.InRange(py - f * y / z, -Tolerance, Tolerance);
        }

        [Theory]
        [MemberData(nameof(Scalers))]
        public void A_camera_drawing_into_a_texture_under_an_overlay_canvas_puts_the_crosshair_on_the_pinhole(int w, int h, string scaler)
        {
            // A 1280x720 texture shown over the whole screen, so each texture pixel is w/1280 across.
            const double texW = 1280, texH = 720;
            AimInDrawnView(out double x, out double y, out double z);
            double f = texH / 2.0 / Tan(WorldVFov);
            Ndc(x, y, z, texW, texH, out double ndcX, out double ndcY);
            double scale = ScaleFactor(scaler, w, h);
            HostMove(ndcX, ndcY, texW, texH, texW, texH, w, h, scale, scale, out double px, out double py);
            Assert.InRange(px - f * x / z * w / texW, -Tolerance, Tolerance);
            Assert.InRange(py - f * y / z * h / texH, -Tolerance, Tolerance);
        }

        [Fact]
        public void Across_the_whole_canvas_a_camera_between_bars_on_32_by_9_put_the_crosshair_twice_as_far_out()
        {
            // The mapping before CameraShare: NDC across the whole canvas.
            const int w = 5120, h = 1440;
            AimInDrawnView(out double x, out double y, out double z);
            double camW = 2560, camH = 1440;
            double f = camH / 2.0 / Tan(WorldVFov);
            Ndc(x, y, z, camW, camH, out double ndcX, out double ndcY);
            Assert.True(ScreenOffset.OnCanvas((float)ndcX, (float)ndcY, w, h, 1f, 1f, 1f, 1f, out float oldX, out float _));
            double pinhole = f * x / z;
            Assert.Equal(2.0, oldX / pinhole, 3);
            Assert.True(Math.Abs(oldX - pinhole) > 100);
        }

        [Theory]
        [InlineData(1920, 1080)]
        [InlineData(3440, 1440)]
        [InlineData(5120, 1440)]
        public void The_dot_lands_on_the_pinhole_for_a_camera_between_bars_and_one_into_a_full_screen_texture(int w, int h)
        {
            AimInDrawnView(out double x, out double y, out double z);
            // A 16:9 camera centred between bars: Camera.rect is its share of the screen.
            double camW = Math.Round(h * 16.0 / 9.0);
            double f = h / 2.0 / Tan(WorldVFov);
            Ndc(x, y, z, camW, h, out double ndcX, out double ndcY);
            float rectW = (float)(camW / w);
            ScreenOffset.FromScreenCentre((1 - rectW) / 2, 0f, rectW, 1f, w, h, (float)ndcX, (float)ndcY, out float dx, out float dy);
            Assert.InRange(dx - f * x / z, -Tolerance, Tolerance);
            Assert.InRange(dy - f * y / z, -Tolerance, Tolerance);
            // Into a 1280x720 texture shown over the screen: Camera.rect is its share of the texture.
            double ft = 360 / Tan(WorldVFov);
            Ndc(x, y, z, 1280, 720, out ndcX, out ndcY);
            ScreenOffset.FromScreenCentre(0f, 0f, 1f, 1f, w, h, (float)ndcX, (float)ndcY, out dx, out dy);
            Assert.InRange(dx - ft * x / z * w / 1280, -Tolerance, Tolerance);
            Assert.InRange(dy - ft * y / z * h / 720, -Tolerance, Tolerance);
        }

        [Fact]
        public void A_canvas_or_texture_with_no_pixels_has_no_share()
        {
            Assert.False(ScreenOffset.CameraShare(1920, 1080, 0, 0, false, 0, 1080, 1, out _, out _));
            Assert.False(ScreenOffset.CameraShare(1920, 1080, 0, 0, false, 1920, 1080, 0, out _, out _));
        }

        [Fact]
        public void A_texture_camera_under_another_camera_s_canvas_is_a_share_of_its_texture_and_under_its_own_canvas_the_whole()
        {
            // A UI camera's canvas over the screen, the world drawn into a 1280x720 texture shown under it.
            Assert.True(ScreenOffset.CameraShare(1280, 720, 1280, 720, false, 1920, 1080, 1, out float sx, out float sy));
            Assert.Equal(1f, sx, 5);
            Assert.Equal(1f, sy, 5);
            // A canvas the texture camera draws itself spans the texture's pixels.
            Assert.True(ScreenOffset.CameraShare(1280, 720, 1280, 720, true, 1280f / 1.5f, 720f / 1.5f, 1.5f, out sx, out sy));
            Assert.Equal(1f, sx, 5);
            Assert.Equal(1f, sy, 5);
        }

        // Unity's world-to-camera matrix (row major, 4x4) of a camera at `eye` with camera-to-world `r`:
        // the inverse of its pose with z flipped.
        private static float[] View(double[] r, double[] eye)
        {
            var v = new float[16];
            for (int row = 0; row < 3; row++)
            {
                double sign = row == 2 ? -1 : 1;
                double t = 0;
                for (int c = 0; c < 3; c++)
                {
                    v[row * 4 + c] = (float)(sign * r[c * 3 + row]);
                    t += r[c * 3 + row] * eye[c];
                }
                v[row * 4 + 3] = (float)(-sign * t);
            }
            v[15] = 1;
            return v;
        }

        // Pixels from the middle of a screen w x h at which a world direction lands through view v
        // and a projection of vertical FOV `fov`.
        private static void Pixel(float[] v, double[] d, double fov, int w, int h, out double px, out double py)
        {
            double ex = v[0] * d[0] + v[1] * d[1] + v[2] * d[2];
            double ey = v[4] * d[0] + v[5] * d[1] + v[6] * d[2];
            double ez = v[8] * d[0] + v[9] * d[1] + v[10] * d[2];
            double m11 = 1 / Tan(fov), m00 = m11 * h / w;
            px = m00 * ex / -ez * w / 2;
            py = m11 * ey / -ez * h / 2;
        }

        public static IEnumerable<object[]> WeaponCases()
        {
            foreach (int[] s in Screens)
            {
                foreach (double fov in new[] { 50.0, 90.0 })
                    yield return new object[] { s[0], s[1], fov };
            }
        }

        [Theory]
        [MemberData(nameof(WeaponCases))]
        public void A_weapon_camera_at_its_own_fov_is_turned_so_the_clean_aim_lands_where_the_world_draws_it(int w, int h, double weaponFov)
        {
            double[] aim = { 0, 0, 1 };
            double[] eye = { 3, 1.7, -2 };
            Turned(25, 10, out double[] r);
            float[] drawn = View(r, eye);
            Pixel(drawn, aim, WorldVFov, w, h, out double worldX, out double worldY);

            // Unturned, the weapon's projection puts the aim off the world's by the ratio of the tangents.
            Pixel(drawn, aim, weaponFov, w, h, out double ownX, out double _);
            Assert.True(Math.Abs(ownX - worldX) > 20, "the weapon's own projection should miss the world's pixel unturned");

            float[] turned = (float[])drawn.Clone();
            double scale = (1 / Tan(WorldVFov)) / (1 / Tan(weaponFov));
            Assert.True(WeaponView.Turn(turned, aim[0], aim[1], aim[2], scale, scale));
            Pixel(turned, aim, weaponFov, w, h, out double gunX, out double gunY);
            Assert.InRange(gunX - worldX, -Tolerance, Tolerance);
            Assert.InRange(gunY - worldY, -Tolerance, Tolerance);

            // Turned about the drawn eye: the camera stands where it was.
            double[] at = EyeOf(turned);
            for (int i = 0; i < 3; i++) Assert.Equal(eye[i], at[i], 4);
        }

        // The camera's position from its world-to-camera matrix: -R' t with z unflipped.
        private static double[] EyeOf(float[] v)
        {
            var e = new double[3];
            for (int c = 0; c < 3; c++)
            {
                double s = 0;
                for (int row = 0; row < 3; row++) s += (row == 2 ? -1 : 1) * v[row * 4 + c] * (row == 2 ? -1 : 1) * v[row * 4 + 3];
                e[c] = -s;
            }
            return e;
        }

        [Theory]
        [InlineData(50.0)]
        [InlineData(90.0)]
        public void A_weapon_camera_is_not_turned_while_the_view_looks_down_the_aim(double weaponFov)
        {
            Turned(0, 0, out double[] r);
            float[] drawn = View(r, new double[] { 1, 2, 3 });
            float[] turned = (float[])drawn.Clone();
            double scale = (1 / Tan(WorldVFov)) / (1 / Tan(weaponFov));
            Assert.True(WeaponView.Turn(turned, 0, 0, 1, scale, scale));
            for (int i = 0; i < 16; i++) Assert.Equal(drawn[i], turned[i], 6);
        }

        [Fact]
        public void An_aim_behind_the_view_leaves_the_weapon_camera_as_drawn()
        {
            Turned(120, 0, out double[] r);
            float[] drawn = View(r, new double[] { 0, 0, 0 });
            float[] turned = (float[])drawn.Clone();
            Assert.False(WeaponView.Turn(turned, 0, 0, 1, 0.7, 0.7));
            Assert.Equal(drawn, turned);
        }
    }
}
