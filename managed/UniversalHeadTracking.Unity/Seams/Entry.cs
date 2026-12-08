// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Reflection;
using UnityEngine;

namespace UniversalHeadTracking.Unity
{
    /// <summary>
    /// Called by native/unity on its own thread, attached to the game's root domain. Nothing
    /// Unity may be touched off the main thread, so this only arms callbacks the engine raises
    /// on its main thread; the first one to fire builds the <see cref="Host"/>, and every later
    /// one rebuilds it if a scene load took it out.
    /// </summary>
    public static class Entry
    {
        private static string _backendDir;
        private static string _settingsPath;
        private static string _exePath;
        private static bool _starting;
        private static bool _failed;

        /// <summary>Called by the native bootstrap. <paramref name="settingsPath"/> is this game's
        /// settings file, in the folder native/common/src/paths.h gives. <paramref name="exePath"/> is
        /// the game's exe as native's GetModuleFileName gives it (less any \\?\ prefix), which picks the profile.</summary>
        public static void Start(string backendDir, string settingsPath, string exePath)
        {
            Log.Open();
            try
            {
                _backendDir = backendDir;
                _settingsPath = settingsPath;
                _exePath = exePath;
                Log.Line("backend: settings in " + settingsPath);
                Log.Line("backend: managed host " + Assembly.GetExecutingAssembly().GetName().Version + " on " + Environment.Version);
                Camera.onPreCull = (Camera.CameraCallback)Delegate.Combine(Camera.onPreCull, new Camera.CameraCallback(OnCamera));
                Canvas.willRenderCanvases += OnMainThread;
                // Unity 2017.1 and later: raised every frame whatever the render pipeline.
                EventInfo beforeRender = typeof(Application).GetEvent("onBeforeRender", BindingFlags.Public | BindingFlags.Static);
                if (beforeRender != null)
                    beforeRender.AddEventHandler(null, Delegate.CreateDelegate(beforeRender.EventHandlerType, typeof(Entry), nameof(OnMainThread)));
            }
            catch (Exception e)
            {
                Log.Line("FATAL: " + e);
                throw;
            }
        }

        private static void OnCamera(Camera camera) => OnMainThread();

        private static void OnMainThread()
        {
            if (_failed || _starting || Host.Instance != null) return;
            _starting = true;
            try
            {
                Host.Create(_backendDir, _settingsPath, _exePath);
            }
            catch (Exception e)
            {
                // The last word: nothing retries into the same exception every frame.
                Log.Line("FATAL: " + e);
                _failed = true;
            }
            finally
            {
                _starting = false;
            }
        }
    }
}
