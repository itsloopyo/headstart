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
    /// [stereo] per_eye: the fields in which a component on a camera of the scene keeps its last picture and where it was
    /// seen from. The left eye goes on from what the game has there, and the right eye and what is seen through a glass each from
    /// a set of their own.
    /// </summary>
    internal sealed class PerEye
    {
        private sealed class Kind
        {
            public string Name;
            public Type Type;
            public readonly List<string> Names = new List<string>();
            public readonly List<FieldInfo> Fields = new List<FieldInfo>();
        }

        private readonly TypeIndex _types;
        private readonly List<Kind> _kinds = new List<Kind>();
        private readonly List<OwnFields> _rights = new List<OwnFields>();
        private readonly List<OwnFields> _glasses = new List<OwnFields>();
        private bool _found;

        public PerEye(List<string> fields, TypeIndex types)
        {
            _types = types;
            foreach (string field in fields)
            {
                int dot = field.LastIndexOf('.');
                string name = field.Substring(0, dot);
                Kind kind = _kinds.Find(k => k.Name == name);
                if (kind == null) _kinds.Add(kind = new Kind { Name = name });
                kind.Names.Add(field.Substring(dot + 1));
            }
        }

        /// <summary>The right eye is about to be drawn by `cameras`.</summary>
        public void TakeRight(List<Camera> cameras) => Take(cameras, _rights, "each eye");

        /// <summary>Both eyes are drawn, and `cameras` are about to draw what is seen through a glass.</summary>
        public void TakeGlass(List<Camera> cameras)
        {
            GiveBack();
            Take(cameras, _glasses, "the glass");
        }

        private void Take(List<Camera> cameras, List<OwnFields> sets, string what)
        {
            if (_kinds.Count == 0) return;
            if (!_found) Find();
            for (int i = sets.Count - 1; i >= 0; i--)
            {
                if (!MemberPath.IsNull(sets[i].On)) continue;
                Release(sets[i]);
                sets.RemoveAt(i);
            }
            foreach (Kind kind in _kinds)
            {
                if (kind.Fields.Count == 0) continue;
                foreach (Camera c in cameras)
                {
                    Component on = c == null ? null : c.GetComponent(kind.Type);
                    if (on == null) continue;
                    OwnFields own = null;
                    foreach (OwnFields s in sets)
                    {
                        if (ReferenceEquals(s.On, on)) own = s;
                    }
                    if (own == null)
                    {
                        sets.Add(own = new OwnFields(on, kind.Fields));
                        Log.Line("stereo: [stereo] per_eye: " + kind.Name + " on camera " + c.name + " has its " + string.Join(", ", kind.Names.ToArray()) + " for " + what);
                    }
                    own.Swap();
                }
            }
        }

        /// <summary>What the last set was taken for is drawn, or what drew it threw.</summary>
        public void GiveBack()
        {
            foreach (List<OwnFields> sets in new[] { _rights, _glasses })
            {
                foreach (OwnFields s in sets)
                {
                    if (s.Put) s.Swap();
                }
            }
        }

        /// <summary>No eye is drawn any more.</summary>
        public void Drop()
        {
            GiveBack();
            foreach (List<OwnFields> sets in new[] { _rights, _glasses })
            {
                foreach (OwnFields s in sets) Release(s);
                sets.Clear();
            }
        }

        private void Find()
        {
            _found = true;
            foreach (Kind kind in _kinds)
            {
                kind.Type = _types.Find(kind.Name);
                foreach (string name in kind.Names)
                {
                    FieldInfo f = kind.Type == null ? null : OwnFields.Find(kind.Type, name);
                    if (f != null) kind.Fields.Add(f);
                    else Log.Line("stereo: [stereo] per_eye " + kind.Name + "." + name + (kind.Type == null ? ": there is no such type" : ": there is no such field"));
                }
            }
        }

        // The game's code made them for that picture, and nothing else knows of them.
        private static void Release(OwnFields own)
        {
            foreach (object value in own.Values)
            {
                if (value is Array all)
                {
                    foreach (object one in all) Release(one);
                }
                else Release(value);
            }
        }

        private static void Release(object value)
        {
            if (value is RenderTexture t && t != null) UnityEngine.Object.Destroy(t);
        }
    }
}
