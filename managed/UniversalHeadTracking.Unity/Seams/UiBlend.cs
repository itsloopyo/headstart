// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Reflection;
using UniversalHeadTracking.Unity.Runtime;
using UnityEngine;

namespace UniversalHeadTracking.Unity
{
    /// <summary>
    /// How this Unity's own UI material leaves its cover in a picture's alpha. Older ones blend colour
    /// and alpha alike by (source alpha, 1 - source alpha), which writes the cover times itself; newer
    /// ones write the cover. Seen by drawing once with it at half cover. A game built without Unity's UI
    /// shader draws its HUD with a kit of its own (The Forest's NGUI), and those blend as the older ones do.
    /// </summary>
    internal static class UiBlend
    {
        private const float Far = 1e6f;

        public static bool AlphaSquared()
        {
            var ui = (Material)Call(typeof(Canvas), null, "GetDefaultCanvasMaterial");
            // What stands in for a shader that is not in the build is not supported either.
            if (!(bool)typeof(Shader).GetProperty("isSupported").GetValue(ui.shader, null))
            {
                Log.Line("3d: the game is built without Unity's UI shader, so its HUD is taken to leave its cover's square in alpha");
                return true;
            }
            // Before Unity 2018 it always cuts the UI to _ClipRect, which each canvas sets for what it draws and
            // which is empty outside one.
            var open = new Material(ui);
            Call(typeof(Material), open, "SetVector", "_ClipRect", new Vector4(-Far, -Far, Far, Far));
            var target = (RenderTexture)Activator.CreateInstance(typeof(RenderTexture), 4, 4, 0);
            var read = new Texture2D(4, 4, TextureFormat.ARGB32, false);
            PropertyInfo active = typeof(RenderTexture).GetProperty("active", BindingFlags.Public | BindingFlags.Static);
            object before = active.GetValue(null, null);
            try
            {
                active.SetValue(null, target, null);
                Call(typeof(GL), null, "Clear", true, true, new Color(0f, 0f, 0f, 0f));
                GL.PushMatrix();
                GL.LoadOrtho();
                Call(typeof(Material), open, "SetPass", 0);
                GL.Begin(GL.QUADS);
                GL.Color(new Color(1f, 1f, 1f, 0.5f));
                GL.Vertex3(0f, 0f, 0f);
                GL.Vertex3(0f, 1f, 0f);
                GL.Vertex3(1f, 1f, 0f);
                GL.Vertex3(1f, 0f, 0f);
                GL.End();
                GL.PopMatrix();
                Call(typeof(Texture2D), read, "ReadPixels", new Rect(0f, 0f, 4f, 4f), 0, 0);
            }
            finally
            {
                active.SetValue(null, before, null);
                UnityEngine.Object.Destroy(target);
                UnityEngine.Object.Destroy(open);
            }
            float cover = read.GetPixel(1, 1).a;
            UnityEngine.Object.Destroy(read);
            bool squared = StereoLayers.CoverSquared(cover);
            Log.Line("3d: the UI drawn at half cover leaves " + cover.ToString("0.00") + " in alpha, " + (squared ? "its square" : "the cover itself"));
            return squared;
        }

        private static object Call(Type type, object on, string method, params object[] arguments)
        {
            Type[] takes = Array.ConvertAll(arguments, a => a.GetType());
            MethodInfo m = type.GetMethod(method, takes) ?? throw new MissingMethodException(type.FullName, method);
            return m.Invoke(on, arguments);
        }
    }
}
