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
        private readonly PropertyInfo _post;
        private readonly FieldInfo _renderer;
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
            _post = data.GetProperty("renderPostProcessing");
            _renderer = data.GetField("m_RendererIndex", BindingFlags.NonPublic | BindingFlags.Instance);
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

        /// <summary>Those stacked over `under` that draw, in their order.</summary>
        public List<Camera> Over(Camera under)
        {
            var over = new List<Camera>();
            Component data = _stack == null ? null : under.GetComponent(_stack.DeclaringType);
            if (data == null || !(_stack.GetValue(data) is List<Camera> stack)) return over;
            foreach (Camera c in stack)
            {
                if (c != null && Engine.ActiveAndEnabled(c) && DrawnWithAnother(c)) over.Add(c);
            }
            return over;
        }

        /// <summary>Whether it runs post-processing.</summary>
        public bool Post(Camera cam)
        {
            Component data = _post == null ? null : cam.GetComponent(_post.DeclaringType);
            return data != null && (bool)_post.GetValue(data, null);
        }

        /// <summary>Stacks `over` on a camera of ours, in place of what was there.</summary>
        public void Stack(Camera ours, List<Camera> over)
        {
            Type type = _stack.DeclaringType;
            Component data = ours.GetComponent(type) ?? ours.gameObject.AddComponent(type);
            // URP stacks only what draws with a renderer of the same kind.
            _renderer?.SetValue(data, _renderer.GetValue(over[0].GetComponent(type)));
            var stack = (List<Camera>)_stack.GetValue(data);
            if (stack == null) _stack.SetValue(data, stack = new List<Camera>());
            stack.Clear();
            stack.AddRange(over);
        }

        /// <summary>
        /// Before `under` is drawn with Camera.Render: gives those stacked over it their canvases. For a camera that is
        /// not drawn after all they would still be there in the next frame, and be drawn twice.
        /// </summary>
        public void EmitCanvases(Camera under)
        {
            if (_emitCanvases == null) return;
            foreach (Camera c in Over(under)) _emitCanvases(c);
        }
    }
}
