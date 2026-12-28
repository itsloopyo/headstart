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
    /// A Unity 4 game says nowhere on its render thread that a picture is drawn (Stereo), so no headset gets one, and
    /// VR is never up.
    /// </summary>
    internal sealed class Vr
    {
        public struct Glass
        {
            public Vector3 From, Aim;
            public Quaternion Turn;
            public float Field;
        }

        public Vr(Transform under, TypeIndex types, Func<string> refusal) { }

        public IComposer Composer { set { } }
        public PerEye PerEye { set { } }
        public bool Centred { set { } }
        public bool FlatDetail { set { } }
        public bool Up => false;
        public bool KnowsHead => false;
        public bool GlassUp => false;
        public float GlassAway => throw new NotSupportedException();
        public Vector3 Head => Vector3.zero;
        public bool BeginFrame() => false;
        public bool TakeScene(CameraRig rig, List<Camera> hudCameras) => false;
        public bool LookAgain() => false;
        public void ShowWorld(bool aimed, Vector3 aim) { }
        public void ShowScreen() { }
        public void GiveBack() { }
        public void DrawnFlat() { }
        public void TakePace() { }
        public void Fail(Exception e) { }
        public void Dispose() { }

        public Func<float, float, Matrix4x4> Lens(int eye) => throw new NotSupportedException();
        public CameraRig.Sight SightOf(bool hud, Vector3 from, Quaternion level, float scale) => throw new NotSupportedException();
        public bool StillDraws(CameraRig rig) => throw new NotSupportedException();
        public bool DrawEyes(CameraRig rig, Vector3 from, Quaternion level, Vector3 lean, float scale, Glass? glass, Action eachEye) => throw new NotSupportedException();
        public static float GlassField(float field, bool through, bool aiming, float setting) => throw new NotSupportedException();
        public void BeforeCamera(Camera cam) => throw new NotSupportedException();
        public static string RefusePipeline(string name) => throw new NotSupportedException();
        public static Quaternion Level(Quaternion camera, Vector3 up, bool hasAim) => throw new NotSupportedException();

        public static void StandOn(Transform ground) { }
    }
}
