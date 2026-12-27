// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>
    /// How long the headset's view goes on turning with the game's camera once no <c>[vr] carried</c> path holds any more.
    /// A game may let go of the player at once and turn its camera back over the next moment. Taken for the aim, that
    /// leaves the player's body to one side of the view.
    /// </summary>
    internal sealed class CarriedHold
    {
        private readonly float _seconds;
        private float _until = float.NegativeInfinity;

        public CarriedHold(float seconds) { _seconds = seconds; }

        /// <summary>Whether the view turns with the camera now. The time is the game's own, which stands still while it is paused.</summary>
        public bool Holds(bool carried, float gameTime)
        {
            if (carried) _until = gameTime + _seconds;
            return carried || gameTime < _until;
        }
    }
}
