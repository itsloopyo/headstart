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
    /// What a profile names of the game's own to be off for a while, and that is on again after: components, and the
    /// renderer features of URP, which are switched by isActive and SetActive.
    /// </summary>
    internal sealed class TurnedOff
    {
        private readonly string _who, _key, _why;
        private readonly IPathRoots _roots;
        private readonly TypeIndex _types;
        private readonly SaidOnce<string> _said = new SaidOnce<string>();
        private readonly List<MemberPath> _paths;
        // What each of the paths named when they were last read, null where it is nothing with a switch.
        private readonly ISwitch[] _named;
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
            _named = new ISwitch[paths.Count];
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
            for (int i = 0; i < _named.Length; i++) _named[i] = Read(_paths[i], _named[i]);
        }

        /// <summary>Turns off each of those that reads on.</summary>
        public void Hold()
        {
            for (int i = 0; i < _named.Length; i++)
            {
                ISwitch s = _named[i];
                if (s != null && !MemberPath.IsNull(s.Thing) && s.On) TurnOff(s, _paths[i]);
            }
        }

        private ISwitch Read(MemberPath path, ISwitch had)
        {
            PathValue v = path.Evaluate(_roots, _types);
            if (!v.Ok)
            {
                if (_said.Add(path.ToString(), v.Detail)) Log.Line(_who + ": " + _key + " " + path + " unreadable: " + v.Detail);
                return null;
            }
            if (had != null && ReferenceEquals(had.Thing, v.Value)) return had;
            ISwitch s = _switchOf(v.Value);
            if (s == null && _said.Add("no switch", path.ToString()))
                Log.Line(_who + ": " + _key + " " + path + " reads a " + v.Value.GetType().FullName + ", neither a Behaviour nor a renderer feature, so it is left as it is");
            return s;
        }

        private void TurnOff(ISwitch s, MemberPath path)
        {
            s.On = false;
            if (!_held.Exists(o => ReferenceEquals(o.Thing, s.Thing))) _held.Add(s);
            if (_off.Exists(o => ReferenceEquals(o.Thing, s.Thing))) return;
            _off.Add(s);
            Log.Line(_who + ": " + s.Thing.GetType().FullName + " on " + s.Name + " turned off (" + _key + " " + path + "), " + _why);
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
