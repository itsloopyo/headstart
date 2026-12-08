// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;

namespace UniversalHeadTracking.Unity.Runtime.Modules
{
    /// <summary>
    /// How a goose seen from its own head is walked, with no Unity in it so the test project
    /// compiles it.
    /// <para>
    /// The game reads the stick as a direction on the ground under its camera, turns the goose to
    /// face it and walks the goose along its own forward (Mover.Update, Mover.FixedUpdate). Seen
    /// from the goose's head that spins the body under the view on every sideways or backward
    /// push. So the view's yaw is turned only by the mouse and the look stick, the goose's body is
    /// held on it, and the stick's direction in the view is the way the goose travels: it steps
    /// sideways and walks backward, slower than it walks ahead.
    /// </para>
    /// </summary>
    public static class GooseControls
    {
        // Mouse X is the game's own axis at sensitivity 0.1 (InputManager in globalgamemanagers); the
        // game has no look setting to take a speed from.
        public const float MouseDegreesPerUnit = 0.5f;

        public const float StickDegreesPerSecond = 150f;

        // The look stick turns the view only when pushed further than this.
        public const float StickDeadZone = 0.2f;

        // The goose's body follows the view's yaw no faster than this; a prop in its beak is swung
        // with it.
        public const float BodyDegreesPerSecond = 720f;

        // Of the goose's forward speed.
        public const float SidewaysSpeedShare = 0.75f;
        public const float BackwardSpeedShare = 0.5f;

        /// <summary>The look stick past its dead zone, scaled so full tilt is still 1.</summary>
        public static float Stick(float value)
        {
            float size = Math.Abs(value);
            if (size <= StickDeadZone) return 0f;
            return Math.Sign(value) * Math.Min(1f, (size - StickDeadZone) / (1f - StickDeadZone));
        }

        /// <summary>
        /// The share of its forward speed the goose travels at, by how far the way it is pushed is
        /// from straight ahead in the view: `along` is the cosine of that angle, 1 ahead, 0
        /// sideways, -1 back.
        /// </summary>
        public static float SpeedShare(float along)
        {
            if (along >= 1f) return 1f;
            if (along <= -1f) return BackwardSpeedShare;
            return along >= 0f
                ? SidewaysSpeedShare + (1f - SidewaysSpeedShare) * along
                : SidewaysSpeedShare + (BackwardSpeedShare - SidewaysSpeedShare) * -along;
        }

        /// <summary>
        /// The yaw the body has one step on: turned toward the view's by the shorter way round, no
        /// faster than its rate. Degrees, not wrapped.
        /// </summary>
        public static float BodyYaw(float bodyYaw, float viewYaw, float deltaTime)
        {
            float error = FirstPersonTurn.Wrap(viewYaw - bodyYaw);
            float limit = BodyDegreesPerSecond * deltaTime;
            if (error > limit) error = limit;
            else if (error < -limit) error = -limit;
            return bodyYaw + error;
        }
    }
}
