// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using UniversalHeadTracking.Unity.Profiles;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>
    /// The parts that keep the aim or the crosshair off the head, as native/common's aim_hold.h
    /// keeps them for the native backends: a part the profile asks for that is not in place is
    /// logged, with its feature off line, and head tracking goes on without it. A part never
    /// reported is never logged. Each change is logged once, in the native backends' words.
    /// </summary>
    public sealed class AimHold
    {
        private readonly Action<string> _log;
        private readonly List<KeyValuePair<string, string>> _held = new List<KeyValuePair<string, string>>();

        public AimHold(Action<string> log)
        {
            _log = log;
        }

        /// <summary>The profile asks for <paramref name="part"/> and it is not installed yet.</summary>
        public void Require(string part)
        {
            if (IndexOf(part) < 0) Hold(part, "not installed yet");
        }

        /// <summary>
        /// <paramref name="part"/> is in place: a part that held the pose lets it go and writes its
        /// feature on line.
        /// </summary>
        public void Ready(string part)
        {
            int i = IndexOf(part);
            if (i < 0) return;
            _held.RemoveAt(i);
            _log("aim part: " + part + " in place");
            _log("feature: " + part + " on");
        }

        /// <summary>Whether <paramref name="part"/> is out of place now.</summary>
        public bool IsMissing(string part) => IndexOf(part) >= 0;

        /// <summary><paramref name="part"/> was not found or stood down: out of place until Ready.</summary>
        public void Missing(string part, string why)
        {
            int i = IndexOf(part);
            if (i >= 0 && _held[i].Value == why) return;
            Hold(part, why);
            _log("feature: " + part + " off: " + why);
        }

        /// <summary>Which parts are out of place and why, or null while every part asked for is in place.</summary>
        public string NotInPlace()
        {
            if (_held.Count == 0) return null;
            var parts = new List<string>(_held.Count);
            foreach (KeyValuePair<string, string> h in _held) parts.Add("the " + h.Key + " is not in place (" + h.Value + ")");
            return string.Join("; ", parts.ToArray());
        }

        /// <summary>
        /// Puts <paramref name="part"/> out of place while any of <paramref name="paths"/> names a type
        /// or member the game does not have (yet: its assemblies may still be loading), and back once
        /// none does. A path that reads past that is dropped for good; a null on the way is no crosshair
        /// this frame, not a missing part.
        /// </summary>
        public void CheckPaths<T>(string part, List<T> paths, Func<T, PathValue> evaluate)
        {
            if (paths.Count == 0) return;
            string why = null;
            for (int i = paths.Count - 1; i >= 0; i--)
            {
                PathValue v = evaluate(paths[i]);
                if (v.Status != PathStatus.Missing) paths.RemoveAt(i);
                else why = paths[i] + " names what the game does not have: " + v.Detail;
            }
            if (why == null) Ready(part);
            else Missing(part, why);
        }

        private int IndexOf(string part)
        {
            for (int i = 0; i < _held.Count; i++)
            {
                if (_held[i].Key == part) return i;
            }
            return -1;
        }

        private void Hold(string part, string why)
        {
            int i = IndexOf(part);
            if (i >= 0) _held[i] = new KeyValuePair<string, string>(part, why);
            else _held.Add(new KeyValuePair<string, string>(part, why));
            _log("aim part: " + part + " not in place (" + why + "); head tracking goes on without it");
        }
    }
}
