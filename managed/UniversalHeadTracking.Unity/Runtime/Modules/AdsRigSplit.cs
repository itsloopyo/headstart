// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using CameraUnlock.Core.Ads;
using CameraUnlock.Core.Data;

namespace UniversalHeadTracking.Unity.Runtime.Modules
{
    /// <summary>
    /// What a raised weapon does to the lean and to the reticle dot, with no Unity in it so the
    /// test project compiles it (the-forest-headtracking Ads/AimLean.cs). As the sights come up,
    /// the part of the lean across the aim is handed from the view to the rig that carries the
    /// camera, the arms, the weapon and the round's start point, so the sights stay on the eye
    /// and the round leaves from where the eye is; the part along the aim stays on the view, held
    /// short of the weapon's rear by its forward stop. A drawn bow has no sights to look down:
    /// it hands the lean over the same way, and the dot stays up for it. In the free look aim
    /// modes the sights hand nothing over and the lean stays on the view; the dot still goes.
    /// </summary>
    public sealed class AdsRigSplit
    {
        private readonly LeanHandover _handover = new LeanHandover();
        private readonly AdsFade _sightsFade = new AdsFade();

        public Vec3 Camera { get; private set; }
        public Vec3 Rig { get; private set; }

        /// <summary>1 at the hip, 0 looking down a weapon's sights.</summary>
        public float DotOpacity { get; private set; } = 1f;

        /// <param name="lean">The whole lean, already cut back against the world.</param>
        /// <param name="aimForward">The unit aim direction, in the lean's axes.</param>
        /// <param name="handOver">A weapon is up and the lean across the aim goes to the rig.</param>
        /// <param name="sights">The weapon up has sights the player looks down.</param>
        /// <param name="forwardStop">How far forward the eye may go with this weapon up, in metres.</param>
        public void Update(Vec3 lean, Vec3 aimForward, bool handOver, bool sights, float forwardStop, bool rigAvailable, ulong nowMs)
        {
            // Held at the last raised weapon's stop while it comes down, so the stop eases off.
            if (handOver) _handover.SetForwardStop(forwardStop);
            LeanShares shares = _handover.Update(lean, aimForward, handOver, false, rigAvailable, nowMs);
            Camera = shares.Camera;
            Rig = shares.Rig;
            DotOpacity = _sightsFade.Update(sights, nowMs);
        }

        /// <summary>Every frame the lean is not drawn. The next aim starts at the hip.</summary>
        public void Stop()
        {
            Camera = Vec3.Zero;
            Rig = Vec3.Zero;
            DotOpacity = 1f;
            _sightsFade.Reset();
            _handover.Stop();
        }
    }
}
