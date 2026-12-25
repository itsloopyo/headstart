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
    /// seen from. The left eye goes on from what the game has there, and the right eye from a set of its own.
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
        public void TakeRight(List<Camera> cameras)
        {
            if (_kinds.Count == 0) return;
            if (!_found) Find();
            for (int i = _rights.Count - 1; i >= 0; i--)
            {
                if (!MemberPath.IsNull(_rights[i].On)) continue;
                Release(_rights[i]);
                _rights.RemoveAt(i);
            }
            foreach (Kind kind in _kinds)
            {
                if (kind.Fields.Count == 0) continue;
                foreach (Camera c in cameras)
                {
                    Component on = c == null ? null : c.GetComponent(kind.Type);
                    if (on == null) continue;
                    OwnFields right = null;
                    foreach (OwnFields r in _rights)
                    {
                        if (ReferenceEquals(r.On, on)) right = r;
                    }
                    if (right == null)
                    {
                        _rights.Add(right = new OwnFields(on, kind.Fields));
                        Log.Line("stereo: [stereo] per_eye: " + kind.Name + " on camera " + c.name + " has its " + string.Join(", ", kind.Names.ToArray()) + " for each eye");
                    }
                    right.Swap();
                }
            }
        }

        /// <summary>The right eye is drawn, or what drew it threw.</summary>
        public void GiveBack()
        {
            foreach (OwnFields r in _rights)
            {
                if (r.Put) r.Swap();
            }
        }

        /// <summary>No eye is drawn any more.</summary>
        public void Drop()
        {
            if (_rights.Count == 0) return;
            GiveBack();
            foreach (OwnFields r in _rights) Release(r);
            _rights.Clear();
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

        // The game's code made them for the right eye, and nothing else knows of them.
        private static void Release(OwnFields right)
        {
            foreach (object value in right.Values)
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
