// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using System.Reflection;
using UniversalHeadTracking.Unity.Profiles;
using UnityEngine;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>
    /// What a profile names of the game's own to be off for a while, and that is on again after: components, and the
    /// renderer features of URP, which are switched by isActive and SetActive.
    /// </summary>
    internal sealed class TurnedOff
    {
        private readonly string _who, _key, _why;
        private readonly IPathRoots _roots;
        private readonly TypeIndex _types;
        private readonly SaidOnce<string> _said = new SaidOnce<string>();
        private readonly List<Switch> _off = new List<Switch>();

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
            Switch s = Switch.Of(v.Value);
            if (s == null)
            {
                if (_said.Add("no switch", path.ToString()))
                    Log.Line(_who + ": " + _key + " " + path + " reads a " + v.Value.GetType().FullName + ", neither a Behaviour nor a renderer feature, so it is left as it is");
                return;
            }
            if (!s.On) return;
            s.On = false;
            if (_off.Exists(o => ReferenceEquals(o.Thing, s.Thing))) return;
            _off.Add(s);
            Log.Line(_who + ": " + s.Thing.GetType().FullName + " on " + s.Thing.name + " turned off (" + _key + " " + path + "), " + _why);
        }

        /// <summary>Turns back on every one that is still there, and answers how many.</summary>
        public int Restore()
        {
            int on = 0;
            foreach (Switch s in _off)
            {
                if (MemberPath.IsNull(s.Thing)) continue;
                s.On = true;
                on++;
            }
            _off.Clear();
            return on;
        }

        private sealed class Switch
        {
            public readonly UnityEngine.Object Thing;
            private readonly PropertyInfo _isActive;
            private readonly MethodInfo _setActive;

            private Switch(UnityEngine.Object thing, PropertyInfo isActive, MethodInfo setActive)
            {
                Thing = thing;
                _isActive = isActive;
                _setActive = setActive;
            }

            /// <summary>Null where it has none.</summary>
            public static Switch Of(object value)
            {
                if (value is Behaviour) return new Switch((Behaviour)value, null, null);
                Type type = value.GetType();
                PropertyInfo isActive = type.GetProperty("isActive", typeof(bool));
                MethodInfo setActive = type.GetMethod("SetActive", new[] { typeof(bool) });
                return value is ScriptableObject && isActive != null && setActive != null ? new Switch((ScriptableObject)value, isActive, setActive) : null;
            }

            public bool On
            {
                get => _isActive == null ? ((Behaviour)Thing).enabled : (bool)_isActive.GetValue(Thing, null);
                set
                {
                    if (_isActive == null) ((Behaviour)Thing).enabled = value;
                    else _setActive.Invoke(Thing, new object[] { value });
                }
            }
        }
    }
}
