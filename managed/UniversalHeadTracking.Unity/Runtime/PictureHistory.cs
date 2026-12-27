// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Reflection;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>
    /// Tells an image effect that compares each picture's camera with the last one's, as CameraMotionBlur does, by the
    /// matrix it keeps from then: in itself, or in a class of its game's that it is made of. Shown the turned camera,
    /// it would blur the whole picture as the head turns.
    /// </summary>
    internal static class PictureHistory
    {
        private static readonly string[] Then = { "prev", "last" };

        public static bool KeptBy(Type effect)
        {
            for (Type t = effect; t != null && t.Assembly == effect.Assembly; t = t.BaseType)
            {
                foreach (FieldInfo f in FieldsOf(t))
                {
                    if (IsOldMatrix(f)) return true;
                    if (!f.FieldType.IsClass || f.FieldType.Assembly != effect.Assembly) continue;
                    if (Array.Exists(FieldsOf(f.FieldType), IsOldMatrix)) return true;
                }
            }
            return false;
        }

        private static FieldInfo[] FieldsOf(Type t) =>
            t.GetFields(BindingFlags.Instance | BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.DeclaredOnly);

        private static bool IsOldMatrix(FieldInfo f)
        {
            Type t = f.FieldType.IsArray ? f.FieldType.GetElementType() : f.FieldType;
            return t.Name == "Matrix4x4" && Array.Exists(Then, w => f.Name.IndexOf(w, StringComparison.OrdinalIgnoreCase) >= 0);
        }
    }
}
