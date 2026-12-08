// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Reflection;
using HarmonyLib;
using UnityEngine;

namespace UniversalHeadTracking.Unity
{
    /// <summary>
    /// Called by native/unity on its own thread for a Unity 4 game. Nothing Unity may be touched
    /// off the main thread, and Unity 4.3 has none of the static callbacks the Unity host arms
    /// there (Camera.onPreCull, Canvas.willRenderCanvases), so this patches the one engine method
    /// every OnGUI goes through, GUIUtility.BeginGUI: the first call builds the <see cref="Host"/>,
    /// and every later one rebuilds it if a scene load took it out. A game with no OnGUI never
    /// starts the host.
    /// </summary>
    public static class Entry
    {
        private const string HarmonyId = "headstart.unity.legacy.entry";

        private static string _backendDir;
        private static string _settingsPath;
        private static string _exePath;
        private static bool _starting;
        private static bool _failed;

        /// <summary>Called by the native bootstrap, as the Unity host's Entry.Start is.</summary>
        public static void Start(string backendDir, string settingsPath, string exePath)
        {
            Log.Open();
            try
            {
                _backendDir = backendDir;
                _settingsPath = settingsPath;
                _exePath = exePath;
                Log.Line("backend: settings in " + settingsPath);
                Log.Line("backend: legacy managed host " + Assembly.GetExecutingAssembly().GetName().Version + " on " + Environment.Version + ", for Unity 4");
                MethodInfo beginGui = typeof(GUIUtility).GetMethod("BeginGUI", BindingFlags.NonPublic | BindingFlags.Static)
                    ?? throw new MissingMethodException("UnityEngine.GUIUtility", "BeginGUI");
                new Harmony(HarmonyId).Patch(beginGui, postfix: new HarmonyMethod(typeof(Entry).GetMethod(nameof(OnMainThread), BindingFlags.NonPublic | BindingFlags.Static)));
                Log.Line("backend: the host starts at the game's first OnGUI (GUIUtility.BeginGUI)");
            }
            catch (Exception e)
            {
                Log.Line("FATAL: " + e);
                throw;
            }
        }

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
