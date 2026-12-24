// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using System.Reflection;
using UniversalHeadTracking.Unity.Profiles;
using UnityEngine;

namespace UniversalHeadTracking.Unity
{
    /// <summary>URP's cameras that draw over another one's picture, with that one and never by themselves.</summary>
    internal sealed class CameraStacks
    {
        // UniversalAdditionalCameraData.renderType, null without a URP that stacks cameras.
        private readonly PropertyInfo _type;
        // The cameras stacked over one.
        private readonly FieldInfo _stack;
        // Gives a camera the canvases it shows, which Unity does itself for a frame's cameras and for the one that
        // Camera.Render draws, and not for those stacked over that one. Null without a stack to do it for.
        private readonly Action<Camera> _emitCanvases;

        /// <param name="who">What the log's lines start with.</param>
        public CameraStacks(TypeIndex types, string who)
        {
            Type data = types.Find("UnityEngine.Rendering.Universal.UniversalAdditionalCameraData");
            _type = data?.GetProperty("renderType");
            if (_type == null) return;
            _stack = data.GetField("m_Cameras", BindingFlags.NonPublic | BindingFlags.Instance);
            MethodInfo emit = typeof(Camera).Assembly.GetType("UnityEngine.Rendering.ScriptableRenderContext")
                ?.GetMethod("EmitGeometryForCamera", new[] { typeof(Camera) });
            if (_stack != null && emit != null) _emitCanvases = (Action<Camera>)Delegate.CreateDelegate(typeof(Action<Camera>), emit);
            else Log.Line(who + ": this Unity cannot give a stacked camera its canvases again, so what they show is in the first picture of a frame alone");
        }

        public bool DrawnWithAnother(Camera cam)
        {
            if (_type == null) return false;
            Component data = cam.GetComponent(_type.DeclaringType);
            return data != null && _type.GetValue(data, null).ToString() == "Overlay";
        }

        /// <summary>
        /// Before `under` is drawn with Camera.Render: gives those stacked over it their canvases. For a camera that is
        /// not drawn after all they would still be there in the next frame, and be drawn twice.
        /// </summary>
        public void EmitCanvases(Camera under)
        {
            if (_emitCanvases == null) return;
            Component data = under.GetComponent(_stack.DeclaringType);
            if (data == null || !(_stack.GetValue(data) is List<Camera> stack)) return;
            foreach (Camera c in stack)
            {
                if (c != null && c.isActiveAndEnabled && DrawnWithAnother(c)) _emitCanvases(c);
            }
        }
    }
}
