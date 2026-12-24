// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Reflection;
using HarmonyLib;
using UnityEngine;

namespace UniversalHeadTracking.Unity.Runtime.Modules
{
    /// <summary>
    /// Portals inside a VR headset. A portal's picture is drawn by a camera of its own, placed by
    /// PortalHelper.PlacePortalCamera and laid over the doorway pixel for pixel, so it has to be drawn through the
    /// lens the player's camera is drawn through. The game gives it the straight one its field of view makes, and an
    /// eye's is lopsided. The effects drawn over a portal's picture are cut to the doorway and to the size of the
    /// window, which an eye's picture is larger than, so for an eye they are not cut (PortalManager.
    /// _MaybeLimitPostProcessingArea).
    /// </summary>
    [Module("unity.superliminal.portal_lens")]
    public sealed class SuperliminalPortalLens : Module
    {
        private const string HarmonyId = "headstart.unity.superliminal";

        private static SuperliminalPortalLens _instance;
        private readonly Harmony _harmony = new Harmony(HarmonyId);
        private FieldInfo _cut;

        public override void Start()
        {
            Context.Reader.OnlyKeys(Context.Settings, "[[module]] unity.superliminal.portal_lens", "name");
            try
            {
                Patch();
            }
            catch (Exception e) when (e is InvalidOperationException || e is MissingMemberException)
            {
                // Head tracking without a headset does without it.
                Log.Line("module: unity.superliminal.portal_lens does nothing, so portals look wrong in a VR headset: " + e.Message);
            }
        }

        private void Patch()
        {
            MethodInfo place = Method(GameType("PortalHelper"), "PlacePortalCamera");
            if (!Array.Exists(place.GetParameters(), p => p.Name == "exitPortalCamera" && p.ParameterType == typeof(Camera)))
                throw new MissingMethodException("PortalHelper", "PlacePortalCamera(... Camera exitPortalCamera ...)");
            Type manager = GameType("PortalManager");
            MethodInfo update = Method(manager, "LateUpdate");
            _cut = Field(manager, "OptimizePostProcessing");
            _instance = this;
            _harmony.Patch(place, postfix: Own(nameof(Placed)));
            _harmony.Patch(update, prefix: Own(nameof(Uncut)), finalizer: Own(nameof(CutAgain)));
        }

        private static HarmonyMethod Own(string name) => new HarmonyMethod(typeof(SuperliminalPortalLens).GetMethod(name, BindingFlags.NonPublic | BindingFlags.Static));

        public override void Dispose()
        {
            _instance = null;
            _harmony.UnpatchAll(HarmonyId);
        }

        private static void Placed(Camera exitPortalCamera)
        {
            CameraRig rig = _instance?.Context.Rig;
            if (rig != null && rig.DrawsEye) rig.SeeThroughEye(exitPortalCamera);
        }

        private static void Uncut(object __instance, out bool __state)
        {
            SuperliminalPortalLens self = _instance;
            __state = self != null && self.Context.Rig.DrawsEye && (bool)self._cut.GetValue(__instance);
            if (__state) self._cut.SetValue(__instance, false);
        }

        private static void CutAgain(object __instance, bool __state)
        {
            if (__state) _instance._cut.SetValue(__instance, true);
        }
    }
}
