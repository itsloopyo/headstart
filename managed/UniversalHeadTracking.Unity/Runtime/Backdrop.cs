// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections;
using System.Collections.Generic;
using System.Globalization;
using System.Reflection;
using UniversalHeadTracking.Unity.Profiles;
using UnityEngine;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>
    /// [backdrop]: for the renders the head pose is on, what a head turn sees past the game's flat
    /// backdrop. The camera clears to the sky's colour rather than its own, and copies of the
    /// backdrop's meshes, hinged to their side edges and folded toward the camera, carry the
    /// picture on round the turn. Both go on as the pose goes on and come off as it comes off, so
    /// every other render sees the game's own.
    /// </summary>
    public sealed class Backdrop
    {
        // Not in the stubs the host builds against; there in every Unity the host supports.
        private static readonly PropertyInfo SharedMaterials = typeof(Renderer).GetProperty("sharedMaterials");

        // Found again by name, so a host rebuilt after a scene load takes up the copies its
        // predecessor made rather than adding more.
        private const string LeftName = "HeadStart backdrop fold left";
        private const string RightName = "HeadStart backdrop fold right";

        // The share of a far clip by which a projection's far plane may differ from it and still be at it.
        private const float FarTolerance = 1e-3f;

        private readonly BackdropSection _section;
        private readonly TypeIndex _types;
        private readonly IPathRoots _roots;
        private readonly SaidOnce<string> _logged = new SaidOnce<string>();
        private readonly SaidOnce<int> _loggedFor = new SaidOnce<int>();
        private readonly Dictionary<Camera, Color> _own = new Dictionary<Camera, Color>();
        private readonly Dictionary<Transform, List<Fold>> _folds = new Dictionary<Transform, List<Fold>>();
        private readonly List<Transform> _gone = new List<Transform>();
        private readonly List<Camera> _deadCameras = new List<Camera>();
        // The backdrops `meshes` read this frame; read once a frame however many cameras render.
        private readonly List<Transform> _backdrops = new List<Transform>();
        private int _backdropsFrame = -1;
        // The copies each camera turned on, so its pose coming off turns off only those.
        private readonly Dictionary<Camera, List<Fold>> _shown = new Dictionary<Camera, List<Fold>>();
        private readonly Dictionary<Camera, Far> _far = new Dictionary<Camera, Far>();

        // A camera's own far clip, and its own projection where the far plane had to be written
        // into one the game set itself; that goes back only if nothing has set another since.
        private struct Far
        {
            public float Clip;
            public bool Written;
            public Matrix4x4 Projection;
            public Matrix4x4 NonJittered;
            public Matrix4x4 Drawn;
        }

        private sealed class Fold
        {
            public MeshRenderer Renderer;
            public MeshFilter Filter;
            public MeshRenderer Left, Right;
            public MeshFilter LeftFilter, RightFilter;
            // The mesh the copies were last placed for.
            public Mesh Placed;
            public Material[] Materials;
            // Cameras the copies are on for; they are turned off when the last pose comes off.
            public int Users;
        }

        public Backdrop(BackdropSection section, TypeIndex types, IPathRoots roots)
        {
            if (section.Meshes != null && SharedMaterials == null)
                throw new InvalidOperationException("UnityEngine.Renderer has no sharedMaterials in this Unity build, so [backdrop] meshes cannot be copied");
            _section = section;
            _types = types;
            _roots = roots;
        }

        /// <summary>Follows the pose on and off `rig`'s camera.</summary>
        public void Attach(CameraRig rig)
        {
            rig.Applied += () => On(rig.Camera);
            rig.Undoing += () => Off(rig.Camera);
        }

        private void On(Camera cam)
        {
            if (_section.ClearColor != null) ClearToSky(cam);
            if (_section.FarClipM > 0) Reach(cam);
            if (_section.Meshes != null) ShowFolds(cam);
        }

        // Taken off in the opposite order it went on.
        private void Off(Camera cam)
        {
            if (_shown.TryGetValue(cam, out List<Fold> shown)) HideFolds(shown);
            Unreach(cam);
            if (!_own.TryGetValue(cam, out Color own)) return;
            _own.Remove(cam);
            if (!MemberPath.IsNull(cam)) cam.backgroundColor = own;
        }

        private void ClearToSky(Camera cam)
        {
            if (_own.ContainsKey(cam)) return;
            if (cam.clearFlags != CameraClearFlags.SolidColor)
            {
                if (_loggedFor.Add("flags", cam.GetInstanceID()))
                    Log.Line("backdrop: camera " + cam.name + " clears by " + cam.clearFlags + ", not to a colour, so its clear is left as the game has it");
                return;
            }
            PathValue v = _section.ClearColor.Evaluate(_roots, _types);
            if (!v.Ok)
            {
                if (_logged.Add("color", v.Detail)) Log.Line("backdrop: clear_color " + _section.ClearColor + " unreadable: " + v.Detail);
                return;
            }
            if (!(v.Value is Color sky))
                throw new InvalidOperationException("[backdrop] clear_color " + _section.ClearColor + " reads a " + v.Value.GetType().FullName + ", not a UnityEngine.Color");
            Color own = cam.backgroundColor;
            _own[cam] = own;
            cam.backgroundColor = new Color(sky.r, sky.g, sky.b, own.a);
            if (_loggedFor.Add("on", cam.GetInstanceID()))
                Log.Line(string.Format(CultureInfo.InvariantCulture,
                    "backdrop: camera {0} clears to {1:0.000} {2:0.000} {3:0.000} (red, green, blue) from {4} while the head pose is on, in place of {5:0.000} {6:0.000} {7:0.000}",
                    cam.name, sky.r, sky.g, sky.b, _section.ClearColor, own.r, own.g, own.b));
        }

        private void Reach(Camera cam)
        {
            float far = (float)_section.FarClipM;
            if (_far.ContainsKey(cam) || cam.farClipPlane >= far || cam.orthographic) return;
            var f = new Far { Clip = cam.farClipPlane };
            Matrix4x4 own = cam.projectionMatrix;
            cam.farClipPlane = far;
            if (FarDiffers(cam.projectionMatrix, far))
            {
                // A projection the game set itself stays as set when the far clip changes. Where it
                // is a plain perspective at the game's far clip, the far plane is written into it.
                if (FarDiffers(own, f.Clip))
                {
                    cam.farClipPlane = f.Clip;
                    if (_loggedFor.Add("own projection", cam.GetInstanceID()))
                        Log.Line("backdrop: camera " + cam.name + " draws through a projection of the game's own whose far plane is not its far clip, so far_clip_m leaves it");
                    return;
                }
                f.Written = true;
                f.Projection = own;
                f.Drawn = WithFar(own, far);
                cam.projectionMatrix = f.Drawn;
                if (CameraRig.SetNonJittered != null)
                {
                    f.NonJittered = CameraRig.GetNonJittered(cam);
                    CameraRig.SetNonJittered(cam, WithFar(f.NonJittered, far));
                }
            }
            _far[cam] = f;
            if (_loggedFor.Add("far", cam.GetInstanceID()))
                Log.Line(string.Format(CultureInfo.InvariantCulture,
                    "backdrop: camera {0} draws to {1:0.#} m in place of {2:0.#} m while the head pose is on{3}",
                    cam.name, far, f.Clip, f.Written ? ", written into the projection the game set" : ""));
        }

        private void Unreach(Camera cam)
        {
            if (!_far.TryGetValue(cam, out Far f)) return;
            _far.Remove(cam);
            if (MemberPath.IsNull(cam)) return;
            if (f.Written && cam.projectionMatrix == f.Drawn)
            {
                cam.projectionMatrix = f.Projection;
                if (CameraRig.SetNonJittered != null) CameraRig.SetNonJittered(cam, f.NonJittered);
            }
            cam.farClipPlane = f.Clip;
        }

        private static bool FarDiffers(Matrix4x4 projection, float far) =>
            Mathf.Abs(CameraRig.ProjectionFar(projection) - far) > far * FarTolerance;

        // The projection with its far plane at `far` and its own near plane.
        private static Matrix4x4 WithFar(Matrix4x4 p, float far)
        {
            float near = CameraRig.ProjectionNear(p);
            p.m22 = -(far + near) / (far - near);
            p.m23 = -2f * far * near / (far - near);
            return p;
        }

        private void ShowFolds(Camera cam)
        {
            if (_backdropsFrame != Time.frameCount)
            {
                _backdropsFrame = Time.frameCount;
                ReadBackdrops();
            }
            if (!_shown.TryGetValue(cam, out List<Fold> shown))
            {
                shown = new List<Fold>();
                _shown.Add(cam, shown);
            }
            foreach (Transform root in _backdrops)
            {
                if (MemberPath.IsNull(root)) continue;
                foreach (Fold f in _folds[root])
                {
                    if (Show(f, cam)) shown.Add(f);
                }
            }
        }

        // Turns a fold's copies on for `cam`, placed and dressed as the mesh they copy is now; false
        // when that mesh is gone, off or not drawn by the camera.
        private bool Show(Fold f, Camera cam)
        {
            if (MemberPath.IsNull(f.Renderer) || MemberPath.IsNull(f.Filter) || MemberPath.IsNull(f.Left) || MemberPath.IsNull(f.Right)) return false;
            if (!f.Renderer.enabled || !f.Renderer.gameObject.activeInHierarchy) return false;
            int layer = f.Renderer.gameObject.layer;
            if ((cam.cullingMask & (1 << layer)) == 0) return false;
            Mesh mesh = f.Filter.sharedMesh;
            if (MemberPath.IsNull(mesh)) return false;
            if (!ReferenceEquals(mesh, f.Placed)) Place(f, mesh);
            f.Left.gameObject.layer = layer;
            f.Right.gameObject.layer = layer;
            var materials = (Material[])SharedMaterials.GetValue(f.Renderer, null);
            if (!SameMaterials(materials, f.Materials))
            {
                f.Materials = materials;
                SharedMaterials.SetValue(f.Left, materials, null);
                SharedMaterials.SetValue(f.Right, materials, null);
            }
            if (f.Users++ == 0)
            {
                f.Left.enabled = true;
                f.Right.enabled = true;
            }
            return true;
        }

        private static void HideFolds(List<Fold> shown)
        {
            foreach (Fold f in shown)
            {
                if (--f.Users > 0) continue;
                if (!MemberPath.IsNull(f.Left)) f.Left.enabled = false;
                if (!MemberPath.IsNull(f.Right)) f.Right.enabled = false;
            }
            shown.Clear();
        }

        private void ReadBackdrops()
        {
            LetGoOfDeadCameras();
            _backdrops.Clear();
            ForgetDestroyedBackdrops();

            PathValue v = _section.Meshes.Evaluate(_roots, _types);
            if (!v.Ok)
            {
                if (v.Status != PathStatus.Null && _logged.Add("meshes", v.Detail)) Log.Line("backdrop: meshes " + _section.Meshes + " unreadable: " + v.Detail);
                return;
            }
            if (v.Value is IEnumerable list && !(v.Value is Component))
            {
                foreach (object o in list) ReadBackdrop(o);
            }
            else
            {
                ReadBackdrop(v.Value);
            }
        }

        // The rig never takes the pose off a camera destroyed while posed, so the copies it
        // had on are let go here.
        private void LetGoOfDeadCameras()
        {
            _deadCameras.Clear();
            foreach (KeyValuePair<Camera, List<Fold>> e in _shown)
            {
                if (MemberPath.IsNull(e.Key)) _deadCameras.Add(e.Key);
            }
            foreach (Camera c in _deadCameras)
            {
                HideFolds(_shown[c]);
                _shown.Remove(c);
            }
        }

        private void ForgetDestroyedBackdrops()
        {
            _gone.Clear();
            foreach (Transform t in _folds.Keys)
            {
                if (MemberPath.IsNull(t)) _gone.Add(t);
            }
            foreach (Transform t in _gone) _folds.Remove(t);
        }

        private void ReadBackdrop(object value)
        {
            if (MemberPath.IsNull(value)) return;
            Transform root = Gates.TransformOf(value);
            if (root == null)
                throw new InvalidOperationException("[backdrop] meshes " + _section.Meshes + " reads a " + value.GetType().FullName + ", not a GameObject, Component or Transform");
            if (!_folds.ContainsKey(root)) _folds.Add(root, FoldsUnder(root));
            _backdrops.Add(root);
        }

        private static bool SameMaterials(Material[] a, Material[] b)
        {
            if (b == null || a.Length != b.Length) return false;
            for (int i = 0; i < a.Length; i++)
            {
                if (!ReferenceEquals(a[i], b[i])) return false;
            }
            return true;
        }

        // Every MeshRenderer on or under `root` with its copies, made now or taken up from a host
        // before this one.
        private List<Fold> FoldsUnder(Transform root)
        {
            var folds = new List<Fold>();
            foreach (MeshRenderer r in root.GetComponentsInChildren<MeshRenderer>(true))
            {
                string name = r.gameObject.name;
                if (name == LeftName || name == RightName) continue;
                MeshFilter filter = r.GetComponent<MeshFilter>();
                if (filter == null) continue;
                var f = new Fold { Renderer = r, Filter = filter };
                f.Left = Copy(r, LeftName, out f.LeftFilter);
                f.Right = Copy(r, RightName, out f.RightFilter);
                folds.Add(f);
            }
            Log.Line("backdrop: " + folds.Count + " mesh" + (folds.Count == 1 ? "" : "es") + " under " + root.name +
                     " get copies folded " + _section.FoldDeg.ToString("0.#", CultureInfo.InvariantCulture) + " degrees at each side edge, drawn while the head pose is on");
            return folds;
        }

        private static MeshRenderer Copy(MeshRenderer of, string name, out MeshFilter filter)
        {
            Transform parent = of.transform;
            Transform existing = parent.Find(name);
            if (existing != null)
            {
                filter = existing.GetComponent<MeshFilter>();
                MeshRenderer taken = existing.GetComponent<MeshRenderer>();
                // A host that went away with the pose on left it on.
                taken.enabled = false;
                return taken;
            }
            var go = new GameObject(name);
            go.layer = of.gameObject.layer;
            Engine.ParentKeepingLocal(go.transform, parent);
            filter = go.AddComponent<MeshFilter>();
            MeshRenderer r = go.AddComponent<MeshRenderer>();
            Engine.CastNoShadows(r);
            r.enabled = false;
            return r;
        }

        // Each copy is the mesh turned about its own up axis by FoldDeg toward the camera (-z) and
        // moved so that its far edge meets the original's edge on that side, where the picture
        // that repeats across the original runs on.
        private void Place(Fold f, Mesh mesh)
        {
            f.Placed = mesh;
            f.LeftFilter.sharedMesh = mesh;
            f.RightFilter.sharedMesh = mesh;
            Bounds b = mesh.bounds;
            float deg = (float)_section.FoldDeg;
            var min = new Vector3(b.min.x, 0f, b.center.z);
            var max = new Vector3(b.max.x, 0f, b.center.z);
            Quaternion right = Quaternion.Euler(0f, deg, 0f);
            Quaternion left = Quaternion.Euler(0f, -deg, 0f);
            Transform r = f.Right.transform;
            r.localRotation = right;
            r.localPosition = max - right * min;
            r.localScale = Vector3.one;
            Transform l = f.Left.transform;
            l.localRotation = left;
            l.localPosition = min - left * max;
            l.localScale = Vector3.one;
        }
    }
}
