// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using UniversalHeadTracking.Unity.Profiles;
using UniversalHeadTracking.Unity.Runtime;
using UnityEngine;

namespace UniversalHeadTracking.Unity
{
    /// <summary>
    /// 3D needs a point on Unity's render thread to take the picture at (GL.IssuePluginEvent with a
    /// callback, Unity 5.2), so a Unity 4 game has none and <see cref="Create"/> answers null.
    /// </summary>
    internal sealed class Stereo
    {
        private Stereo() { }

        public Func<Camera, bool> FarLayer;
        public Action<List<Camera>> AddIntoTextures;
        public IComposer Composer;
        public PerEye PerEye;

        public static Stereo Create(StereoSection section, Transform under, TypeIndex types)
        {
            Log.Feature("stereo", section.Off ?? "the game is on Unity 4, which 3D does not reach");
            return null;
        }

        public bool On => false;
        public bool Failed => false;
        public bool ByHand => false;
        public bool KeepsView => false;
        public void BeginFrame(Func<List<Camera>> hudCameras, float screenAt) { }
        public bool AtRightEye(Camera cam, out float move, out float screenAt)
        {
            move = screenAt = 0f;
            return false;
        }
        public void Rest() { }
        public void AimAt(float x, float y, float distance) { }
        public void BeforeCamera(Camera cam) { }
        public void AfterCamera(Camera cam) { }
        public void EndOfFrame(Host host) { }
        public void Fail(Exception e) { }
        public void Dispose() { }
    }
}
