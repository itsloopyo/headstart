// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>The order of a multicast callback list such as Camera.onPreCull.</summary>
    internal static class CallbackOrder
    {
        /// <summary>
        /// `after` is `before` with one callback added at the end. Returns the list with that
        /// callback first; `others` is what runs after it.
        /// </summary>
        public static Delegate PutAddedFirst(Delegate before, Delegate after, out Delegate[] others)
        {
            Delegate[] had = before == null ? new Delegate[0] : before.GetInvocationList();
            Delegate[] has = after == null ? new Delegate[0] : after.GetInvocationList();
            if (has.Length != had.Length + 1)
                throw new InvalidOperationException("the callback list had " + had.Length + " callbacks and has " + has.Length + " after the backend added its own, not one more");
            for (int i = 0; i < had.Length; i++)
            {
                if (!has[i].Equals(had[i])) throw new InvalidOperationException("the callback list changed other than by the backend's own callback while it was added");
            }
            others = had;
            var order = new Delegate[has.Length];
            order[0] = has[has.Length - 1];
            Array.Copy(had, 0, order, 1, had.Length);
            return Delegate.Combine(order);
        }

        /// <summary>Where a callback's code is, for the log; one that wraps another delegate names that one.</summary>
        public static string Describe(Delegate d)
        {
            if (d.Target is Delegate inner) return Describe(inner);
            Type type = d.Method.DeclaringType;
            return (type == null ? "(no type)" : type.FullName) + "." + d.Method.Name;
        }
    }
}
