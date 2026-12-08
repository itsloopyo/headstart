// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>Which crosshair parts move with another moved part, kept free of Unity for the tests.</summary>
    public static class Riding
    {
        /// <summary>
        /// For each part, whether it sits under one of the movers other than itself: it is carried
        /// along with that one, and moving it as well would carry it twice. A null part or mover
        /// (not there this frame) rides on nothing and carries nothing.
        /// </summary>
        /// <param name="under">True when the first sits anywhere below the second.</param>
        /// <param name="rides">Filled for each part, at least as long as parts.</param>
        public static void Parts<T>(IList<T> parts, IList<T> movers, Func<T, T, bool> under, bool[] rides) where T : class
        {
            for (int i = 0; i < parts.Count; i++)
            {
                rides[i] = false;
                T part = parts[i];
                if (part == null) continue;
                for (int j = 0; j < movers.Count; j++)
                {
                    T mover = movers[j];
                    if (mover == null || ReferenceEquals(mover, part) || !under(part, mover)) continue;
                    rides[i] = true;
                    break;
                }
            }
        }
    }
}
