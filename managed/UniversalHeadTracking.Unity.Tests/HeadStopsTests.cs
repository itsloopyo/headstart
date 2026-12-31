// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using CameraUnlock.Core.Data;
using CameraUnlock.Core.Processing;
using UniversalHeadTracking.Unity.Pose;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    public class HeadStopsTests
    {
        private const float Radius = 0.15f, Skin = 0.01f;
        private static readonly Vec3 Eye = new Vec3(5f, 2f, -3f);

        // A ceiling and a wall ahead, so far from the clean eye, for a sphere of Radius. One that touches either goes nowhere.
        private static LeanQuery Room(float above, float ahead) => (from, way, most) =>
        {
            float along = most - Radius;
            foreach ((float gap, float goes) in new[] { (Eye.Y + above - from.Y, way.Y), (Eye.Z + ahead - from.Z, way.Z) })
            {
                if (gap <= Radius) along = 0f;
                else if (goes > 1e-6f) along = Math.Min(along, (gap - Radius) / goes);
            }
            return along >= most - Radius ? LeanObstruction.Clear : LeanObstruction.Hit(along + Radius);
        };

        private static void Stops(LeanQuery room, Vec3 rest, float raise, Vec3 lean, Vec3 restLeft, float raiseLeft, Vec3 leanLeft)
        {
            Vec3 at = new HeadStops { ReleaseSmoothing = 0.9f }.Stop(Eye, Vec3.Right, Vec3.Up, Vec3.Forward, ref rest, ref raise, ref lean, Radius, Skin, 0.01f, room);
            Is(restLeft, rest);
            Assert.Equal(raiseLeft, raise, 4);
            Is(leanLeft, lean);
            // The game's eyes are drawn from rest and lean together, so the raise is in them once.
            Is(Eye + restLeft + leanLeft, at);
        }

        private static void Is(Vec3 want, Vec3 got) => Assert.True((want - got).Magnitude < 1e-4f, want + " is wanted and it is " + got);

        [Fact]
        public void The_raise_is_in_the_lean_once()
        {
            Stops(Room(9f, 9f), Vec3.Zero, 0.3f, new Vec3(0.2f, 0.35f, -0.1f), Vec3.Zero, 0.3f, new Vec3(0.2f, 0.35f, -0.1f));
            Stops(null, Vec3.Zero, 0.3f, new Vec3(0f, 0.3f, 0f), Vec3.Zero, 0.3f, new Vec3(0f, 0.3f, 0f));
        }

        [Fact]
        public void A_low_ceiling_takes_from_the_raise_and_not_from_a_lean_to_the_side()
        {
            Stops(Room(0.35f, 9f), Vec3.Zero, 0.3f, new Vec3(0.2f, 0.3f, 0f), Vec3.Zero, 0.19f, new Vec3(0.2f, 0.19f, 0f));
            Stops(Room(0.155f, 9f), Vec3.Zero, 0.3f, new Vec3(0.2f, 0.3f, 0f), Vec3.Zero, 0f, new Vec3(0.2f, 0f, 0f));
        }

        [Fact]
        public void A_wall_ahead_takes_from_the_lean_and_not_from_the_raise()
        {
            Stops(Room(9f, 0.25f), Vec3.Zero, 0.3f, new Vec3(0f, 0.3f, 0.2f), Vec3.Zero, 0.3f, new Vec3(0f, 0.3f, 0.1f));
        }

        // [vr] eye_offset_m goes up first, then the raise, then the offset ahead.
        [Fact]
        public void The_raise_is_on_top_of_the_profiles_eye_offset()
        {
            Stops(Room(0.35f, 0.25f), new Vec3(0f, 0.1f, 0.2f), 0.3f, new Vec3(0.2f, 0.3f, 0f), new Vec3(0f, 0.1f, 0.1f), 0.09f, new Vec3(0.2f, 0.09f, 0f));
        }
    }
}
