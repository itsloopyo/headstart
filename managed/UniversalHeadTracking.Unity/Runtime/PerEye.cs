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
    /// a set of their own. [vr] glass_fields: those that the two eyes share and the glass has a set of its own for.
    /// </summary>
    internal sealed class PerEye
    {
        private sealed class Kind
        {
            public string Name;
            public Type Type;
            /// <summary>The fields that lead from the component to the object with the fields, or none.</summary>
            public readonly List<FieldInfo> Into = new List<FieldInfo>();
            public readonly List<string> Names = new List<string>();
            public readonly List<FieldInfo> Fields = new List<FieldInfo>();
        }

        private sealed class Set
        {
            public Kind Of;
            public Component From;
            public OwnFields Fields;
        }

        private readonly TypeIndex _types;
        private readonly List<Kind> _kinds;
        private readonly List<Kind> _glassKinds;
        private readonly List<Set> _rights = new List<Set>();
        private readonly List<Set> _glasses = new List<Set>();
        private bool _found;

        public PerEye(List<string> fields, List<string> glassFields, TypeIndex types)
        {
            _types = types;
            _kinds = Kinds(fields);
            _glassKinds = Kinds(glassFields);
        }

        private static List<Kind> Kinds(List<string> fields)
        {
            var kinds = new List<Kind>();
            foreach (string field in fields)
            {
                int dot = field.LastIndexOf('.');
                string name = field.Substring(0, dot);
                Kind kind = kinds.Find(k => k.Name == name);
                if (kind == null) kinds.Add(kind = new Kind { Name = name });
                kind.Names.Add(field.Substring(dot + 1));
            }
            return kinds;
        }

        /// <summary>The right eye is about to be drawn by `cameras`.</summary>
        public void TakeRight(List<Camera> cameras) => Take(_kinds, cameras, _rights, "stereo: [stereo] per_eye", "each eye");

        /// <summary>Both eyes are drawn, and `cameras` are about to draw what is seen through a glass.</summary>
        public void TakeGlass(List<Camera> cameras)
        {
            GiveBack();
            Take(_kinds, cameras, _glasses, "stereo: [stereo] per_eye", "the glass");
            Take(_glassKinds, cameras, _glasses, "vr: [vr] glass_fields", "the glass");
        }

        private void Take(List<Kind> kinds, List<Camera> cameras, List<Set> sets, string key, string what)
        {
            if (kinds.Count == 0) return;
            if (!_found) Find();
            for (int i = sets.Count - 1; i >= 0; i--)
            {
                if (!MemberPath.IsNull(sets[i].From) && ReferenceEquals(Holder(sets[i].Of, sets[i].From), sets[i].Fields.On)) continue;
                Release(sets[i].Fields);
                sets.RemoveAt(i);
            }
            foreach (Kind kind in kinds)
            {
                if (kind.Fields.Count == 0) continue;
                foreach (Camera c in cameras)
                {
                    Component from = c == null ? null : c.GetComponent(kind.Type);
                    if (from == null) continue;
                    object on = Holder(kind, from);
                    if (on == null) continue;
                    OwnFields own = null;
                    foreach (Set s in sets)
                    {
                        if (s.Of == kind && ReferenceEquals(s.Fields.On, on)) own = s.Fields;
                    }
                    if (own == null)
                    {
                        own = new OwnFields(on, kind.Fields);
                        sets.Add(new Set { Of = kind, From = from, Fields = own });
                        Log.Line(key + ": " + kind.Name + " on camera " + c.name + " has its " + string.Join(", ", kind.Names.ToArray()) + " for " + what);
                    }
                    // Two cameras' components may hold the same object.
                    if (!own.Put) own.Swap();
                }
            }
        }

        private static object Holder(Kind kind, Component from)
        {
            object on = from;
            foreach (FieldInfo f in kind.Into) on = on == null ? null : f.GetValue(on);
            return on;
        }

        /// <summary>What the last set was taken for is drawn, or what drew it threw.</summary>
        public void GiveBack()
        {
            foreach (List<Set> sets in new[] { _rights, _glasses })
            {
                foreach (Set s in sets)
                {
                    if (s.Fields.Put) s.Fields.Swap();
                }
            }
        }

        /// <summary>No eye is drawn any more.</summary>
        public void Drop()
        {
            GiveBack();
            foreach (List<Set> sets in new[] { _rights, _glasses })
            {
                foreach (Set s in sets) Release(s.Fields);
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
            foreach (Kind kind in _glassKinds)
            {
                Type holder = OwnFields.Holder(kind.Name, _types.Find, kind.Into, out kind.Type);
                foreach (string name in kind.Names)
                {
                    FieldInfo f = holder == null ? null : OwnFields.Find(holder, name);
                    if (f == null) Log.Line("vr: [vr] glass_fields " + kind.Name + "." + name + ": there is no such field on a type of the game's, or it is in a struct");
                    else if (_kinds.Exists(k => k.Fields.Contains(f)) || _glassKinds.Exists(k => k.Fields.Contains(f))) Log.Line("vr: [vr] glass_fields " + kind.Name + "." + name + ": the glass has its own of that already");
                    else kind.Fields.Add(f);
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
            if ((value is RenderTexture || value is Mesh) && !MemberPath.IsNull(value)) UnityEngine.Object.Destroy((UnityEngine.Object)value);
        }
    }
}
