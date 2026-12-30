// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Reflection;
using UnityEngine;

namespace UniversalHeadTracking.Unity
{
    /// <summary>
    /// The engine calls the shared host makes that Unity 4 does not have, each straight through
    /// to Unity here. The legacy host (UniversalHeadTracking.Unity.Legacy) compiles the same shared
    /// files with its own Seams/Engine.cs, which does each with what Unity 4 has.
    /// </summary>
    internal static class Engine
    {
        public static float UnscaledTime => Time.unscaledTime;

        public static float UnscaledDeltaTime => Time.unscaledDeltaTime;

        public static bool ActiveAndEnabled(Behaviour b) => b.isActiveAndEnabled;

        /// <summary>It draws to a second monitor's window.</summary>
        public static bool OnOtherDisplay(Camera c) => c.targetDisplay != 0;

        /// <summary>Whether a camera that is turned on at the frame tick still draws in that frame.</summary>
        public static bool TickBeforeCameras => true;

        public static T InParent<T>(Component c) where T : Component => c.GetComponentInParent<T>();

        /// <summary>Parents <paramref name="child"/> keeping its local position, rotation and scale.</summary>
        public static void ParentKeepingLocal(Transform child, Transform parent) => child.SetParent(parent, false);

        public static void CastNoShadows(Renderer r) => r.shadowCastingMode = UnityEngine.Rendering.ShadowCastingMode.Off;

        public static bool CanCastOnlyShadows => true;

        public static bool CastsShadows(Renderer r) => r.shadowCastingMode != UnityEngine.Rendering.ShadowCastingMode.Off;

        public static void CastOnlyShadows(Renderer r) => r.shadowCastingMode = UnityEngine.Rendering.ShadowCastingMode.ShadowsOnly;

        public static int Raycast(Vector3 origin, Vector3 direction, RaycastHit[] hits, float distance, int mask, bool triggers) =>
            Physics.RaycastNonAlloc(origin, direction, hits, distance, mask, triggers ? QueryTriggerInteraction.Collide : QueryTriggerInteraction.Ignore);

        public static int SphereCastSolid(Vector3 origin, float radius, Vector3 direction, RaycastHit[] hits, float distance, int mask) =>
            Physics.SphereCastNonAlloc(origin, radius, direction, hits, distance, mask, QueryTriggerInteraction.Ignore);

        // Not in the stubs the host builds against; there in every Unity the host supports.
        private delegate int OverlapSphereNonAlloc(Vector3 position, float radius, Collider[] results, int layerMask, QueryTriggerInteraction triggers);
        private static OverlapSphereNonAlloc _overlapSphere;

        public static int OverlapSphereSolid(Vector3 at, float reach, Collider[] results, int mask)
        {
            if (_overlapSphere == null)
                _overlapSphere = (OverlapSphereNonAlloc)Delegate.CreateDelegate(
                    typeof(OverlapSphereNonAlloc),
                    typeof(Physics).GetMethod("OverlapSphereNonAlloc", new[] { typeof(Vector3), typeof(float), typeof(Collider[]), typeof(int), typeof(QueryTriggerInteraction) })
                    ?? throw new MissingMethodException("Physics", "OverlapSphereNonAlloc"));
            return _overlapSphere(at, reach, results, mask, QueryTriggerInteraction.Ignore);
        }

        public static bool CursorVisible
        {
            get => Cursor.visible;
            set => Cursor.visible = value;
        }

        public static bool CursorLocked => Cursor.lockState == CursorLockMode.Locked;

        /// <summary>Locks the cursor; returns how it was, for <see cref="RestoreCursorLock"/>.</summary>
        public static int LockCursor()
        {
            int was = (int)Cursor.lockState;
            Cursor.lockState = CursorLockMode.Locked;
            return was;
        }

        public static void RestoreCursorLock(int was) => Cursor.lockState = (CursorLockMode)was;

        // SceneManager arrived in Unity 5.3; before it the loaded level's name is
        // Application.loadedLevelName. Null only where a Unity has neither.
        public static Func<string> SceneName()
        {
            Type sm = Type.GetType("UnityEngine.SceneManagement.SceneManager, UnityEngine.CoreModule") ??
                      Type.GetType("UnityEngine.SceneManagement.SceneManager, UnityEngine");
            MethodInfo active = sm?.GetMethod("GetActiveScene", BindingFlags.Public | BindingFlags.Static);
            if (active != null)
            {
                PropertyInfo name = active.ReturnType.GetProperty("name");
                return () => (string)name.GetValue(active.Invoke(null, null), null);
            }
            PropertyInfo level = typeof(Application).GetProperty("loadedLevelName", BindingFlags.Public | BindingFlags.Static);
            if (level == null) return null;
            Log.Line("gate: this Unity has no SceneManager; the scene is read from Application.loadedLevelName");
            return () => (string)level.GetValue(null, null);
        }
    }
}
