// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using UniversalHeadTracking.Unity.Profiles;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>Something of the game's that is on or off.</summary>
    internal interface ISwitch
    {
        object Thing { get; }
        string Name { get; }
        bool On { get; set; }
        /// <summary>Switching it runs none of the game's code, so it can be done twice a frame.</summary>
        bool OnlyAFlag { get; }
    }

    /// <summary>
    /// What a profile names of the game's own to be off for a while, and that is on again after: components, renderers,
    /// and the renderer features of URP, which are switched by isActive and SetActive.
    /// </summary>
    internal sealed class TurnedOff
    {
        private readonly string _who, _key, _why;
        private readonly IPathRoots _roots;
        private readonly TypeIndex _types;
        private readonly SaidOnce<string> _said = new SaidOnce<string>();
        private readonly List<MemberPath> _paths;
        // What each of the paths named when they were last read, of what has a switch.
        private readonly List<ISwitch>[] _named;
        private readonly List<ISwitch> _off = new List<ISwitch>();
        // Those of _off that are off because of this and not because the game has them so.
        private readonly List<ISwitch> _held = new List<ISwitch>();
        private readonly Func<object, ISwitch> _switchOf;

        /// <param name="paths">What the profile names.</param>
        /// <param name="who">What the log's lines start with.</param>
        /// <param name="key">The profile's key the paths come from.</param>
        /// <param name="why">What the log says it is for, after "turned off".</param>
        /// <param name="switchOf">The switch of what a path names, null where it has none.</param>
        public TurnedOff(List<MemberPath> paths, string who, string key, string why, IPathRoots roots, TypeIndex types, Func<object, ISwitch> switchOf)
        {
            _paths = paths;
            _named = new List<ISwitch>[paths.Count];
            for (int i = 0; i < _named.Length; i++) _named[i] = new List<ISwitch>();
            _who = who;
            _key = key;
            _why = why;
            _roots = roots;
            _types = types;
            _switchOf = switchOf;
        }

        /// <summary>
        /// Every frame they are to be off, before Hold: reads what the paths name. The game's cameras have to be as the game
        /// has them, as Camera.main finds none that is off.
        /// </summary>
        public void Find()
        {
            for (int i = 0; i < _named.Length; i++) Read(_paths[i], _named[i]);
        }

        /// <summary>Turns off each of those that reads on.</summary>
        public void Hold()
        {
            for (int i = 0; i < _named.Length; i++)
            {
                foreach (ISwitch s in _named[i])
                {
                    if (!MemberPath.IsNull(s.Thing) && s.On) TurnOff(s, _paths[i]);
                }
            }
        }

        private void Read(MemberPath path, List<ISwitch> named)
        {
            int count = 0;
            PathValue v = path.Evaluate(_roots, _types);
            if (!v.Ok)
            {
                if (_said.Add(path.ToString(), v.Detail)) Log.Line(_who + ": " + _key + " " + path + " unreadable: " + v.Detail);
            }
            else if (v.Value is Array all)
            {
                foreach (object thing in all)
                {
                    if (!MemberPath.IsNull(thing) && Keep(path, thing, named, count)) count++;
                }
            }
            else if (Keep(path, v.Value, named, count)) count++;
            named.RemoveRange(count, named.Count - count);
        }

        // Has `thing` at `at`, and answers whether it has a switch.
        private bool Keep(MemberPath path, object thing, List<ISwitch> named, int at)
        {
            if (at < named.Count && ReferenceEquals(named[at].Thing, thing)) return true;
            ISwitch s = _switchOf(thing);
            if (s == null)
            {
                if (_said.Add("no switch", path.ToString()))
                    Log.Line(_who + ": " + _key + " " + path + " reads a " + thing.GetType().FullName + ", neither a Behaviour, a Renderer nor a renderer feature, so it is left as it is");
                return false;
            }
            if (at < named.Count) named[at] = s;
            else named.Add(s);
            return true;
        }

        private void TurnOff(ISwitch s, MemberPath path)
        {
            s.On = false;
            if (!Has(_held, s)) _held.Add(s);
            if (Has(_off, s)) return;
            _off.Add(s);
            Log.Line(_who + ": " + s.Thing.GetType().FullName + " on " + s.Name + " turned off (" + _key + " " + path + "), " + _why);
        }

        // Every frame for each of them, so without a delegate.
        private static bool Has(List<ISwitch> all, ISwitch s)
        {
            foreach (ISwitch o in all)
            {
                if (ReferenceEquals(o.Thing, s.Thing)) return true;
            }
            return false;
        }

        /// <summary>
        /// Once the frame is drawn: those that are only a flag are on again until the next Hold, so the game finds them as it
        /// left them and one that it turns off itself stays off. PEAK's binoculars turn the renderer feature with their mask
        /// off when they are lowered, and with it held off all through VR the mask was on the flat screen afterwards.
        /// </summary>
        public void AfterFrame()
        {
            for (int i = _held.Count - 1; i >= 0; i--)
            {
                ISwitch s = _held[i];
                bool there = !MemberPath.IsNull(s.Thing);
                if (there && !s.OnlyAFlag) continue;
                if (there) s.On = true;
                _held.RemoveAt(i);
            }
        }

        /// <summary>Turns back on every one that is held off and still there, and answers how many.</summary>
        public int Restore()
        {
            int on = 0;
            foreach (ISwitch s in _held)
            {
                if (MemberPath.IsNull(s.Thing)) continue;
                s.On = true;
                on++;
            }
            _held.Clear();
            _off.Clear();
            return on;
        }
    }
}
