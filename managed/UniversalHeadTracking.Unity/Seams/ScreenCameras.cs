// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System.Collections.Generic;
using System.Reflection;
using UniversalHeadTracking.Unity.Runtime;
using UnityEngine;

namespace UniversalHeadTracking.Unity
{
    /// <summary>
    /// The cameras that draw to the screen this frame, in the order they draw, and which of them are flat: the
    /// HUD's, or a background's. What is changed on them for a frame is put back by <see cref="GiveBack"/>.
    /// </summary>
    internal sealed class ScreenCameras
    {
        private const int UiLayerOnly = 1 << 5;

        // Camera.allowHDR since Unity 5.6, Camera.hdr before it.
        private static readonly PropertyInfo Hdr = typeof(Camera).GetProperty("allowHDR") ?? typeof(Camera).GetProperty("hdr");

        public readonly List<Camera> All = new List<Camera>();
        public readonly List<float> Depths = new List<float>();
        public readonly List<bool> Flat = new List<bool>();
        private readonly List<ScreenCell> _views = new List<ScreenCell>();
        // HUD cameras that draw over the whole scene for this frame.
        private readonly List<Raised> _raised = new List<Raised>();
        // HUD cameras whose HDR was on: an HDR buffer has no alpha, so their layer would have no cover.
        private readonly List<Camera> _hdr = new List<Camera>();
        // Off for the game's own frame.
        private readonly List<Camera> _resting = new List<Camera>();
        private Camera _clear;

        private struct Raised
        {
            public Camera Camera;
            public float Was, To;
        }

        /// <summary>The camera that clears the screen in the place of those that rest, or null.</summary>
        public Camera Clear => _clear;

        /// <summary>Some cameras rest.</summary>
        public bool Rests => _resting.Count > 0;

        /// <summary>The cameras with depth draw one scene across the screen.</summary>
        public bool OnePicture { get; private set; }

        /// <summary>3D can give what the cameras with depth draw its depth.</summary>
        public bool HasDepth { get; private set; }

        /// <summary>Reads them again, `ours` left out.</summary>
        public void Collect(Camera ours = null)
        {
            All.Clear();
            Depths.Clear();
            Flat.Clear();
            _views.Clear();
            foreach (Camera c in Camera.allCameras)
            {
                if (ReferenceEquals(c, ours) || ReferenceEquals(c, _clear) || c.targetTexture != null || Engine.OnOtherDisplay(c)) continue;
                int at = All.Count;
                while (at > 0 && Depths[at - 1] > c.depth) at--;
                All.Insert(at, c);
                Depths.Insert(at, c.depth);
                bool flat = IsFlat(c);
                Flat.Insert(at, flat);
                if (flat) continue;
                Rect view = c.rect;
                _views.Add(new ScreenCell(view.x, view.y, view.width, view.height));
            }
            OnePicture = StereoLayers.OnePicture(_views);
            HasDepth = OnePicture || StereoLayers.Stacked(_views);
        }

        public static bool IsFlat(Camera c) => c.orthographic || c.cullingMask == UiLayerOnly;

        public void RaiseHud()
        {
            for (int at; (at = StereoLayers.HudUnderScene(Depths, Flat, out float over)) >= 0;)
            {
                Camera c = All[at];
                _raised.Add(new Raised { Camera = c, Was = c.depth, To = over });
                c.depth = over;
                All.RemoveAt(at);
                Depths.RemoveAt(at);
                Flat.RemoveAt(at);
                int to = Depths.Count;
                while (Depths[to - 1] > over) to--;
                All.Insert(to, c);
                Depths.Insert(to, over);
                Flat.Insert(to, true);
            }
        }

        public static void WithoutHdr(Camera c) => Hdr.SetValue(c, false, null);

        public void TakeOffHdr(Camera c)
        {
            if (!(bool)Hdr.GetValue(c, null)) return;
            WithoutHdr(c);
            _hdr.Add(c);
        }

        /// <summary>Has cameras draw nothing until Wake.</summary>
        public void Rest(List<Camera> cameras)
        {
            foreach (Camera c in cameras)
            {
                if (!c.enabled) continue;
                c.enabled = false;
                _resting.Add(c);
            }
        }

        /// <summary>Clears the screen in the place of the cameras that rest, to nothing, until Wake.</summary>
        public void ClearAt(float depth, Transform under)
        {
            if (_clear == null) _clear = MakeClear(under);
            _clear.depth = depth;
            _clear.enabled = true;
            // It comes too late to draw in this frame, but nothing else has drawn yet either.
            if (!Engine.TickBeforeCameras) RenderTextures.ClearScreen();
        }

        private static Camera MakeClear(Transform under)
        {
            var go = new GameObject("Headstart clear");
            go.hideFlags = HideFlags.HideAndDontSave;
            Engine.ParentKeepingLocal(go.transform, under);
            var c = (Camera)go.AddComponent(typeof(Camera));
            c.enabled = false;
            c.clearFlags = CameraClearFlags.SolidColor;
            c.backgroundColor = new Color(0f, 0f, 0f, 0f);
            c.cullingMask = 0;
            c.orthographic = true;
            WithoutHdr(c);
            return c;
        }

        public void Wake()
        {
            foreach (Camera c in _resting)
            {
                if (c != null) c.enabled = true;
            }
            _resting.Clear();
            if (_clear != null) _clear.enabled = false;
        }

        /// <summary>Lets go of the camera ClearAt made.</summary>
        public void Drop()
        {
            if (_clear != null) UnityEngine.Object.Destroy(_clear.gameObject);
            _clear = null;
        }

        /// <summary>What the game has for itself between two frames.</summary>
        public void GiveBack()
        {
            Wake();
            foreach (Raised r in _raised)
            {
                if (r.Camera != null && r.Camera.depth == r.To) r.Camera.depth = r.Was;
            }
            _raised.Clear();
            foreach (Camera c in _hdr)
            {
                if (c != null) Hdr.SetValue(c, true, null);
            }
            _hdr.Clear();
        }
    }
}
