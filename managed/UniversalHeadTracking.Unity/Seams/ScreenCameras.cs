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

        private struct Raised
        {
            public Camera Camera;
            public float Was, To;
        }

        /// <summary>The cameras with depth draw one scene across the screen.</summary>
        public bool OnePicture { get; private set; }

        /// <summary>Reads them again, `ours` left out.</summary>
        public void Collect(Camera ours)
        {
            All.Clear();
            Depths.Clear();
            Flat.Clear();
            _views.Clear();
            foreach (Camera c in Camera.allCameras)
            {
                if (ReferenceEquals(c, ours) || c.targetTexture != null || c.targetDisplay != 0) continue;
                int at = All.Count;
                while (at > 0 && Depths[at - 1] > c.depth) at--;
                All.Insert(at, c);
                Depths.Insert(at, c.depth);
                bool flat = c.orthographic || c.cullingMask == UiLayerOnly;
                Flat.Insert(at, flat);
                if (flat) continue;
                Rect view = c.rect;
                _views.Add(new ScreenCell(view.x, view.y, view.width, view.height));
            }
            OnePicture = StereoLayers.OnePicture(_views);
        }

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

        /// <summary>What the game has for itself between two frames.</summary>
        public void GiveBack()
        {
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
