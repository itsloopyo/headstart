// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Reflection;
using UnityEngine;

namespace UniversalHeadTracking.Unity
{
    /// <summary>What of RenderTexture the stubs the host builds against lack.</summary>
    internal static class RenderTextures
    {
        private static readonly PropertyInfo Active = typeof(RenderTexture).GetProperty("active", BindingFlags.Public | BindingFlags.Static);

        private delegate void ClearBound(bool depth, bool color, Color to);
        private delegate void SetViewport(Rect to);
        private static readonly ClearBound Clear = Bind<ClearBound>(typeof(GL), "Clear");
        private static readonly SetViewport Viewport = Bind<SetViewport>(typeof(GL), "Viewport");

        /// <summary>Has Unity bind the game's screen, and resolve the texture that was drawn into before.</summary>
        public static void BindScreen() => Active.SetValue(null, null, null);

        /// <summary>Has Unity bind a texture, as a camera that draws into it does.</summary>
        public static void Bind(RenderTexture texture) => Active.SetValue(null, texture, null);

        /// <summary>Whether this Unity has what ClearBoundScreen takes: a build of a game leaves out what the game has no use for.</summary>
        public static bool ClearsScreen => Clear != null && Viewport != null;

        /// <summary>Leaves nothing on the screen.</summary>
        public static void ClearScreen()
        {
            BindScreen();
            ClearBoundScreen(new Color(0f, 0f, 0f, 0f));
        }

        /// <summary>All of the screen, once it is bound.</summary>
        public static void ClearBoundScreen(Color to)
        {
            // It clears no more than the viewport, which is still that of the last camera.
            Viewport(new Rect(0f, 0f, Screen.width, Screen.height));
            Clear(true, true, to);
        }

        private static readonly MethodInfo Copies = typeof(Camera).Assembly.GetType("UnityEngine.Graphics").GetMethod("Blit", new[] { typeof(Texture), typeof(RenderTexture) });

        /// <summary>Copies all of a texture over all of another.</summary>
        public static void Copy(RenderTexture from, RenderTexture to) => Copies.Invoke(null, new object[] { from, to });

        private static readonly MethodInfo Draws = typeof(Camera).Assembly.GetType("UnityEngine.Graphics").GetMethod("DrawTexture", new[] { typeof(Rect), typeof(Texture) });

        /// <summary>Lays a texture over a part of the screen, in shares of it from the bottom left.</summary>
        public static void Show(RenderTexture picture, Rect part)
        {
            if (Mathf.Abs(part.width - 1f) * Screen.width < 1f && Mathf.Abs(part.height - 1f) * Screen.height < 1f)
            {
                Copy(picture, null);
                return;
            }
            if (Draws == null) throw new MissingMethodException("UnityEngine.Graphics", "DrawTexture(Rect, Texture)");
            BindScreen();
            Viewport(new Rect(0f, 0f, Screen.width, Screen.height));
            GL.PushMatrix();
            GL.LoadPixelMatrix();
            // It goes from the top of the texture down, and this matrix goes up.
            Draws.Invoke(null, new object[] { new Rect(part.x * Screen.width, part.yMax * Screen.height, part.width * Screen.width, -part.height * Screen.height), picture });
            GL.PopMatrix();
        }

        private delegate void CopyRegion(RenderTexture from, int fromElement, int fromMip, int x, int y, int width, int height, RenderTexture to, int toElement, int toMip, int toX, int toY);
        private static readonly CopyRegion Region = Bind<CopyRegion>(typeof(Camera).Assembly.GetType("UnityEngine.Graphics"), "CopyTexture");

        /// <summary>Copies pixels from one place of a texture to another's of the same format.</summary>
        public static void CopyPart(RenderTexture from, int x, int y, int width, int height, RenderTexture to, int toX, int toY) => Region(from, 0, 0, x, y, width, height, to, 0, 0, toX, toY);

        /// <summary>The static method of that name that `T` can call, null without one.</summary>
        public static T Bind<T>(Type on, string method) where T : class
        {
            if (on == null) return null;
            foreach (MethodInfo m in on.GetMethods(BindingFlags.Public | BindingFlags.Static))
            {
                if (m.Name != method) continue;
                Delegate d = Delegate.CreateDelegate(typeof(T), m, false);
                if (d != null) return d as T;
            }
            return null;
        }

        /// <summary>A texture to draw into, holding what would go to a monitor, and its Direct3D one.</summary>
        public static RenderTexture Make(int width, int height, int depthBits, int samples, out IntPtr native)
        {
            var made = (RenderTexture)Activator.CreateInstance(typeof(RenderTexture), width, height, depthBits);
            made.hideFlags = HideFlags.HideAndDontSave;
            if (samples > 1) typeof(RenderTexture).GetProperty("antiAliasing").SetValue(made, samples, null);
            // It has no Direct3D texture until it is created.
            typeof(RenderTexture).GetMethod("Create", Type.EmptyTypes).Invoke(made, null);
            native = Native(made);
            if (native == IntPtr.Zero) throw new InvalidOperationException("Unity made no texture of " + width + " x " + height);
            return made;
        }

        /// <summary>The Direct3D texture. Waits for the render thread.</summary>
        public static IntPtr Native(UnityEngine.Object texture) => (IntPtr)typeof(Texture).GetMethod("GetNativeTexturePtr", Type.EmptyTypes).Invoke(texture, null);
    }
}
