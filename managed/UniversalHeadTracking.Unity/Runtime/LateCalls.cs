// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using System.Reflection;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>
    /// Calls that a game's object makes each time a camera has drawn but that are for the whole frame, kept until both
    /// eyes are drawn and then run once.
    /// </summary>
    internal sealed class LateCalls
    {
        private readonly List<KeyValuePair<MethodInfo, object>> _kept = new List<KeyValuePair<MethodInfo, object>>();
        private bool _running;

        /// <summary>Whether the call is to wait, as it is while the cameras draw for the eyes.</summary>
        public bool Keep(MethodInfo method, object on, bool forTheEyes)
        {
            if (_running || !forTheEyes) return false;
            foreach (KeyValuePair<MethodInfo, object> k in _kept)
            {
                if (ReferenceEquals(k.Key, method) && ReferenceEquals(k.Value, on)) return true;
            }
            _kept.Add(new KeyValuePair<MethodInfo, object>(method, on));
            return true;
        }

        /// <summary>The frame is over.</summary>
        public void Run(Action<KeyValuePair<MethodInfo, object>> call)
        {
            _running = true;
            try
            {
                foreach (KeyValuePair<MethodInfo, object> k in _kept) call(k);
            }
            finally
            {
                _running = false;
                _kept.Clear();
            }
        }
    }
}
