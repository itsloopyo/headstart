// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System.Collections.Generic;
using System.Reflection;
using UniversalHeadTracking.Unity.Profiles;
using UnityEngine;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>
    /// The shadow of a head shrunk out of the first-person view ([first_person] shrink_head). A shrunk
    /// bone is shrunk in the shadow too, so every mesh on the head gets a copy that only casts a shadow
    /// and skins to stand-ins of the head's bones, which keep their size. The rest of the body's bones
    /// are the character's own. The copies live outside the character, where the game's own searches
    /// through its children do not find them.
    /// </summary>
    internal sealed class HeadShadow
    {
        private const float LookIntervalS = 1f;

        // By reflection: the Unity stubs this is built against do not carry them.
        private static readonly PropertyInfo Bones = typeof(SkinnedMeshRenderer).GetProperty("bones");
        private static readonly PropertyInfo RootBone = typeof(SkinnedMeshRenderer).GetProperty("rootBone");
        private static readonly PropertyInfo SkinnedMesh = typeof(SkinnedMeshRenderer).GetProperty("sharedMesh");
        private static readonly PropertyInfo Materials = typeof(Renderer).GetProperty("sharedMaterials");

        private struct Source
        {
            public Renderer Renderer;
            public Mesh Mesh;
        }

        private struct Copy
        {
            public Renderer Of;
            public Renderer Caster;
        }

        private readonly string _label;
        private Transform _head;
        private Vector3 _scale;
        // Stands where the head's parent is.
        private GameObject _neck;
        private readonly Dictionary<Transform, Transform> _standIns = new Dictionary<Transform, Transform>();
        private List<Source> _sources = new List<Source>();
        private readonly List<Copy> _copies = new List<Copy>();
        private float _nextLook;
        private bool _said;

        public HeadShadow(string label) => _label = label;

        /// <summary>Each frame the head is shrunk, after the game's animation. <paramref name="scale"/> is the head's own.</summary>
        public void Follow(Transform body, Transform head, Vector3 scale)
        {
            if (!Engine.CanCastOnlyShadows)
            {
                if (!_said) Log.Line(_label + "first person: this Unity has no renderer that only casts a shadow, so the shadow has no head");
                _said = true;
                return;
            }
            bool gone = false;
            foreach (Copy c in _copies) gone |= MemberPath.IsNull(c.Of);
            foreach (Transform t in _standIns.Keys) gone |= MemberPath.IsNull(t);
            if (gone || !ReferenceEquals(head, _head) || MemberPath.IsNull(_neck)) Drop();
            if (Engine.UnscaledTime >= _nextLook)
            {
                _nextLook = Engine.UnscaledTime + LookIntervalS;
                Look(body, head);
            }
            if (_neck == null) return;
            _scale = scale;
            Place();
        }

        public void Drop()
        {
            if (!MemberPath.IsNull(_neck))
            {
                // Destroy waits for the end of the frame.
                _neck.SetActive(false);
                Object.Destroy(_neck);
            }
            _neck = null;
            _head = null;
            _standIns.Clear();
            _sources.Clear();
            _copies.Clear();
            _nextLook = 0f;
        }

        // Once a second, as the game changes hair, helmets and clothes.
        private void Look(Transform body, Transform head)
        {
            List<Source> sources = SourcesOn(body, head);
            if (_neck != null && Same(sources, _sources))
            {
                foreach (Copy c in _copies) Materials.SetValue(c.Caster, Materials.GetValue(c.Of, null), null);
                return;
            }
            Drop();
            _nextLook = Engine.UnscaledTime + LookIntervalS;
            _head = head;
            _sources = sources;
            _neck = new GameObject("HeadStart head shadow");
            foreach (Source s in sources) CopyOf(s);
            if (_said) return;
            _said = true;
            Log.Line(_label + "first person: " + _copies.Count + " mesh(es) on " + head.name + " cast the shadow of the whole head");
        }

        private static List<Source> SourcesOn(Transform body, Transform head)
        {
            var sources = new List<Source>();
            // A model can stand apart from the body it is of (Risk of Rain 2's ModelLocator).
            Transform model = head.IsChildOf(body) ? body : Top(head);
            foreach (Renderer r in model.GetComponentsInChildren<Renderer>(true))
            {
                if (!Engine.CastsShadows(r)) continue;
                Mesh mesh = null;
                if (r is SkinnedMeshRenderer) mesh = (Mesh)SkinnedMesh.GetValue(r, null);
                else if (r is MeshRenderer && r.transform.IsChildOf(head))
                {
                    MeshFilter filter = r.GetComponent<MeshFilter>();
                    if (!MemberPath.IsNull(filter)) mesh = filter.sharedMesh;
                }
                if (!MemberPath.IsNull(mesh)) sources.Add(new Source { Renderer = r, Mesh = mesh });
            }
            return sources;
        }

        private static Transform Top(Transform t)
        {
            while (t.parent != null) t = t.parent;
            return t;
        }

        private static bool Same(List<Source> a, List<Source> b)
        {
            if (a.Count != b.Count) return false;
            for (int i = 0; i < a.Count; i++)
                if (!ReferenceEquals(a[i].Renderer, b[i].Renderer) || !ReferenceEquals(a[i].Mesh, b[i].Mesh)) return false;
            return true;
        }

        private void CopyOf(Source s)
        {
            Renderer caster;
            if (s.Renderer is SkinnedMeshRenderer)
            {
                Transform[] bones = StandInBones.In((Transform[])Bones.GetValue(s.Renderer, null), StandInFor);
                if (bones == null) return;
                SkinnedMeshRenderer skin = Under(_neck.transform, s.Renderer).AddComponent<SkinnedMeshRenderer>();
                SkinnedMesh.SetValue(skin, s.Mesh, null);
                Bones.SetValue(skin, bones, null);
                Transform root = (Transform)RootBone.GetValue(s.Renderer, null);
                if (!MemberPath.IsNull(root)) RootBone.SetValue(skin, StandInFor(root) ?? root, null);
                // Its bounds come from the skinned mesh, so the shadow is not culled by a shrunk body's.
                skin.updateWhenOffscreen = true;
                caster = skin;
            }
            else
            {
                GameObject o = Under(StandInFor(s.Renderer.transform), s.Renderer);
                o.AddComponent<MeshFilter>().sharedMesh = s.Mesh;
                caster = o.AddComponent<MeshRenderer>();
            }
            Materials.SetValue(caster, Materials.GetValue(s.Renderer, null), null);
            Engine.CastOnlyShadows(caster);
            _copies.Add(new Copy { Of = s.Renderer, Caster = caster });
        }

        private static GameObject Under(Transform parent, Renderer of)
        {
            var o = new GameObject(of.gameObject.name) { layer = of.gameObject.layer };
            Engine.ParentKeepingLocal(o.transform, parent);
            return o;
        }

        // Null for a transform that is not the head or under it.
        private Transform StandInFor(Transform t)
        {
            if (MemberPath.IsNull(t) || !t.IsChildOf(_head)) return null;
            if (_standIns.TryGetValue(t, out Transform known)) return known;
            Transform parent = ReferenceEquals(t, _head) ? _neck.transform : StandInFor(t.parent);
            Transform made = new GameObject(t.name).transform;
            Engine.ParentKeepingLocal(made, parent);
            _standIns.Add(t, made);
            return made;
        }

        /// <summary>
        /// Puts the stand-ins where the head is now. Called again as a camera is about to draw: a game that
        /// moves the character after the host's LateUpdate would leave them a frame behind its body.
        /// </summary>
        public void Place()
        {
            if (_neck == null || MemberPath.IsNull(_head)) return;
            foreach (Copy c in _copies) c.Caster.enabled = !MemberPath.IsNull(c.Of) && c.Of.enabled && c.Of.gameObject.activeInHierarchy;
            Transform neck = _head.parent;
            _neck.transform.position = neck.position;
            _neck.transform.rotation = neck.rotation;
            _neck.transform.localScale = neck.lossyScale;
            foreach (KeyValuePair<Transform, Transform> kv in _standIns)
            {
                if (MemberPath.IsNull(kv.Key)) continue;
                kv.Value.localPosition = kv.Key.localPosition;
                kv.Value.localRotation = kv.Key.localRotation;
                kv.Value.localScale = ReferenceEquals(kv.Key, _head) ? _scale : kv.Key.localScale;
            }
        }
    }
}
