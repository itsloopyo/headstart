// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using CameraUnlock.Core.Data;
using CameraUnlock.Core.Processing;

namespace UniversalHeadTracking.Unity.Pose
{
    /// <summary>
    /// How far the head may be from the clean eye. Each part of the way there is stopped by itself, from where the one before
    /// it ended: a wall ahead takes no height, and a low ceiling nothing from a lean to the side.
    /// </summary>
    internal sealed class HeadStops
    {
        private readonly LeanClamp _rise = new LeanClamp(), _raise = new LeanClamp(), _ahead = new LeanClamp(), _lean = new LeanClamp();

        public float ReleaseSmoothing;

        public void Reset()
        {
            _rise.Reset();
            _raise.Reset();
            _ahead.Reset();
            _lean.Reset();
        }

        /// <summary>
        /// Where the head may be. `rest` is as far from the clean eye as the player's eyes are with no lean, and `lean` is from
        /// there, with `raise` in its height: how much higher the player has their eyes set. All three are along `right`, `up`
        /// and `ahead`, and come back as what is left of them. `query` keeps `radius` off what it meets, and the raise stays
        /// `raiseSkin` further off, for the lean that is swept from there not to start against the ceiling.
        /// </summary>
        public Vec3 Stop(Vec3 eye, Vec3 right, Vec3 up, Vec3 ahead, ref Vec3 rest, ref float raise, ref Vec3 lean, float radius, float raiseSkin, float dt, LeanQuery query)
        {
            var own = new Vec3(lean.X, lean.Y - raise, lean.Z);
            float rises = Share(_rise, ref eye, right * rest.X + up * rest.Y, radius, dt, query);
            raise *= Share(_raise, ref eye, up * raise, radius + raiseSkin, dt, query);
            float goes = Share(_ahead, ref eye, ahead * rest.Z, radius, dt, query);
            own *= Share(_lean, ref eye, right * own.X + up * own.Y + ahead * own.Z, radius, dt, query);
            rest = new Vec3(rest.X * rises, rest.Y * rises, rest.Z * goes);
            lean = new Vec3(own.X, own.Y + raise, own.Z);
            return eye;
        }

        // Moves `at` along as much of `way` as there is room for, and says how much of it that is.
        private float Share(LeanClamp clamp, ref Vec3 at, Vec3 way, float skin, float dt, LeanQuery query)
        {
            clamp.Settings = new LeanClampSettings { Skin = skin, ReleaseSmoothing = ReleaseSmoothing };
            Vec3 kept = clamp.Apply(at, way, dt, query);
            at += kept;
            float whole = way.Magnitude;
            return whole > 0f ? kept.Magnitude / whole : 1f;
        }
    }
}
