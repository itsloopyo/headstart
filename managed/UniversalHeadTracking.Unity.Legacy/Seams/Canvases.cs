// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using UnityEngine;

namespace UniversalHeadTracking.Unity
{
    /// <summary>
    /// The Unity 4 host is built against Unity 4.3, which has no uGUI, so nothing is on a canvas. A crosshair is then an NGUI widget or a
    /// mesh, moved through its UI camera (ScreenElement); a profile that names uGUI elements is
    /// refused at load (Host.RefuseWhatTheEngineLacks), so nothing reaches the rest of this.
    /// </summary>
    internal static class Canvases
    {
        private const string NoUgui = "the Unity 4 host has no uGUI";

        public static bool OnCanvas(Transform t) => false;

        public static bool UnderCanvas(GameObject g) => false;

        public static Vector2 Anchored(Transform t) => throw new NotSupportedException(NoUgui);

        public static void SetAnchored(Transform t, Vector2 v) => throw new NotSupportedException(NoUgui);

        public static string ParentOffset(Transform t, Camera cam, Vector2 ndc, out float x, out float y) => throw new NotSupportedException(NoUgui);
    }

    internal static class HudPart
    {
        public static UniversalHeadTracking.Unity.Runtime.IHudPart Of(object value) => throw new NotSupportedException(NoVr);

        private const string NoVr = "the Unity 4 host has no VR";
    }

    internal sealed class CanvasElement
    {
        public CanvasElement(Func<GameObject> resolve, UniversalHeadTracking.Unity.Runtime.CameraRig rig, Action<string> log) => throw new NotSupportedException("[reticle] elements without ui_camera are uGUI, which the Unity 4 host does not have");

        public void ApplyNdcOffset(Vector2 ndc, Camera cam) => throw new NotSupportedException();

        public void Restore() => throw new NotSupportedException();

        public void AfterFrame(bool putBack) => throw new NotSupportedException();
    }
}
