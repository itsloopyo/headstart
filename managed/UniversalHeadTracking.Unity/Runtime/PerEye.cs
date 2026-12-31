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
    /// a set of their own. per_eye_textures: the same for the textures that such a component leaves with all shaders and reads
    /// its last picture from. per_eye_restart: fields that the game puts another object in when it drops that picture; the
    /// right eye drops its own then, and goes on from the left eye's, as when it is first drawn. [vr] glass_fields: those that the two eyes share and the glass has a set of its own for.
    /// </summary>
    internal sealed class PerEye
    {
        private sealed class Kind
        {
            public string Name;
            public Type Type;
            /// <summary>The fields that lead from the component to the object with the fields, or none.</summary>
            public readonly List<FieldInfo> Into = new List<FieldInfo>();
            public readonly HashSet<string> Said = new HashSet<string>();
            public readonly List<string> Names = new List<string>();
            public readonly List<FieldInfo> Fields = new List<FieldInfo>();
            public readonly List<FieldInfo> Restart = new List<FieldInfo>();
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
        private readonly OwnGlobals _rightTextures;
        private readonly OwnGlobals _glassTextures;
        private readonly List<string> _restart;
        private bool _found;

        public PerEye(List<string> fields, List<string> textures, List<string> restart, List<string> glassFields, TypeIndex types)
        {
            if (textures.Count > 0)
            {
                _rightTextures = Textures(textures);
                _glassTextures = Textures(textures);
            }
            _types = types;
            _restart = restart;
            _kinds = Kinds(fields);
            _glassKinds = Kinds(glassFields);
        }

        private static OwnGlobals Textures(List<string> names)
        {
            var get = (Func<string, Texture>)Delegate.CreateDelegate(typeof(Func<string, Texture>), typeof(Shader).GetMethod("GetGlobalTexture", new[] { typeof(string) }));
            var set = (Action<string, Texture>)Delegate.CreateDelegate(typeof(Action<string, Texture>), typeof(Shader).GetMethod("SetGlobalTexture", new[] { typeof(string), typeof(Texture) }));
            return new OwnGlobals(names, n => get(n), (n, t) => set(n, (Texture)t), MemberPath.IsNull,
                n => Log.Line("stereo: [stereo] per_eye_textures " + n + ": all shaders have no such texture after the components in per_eye have drawn"));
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
        public void TakeRight(List<Camera> cameras)
        {
            if (Take(_kinds, cameras, _rights, true, "stereo: [stereo] per_eye", "each eye")) _rightTextures?.Clear();
            _rightTextures?.Take();
        }

        /// <summary>Both eyes are drawn, and `cameras` are about to draw what is seen through a glass.</summary>
        public void TakeGlass(List<Camera> cameras)
        {
            GiveBack();
            if (Take(_kinds, cameras, _glasses, true, "stereo: [stereo] per_eye", "the glass")) _glassTextures?.Clear();
            Take(_glassKinds, cameras, _glasses, false, "vr: [vr] glass_fields", "the glass");
            _glassTextures?.Take();
        }

        // Whether a set was made.
        private bool Take(List<Kind> kinds, List<Camera> cameras, List<Set> sets, bool fromLeft, string key, string what)
        {
            if (kinds.Count == 0) return false;
            if (!_found) Find();
            bool made = false;
            for (int i = sets.Count - 1; i >= 0; i--)
            {
                if (!kinds.Contains(sets[i].Of)) continue;
                if (!MemberPath.IsNull(sets[i].From) && ReferenceEquals(Holder(sets[i].Of, sets[i].From), sets[i].Fields.On) && !sets[i].Fields.Outdated) continue;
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
                        own = new OwnFields(on, kind.Fields, fromLeft, kind.Restart);
                        made = true;
                        sets.Add(new Set { Of = kind, From = from, Fields = own });
                        if (!kind.Said.Contains(what)) Log.Line(key + ": " + kind.Name + " on camera " + c.name + " has its " + string.Join(", ", kind.Names.ToArray()) + " for " + what);
                        kind.Said.Add(what);
                    }
                    // Two cameras' components may hold the same object.
                    if (!own.Put) own.Swap();
                }
            }
            return made;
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
            _rightTextures?.GiveBack(_rights.Exists(s => s.Fields.Put && s.From is Behaviour b && !MemberPath.IsNull(b) && b.enabled));
            _glassTextures?.GiveBack(false);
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
            _rightTextures?.Clear();
            _glassTextures?.Clear();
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
            foreach (string path in _restart)
            {
                int dot = path.LastIndexOf('.');
                Kind kind = _kinds.Find(k => k.Name == path.Substring(0, dot));
                FieldInfo f = kind.Type == null ? null : OwnFields.Find(kind.Type, path.Substring(dot + 1));
                if (f != null) kind.Restart.Add(f);
                else Log.Line("stereo: [stereo] per_eye_restart " + path + ": there is no such field");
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
