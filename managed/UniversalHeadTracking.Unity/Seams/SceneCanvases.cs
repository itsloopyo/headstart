// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using UnityEngine;

namespace UniversalHeadTracking.Unity
{
    /// <summary>
    /// The canvases that the scene's own cameras draw (Screen Space - Camera). Unity puts such a one in front of its
    /// camera anew for each picture, so both eyes would see it in the same place: as far off as the horizon, and turning
    /// with the head in a headset. While a picture is drawn by hand they stand in the world, where they are put.
    /// </summary>
    internal sealed class SceneCanvases
    {
        internal sealed class One
        {
            public Canvas Canvas;
            public Transform Transform;
            public Camera On;
            /// <summary>How far in front of its camera the game has it.</summary>
            public float Reach;
            /// <summary>Which way is right in the picture the game itself had drawn, in the world.</summary>
            public Vector3 Right;
            /// <summary>The first entry of its camera's projection in that picture.</summary>
            public float Across;
            /// <summary>How wide it is in the world. Unity goes by the lens its camera has at that moment, which with
            /// hold = "frame" is not the one the game draws with.</summary>
            public float Wide;
            public Vector3 Position, Scale;
            public Quaternion Rotation;
        }

        // The Unity assemblies this is built against have neither.
        private static readonly Func<Canvas, bool> IsRoot = Getter<bool>("isRootCanvas");
        private static readonly Func<Canvas, float> PlaneDistance = Getter<float>("planeDistance");

        private readonly LoadedCanvases _loaded = new LoadedCanvases();
        private readonly List<One> _on = new List<One>();
        private bool _lifted;

        private static Func<Canvas, T> Getter<T>(string name) =>
            (Func<Canvas, T>)Delegate.CreateDelegate(typeof(Func<Canvas, T>), typeof(Canvas).GetProperty(name).GetGetMethod());

        public void Find(List<Camera> cameras)
        {
            _on.Clear();
            foreach (Canvas c in _loaded.Now())
            {
                if (c == null || !c.isActiveAndEnabled || c.renderMode != RenderMode.ScreenSpaceCamera || !IsRoot(c)) continue;
                Camera on = c.worldCamera;
                float reach = PlaneDistance(c);
                if (reach > 0f && on != null && cameras.Contains(on)) _on.Add(new One { Canvas = c, Transform = c.transform, On = on, Reach = reach, Across = on.projectionMatrix.m00 });
            }
        }

        /// <summary>The camera is about to draw the game's own picture, with the head pose and the field of view it draws at on it.</summary>
        public void Drawing(Camera cam)
        {
            foreach (One o in _on)
            {
                if (!ReferenceEquals(o.On, cam)) continue;
                Matrix4x4 view = cam.worldToCameraMatrix;
                o.Right = new Vector3(view.m00, view.m01, view.m02);
                o.Across = cam.projectionMatrix.m00;
            }
        }

        /// <summary>Off their cameras until GiveBack, where they are.</summary>
        public List<One> Lift()
        {
            _on.RemoveAll(o => o.Canvas == null || o.On == null);
            _lifted = true;
            foreach (One o in _on)
            {
                o.Position = o.Transform.localPosition;
                o.Rotation = o.Transform.localRotation;
                o.Scale = o.Transform.localScale;
                o.Wide = ((RectTransform)o.Transform).rect.width * o.Transform.lossyScale.x;
                o.Canvas.renderMode = RenderMode.WorldSpace;
            }
            return _on;
        }

        public void GiveBack()
        {
            if (!_lifted) return;
            _lifted = false;
            foreach (One o in _on)
            {
                if (o.Canvas == null) continue;
                o.Canvas.renderMode = RenderMode.ScreenSpaceCamera;
                o.Transform.localPosition = o.Position;
                o.Transform.localRotation = o.Rotation;
                o.Transform.localScale = o.Scale;
            }
        }
    }
}
