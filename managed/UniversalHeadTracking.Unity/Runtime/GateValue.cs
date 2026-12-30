// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections;
using System.Collections.Generic;
using System.Globalization;
using UniversalHeadTracking.Unity.Profiles;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>How a gate judges the value its path read, with no Unity in it so the test project compiles it.</summary>
    internal static class GateValue
    {
        /// <summary>Whether a gate is left unread: a flat_only one, while a VR headset has the player's head.</summary>
        public static bool StandsAside(Gate g, bool inHeadset) => g.FlatOnly && inHeadset;

        /// <summary>
        /// Whether the pose passes over the hold of a gate marked cutscene, as native/common's CutsceneLifted:
        /// while CutsceneTracking is on, but in a VR headset only for a conversation. A cutscene's camera cuts and
        /// moves by itself, and would carry a player who stands inside the game along.
        /// </summary>
        public static bool CutscenePasses(Gate g, bool tracked, bool inHeadset) => tracked && (g.Conversation || !inHeadset);

        public static bool Truthy(object value)
        {
            switch (value)
            {
                case null: return false;
                case bool b: return b;
                case string s: return s.Length > 0;
                case Enum e: return Convert.ToInt64(e, CultureInfo.InvariantCulture) != 0;
                case ICollection c: return c.Count > 0;
            }
            if (value is IConvertible && value.GetType().IsPrimitive) return Convert.ToDouble(value, CultureInfo.InvariantCulture) != 0;
            return true;
        }

        public static double Number(object value)
        {
            switch (value)
            {
                case bool b: return b ? 1 : 0;
                case Enum e: return Convert.ToInt64(e, CultureInfo.InvariantCulture);
                case ICollection c: return c.Count;
            }
            if (value is IConvertible) return Convert.ToDouble(value, CultureInfo.InvariantCulture);
            throw new InvalidOperationException("a " + value.GetType().Name + " is not a number");
        }

        /// <summary>WhileEquals/UnlessEquals: whether the value is any of the gate's numbers or names.</summary>
        public static bool IsAnyOf(Gate g, object value)
        {
            foreach (object want in g.Values)
            {
                if (want is string name)
                {
                    if (value is Enum) { if (string.Equals(value.ToString(), name, StringComparison.Ordinal)) return true; }
                    else if (value is string s) { if (s == name) return true; }
                    else throw new InvalidOperationException(g.Path + " reads a " + value.GetType().Name + ", which a name cannot be compared with");
                }
                else if (Number(value) == (double)want)
                {
                    return true;
                }
            }
            return false;
        }

        /// <summary>
        /// Class: whether the value's type, or one it derives from, is one the gate forbids, or none
        /// of them is one it requires.
        /// </summary>
        public static bool ClassHolds(Gate g, object value)
        {
            bool required = g.Require.Count == 0;
            for (Type t = value.GetType(); t != null; t = t.BaseType)
            {
                if (Named(g.Forbid, t)) return true;
                if (Named(g.Require, t)) required = true;
            }
            return !required;
        }

        private static bool Named(List<string> names, Type t)
        {
            foreach (string n in names)
            {
                if (n == t.Name || n == t.FullName) return true;
            }
            return false;
        }
    }
}
