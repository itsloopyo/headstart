// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>
    /// What hold = "frame" keeps on cameras between renders (the tracked view, the GameFov lens),
    /// taken off for a clean scope's method and put back after it.
    /// </summary>
    internal sealed class HeldViews<TCamera, TState>
    {
        private bool _lifted;

        /// <summary>Whether a clean scope has what was held off now.</summary>
        public bool Lifted => _lifted;

        /// <summary>
        /// Takes off what each held camera that still exists carries; null when there is none, or
        /// when an outer clean scope has it off already and will put it back.
        /// </summary>
        public List<KeyValuePair<TCamera, TState>> Lift(IEnumerable<TCamera> held, Func<TCamera, bool> gone, Func<TCamera, TState> takeOff)
        {
            if (_lifted) return null;
            List<KeyValuePair<TCamera, TState>> lifted = null;
            foreach (TCamera c in held)
            {
                if (gone(c)) continue;
                if (lifted == null) lifted = new List<KeyValuePair<TCamera, TState>>();
                lifted.Add(new KeyValuePair<TCamera, TState>(c, takeOff(c)));
            }
            _lifted = lifted != null;
            return lifted;
        }

        /// <summary>
        /// Puts back what Lift took off, on each camera the rig still holds: one it let go of
        /// during the method keeps what it has now.
        /// </summary>
        public void PutBack(List<KeyValuePair<TCamera, TState>> lifted, Func<TCamera, bool> stillHeld, Action<TCamera, TState> putOn)
        {
            _lifted = false;
            foreach (KeyValuePair<TCamera, TState> kv in lifted)
            {
                if (stillHeld(kv.Key)) putOn(kv.Key, kv.Value);
            }
        }
    }
}
