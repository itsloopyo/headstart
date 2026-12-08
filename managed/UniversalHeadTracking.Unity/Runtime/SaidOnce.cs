// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System.Collections.Generic;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>
    /// Which (what, detail) pairs have been said, for a line logged once per pair from code that
    /// runs every frame or every render: looked up without joining the two into a new string.
    /// </summary>
    internal sealed class SaidOnce<T>
    {
        private readonly Dictionary<string, HashSet<T>> _said = new Dictionary<string, HashSet<T>>();

        /// <summary>True the first time the pair is added.</summary>
        public bool Add(string what, T detail)
        {
            if (!_said.TryGetValue(what, out HashSet<T> details))
            {
                details = new HashSet<T>();
                _said.Add(what, details);
            }
            return details.Add(detail);
        }
    }
}
