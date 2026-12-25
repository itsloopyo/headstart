// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System.Collections.Generic;
using UniversalHeadTracking.Unity.Profiles;
using UnityEngine;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>The game's own components that a profile names to be off for a while, and that are on again after.</summary>
    internal sealed class TurnedOff
    {
        private readonly string _who, _key, _why;
        private readonly IPathRoots _roots;
        private readonly TypeIndex _types;
        private readonly SaidOnce<string> _said = new SaidOnce<string>();
        private readonly List<Behaviour> _off = new List<Behaviour>();

        /// <param name="who">What the log's lines start with.</param>
        /// <param name="key">The profile's key the paths come from.</param>
        /// <param name="why">What the log says it is for, after "turned off".</param>
        public TurnedOff(string who, string key, string why, IPathRoots roots, TypeIndex types)
        {
            _who = who;
            _key = key;
            _why = why;
            _roots = roots;
            _types = types;
        }

        /// <summary>Every frame they are to be off: turns off each that reads on.</summary>
        public void Hold(IList<MemberPath> paths)
        {
            foreach (MemberPath path in paths) TurnOff(path);
        }

        private void TurnOff(MemberPath path)
        {
            PathValue v = path.Evaluate(_roots, _types);
            if (!v.Ok)
            {
                if (_said.Add(path.ToString(), v.Detail)) Log.Line(_who + ": " + _key + " " + path + " unreadable: " + v.Detail);
                return;
            }
            if (!(v.Value is Behaviour b))
            {
                if (_said.Add("not a Behaviour", path.ToString()))
                    Log.Line(_who + ": " + _key + " " + path + " reads a " + v.Value.GetType().FullName + ", not a Behaviour, so it is left as it is");
                return;
            }
            if (!b.enabled) return;
            b.enabled = false;
            if (_off.Contains(b)) return;
            _off.Add(b);
            Log.Line(_who + ": " + b.GetType().FullName + " on " + b.name + " turned off (" + _key + " " + path + "), " + _why);
        }

        /// <summary>Turns back on every one that is still there, and answers how many.</summary>
        public int Restore()
        {
            int on = 0;
            foreach (Behaviour b in _off)
            {
                if (MemberPath.IsNull(b)) continue;
                b.enabled = true;
                on++;
            }
            _off.Clear();
            return on;
        }
    }
}
