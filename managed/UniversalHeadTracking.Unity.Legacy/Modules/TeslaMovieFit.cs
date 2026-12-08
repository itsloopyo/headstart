// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Reflection;
using HarmonyLib;
using UnityEngine;

namespace UniversalHeadTracking.Unity.Runtime.Modules
{
    /// <summary>
    /// Tesla Effect's movies drawn whole on a screen wider than they are. VideoPlayer.OnGUI draws
    /// the Bink movie (2048x1024 in every .bk2 the game ships) at the screen's width while the
    /// game's Wide Screen Video setting is on (its default), and at the screen's height while it
    /// is off. At the screen's width a 2:1 movie on a 32:9 screen is taller than the screen, so
    /// its top and bottom are cut off. While the screen is wider than the movie, the setting is
    /// read as off for the draw, which puts the movie at the screen's height with bars at the
    /// sides, and put back after it (a finalizer, so a draw that throws puts it back too).
    /// </summary>
    [Module("unity.tesla.movie_fit")]
    public sealed class TeslaMovieFit : Module
    {
        private const string HarmonyId = "headstart.unity.tesla.movie_fit";

        private readonly Harmony _harmony = new Harmony(HarmonyId);

        private static FieldInfo _movieWidth;
        private static FieldInfo _movieHeight;
        private static bool _fitting;

        public override void Start()
        {
            Context.Reader.OnlyKeys(Context.Settings, "[[module]] unity.tesla.movie_fit", "name");
            Type player = GameType("VideoPlayer");
            Field(player, "m_bViewWideScreen");
            Type movie = Field(player, "Movie").FieldType;
            _movieWidth = Field(movie, "BinkWidth");
            _movieHeight = Field(movie, "BinkHeight");
            MethodInfo onGui = player.GetMethod("OnGUI", BindingFlags.Instance | BindingFlags.NonPublic | BindingFlags.Public | BindingFlags.DeclaredOnly)
                ?? throw new MissingMethodException("VideoPlayer", "OnGUI");
            _harmony.Patch(onGui,
                prefix: new HarmonyMethod(typeof(TeslaMovieFit).GetMethod(nameof(BeforeDraw), BindingFlags.NonPublic | BindingFlags.Static)),
                finalizer: new HarmonyMethod(typeof(TeslaMovieFit).GetMethod(nameof(AfterDraw), BindingFlags.NonPublic | BindingFlags.Static)));
        }

        public override void Dispose() => _harmony.UnpatchAll(HarmonyId);

        private static void BeforeDraw(object ___Movie, ref bool ___m_bViewWideScreen, out bool __state)
        {
            __state = ___m_bViewWideScreen;
            if (!___m_bViewWideScreen) return;
            int width = (int)_movieWidth.GetValue(___Movie);
            int height = (int)_movieHeight.GetValue(___Movie);
            bool fit = (long)Screen.width * height > (long)Screen.height * width;
            if (fit != _fitting)
            {
                _fitting = fit;
                Log.Line(fit
                    ? "movies: the screen (" + Screen.width + "x" + Screen.height + ") is wider than the movie (" + width + "x" + height + "), so it is drawn at the screen's height with bars at the sides"
                    : "movies: drawn at the screen's width again (" + Screen.width + "x" + Screen.height + ", movie " + width + "x" + height + ")");
            }
            if (fit) ___m_bViewWideScreen = false;
        }

        private static void AfterDraw(ref bool ___m_bViewWideScreen, bool __state) => ___m_bViewWideScreen = __state;
    }
}
