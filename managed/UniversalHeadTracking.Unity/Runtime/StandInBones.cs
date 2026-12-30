// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;

namespace UniversalHeadTracking.Unity.Runtime
{
    internal static class StandInBones
    {
        /// <summary>
        /// The bones a mesh skins to, with <paramref name="standIn"/>'s answer in place of each it has one
        /// for. Null when it has one for none of them: the mesh is not on the head. A mesh may list a null bone.
        /// </summary>
        public static T[] In<T>(T[] bones, Func<T, T> standIn) where T : class
        {
            T[] swapped = null;
            for (int i = 0; i < bones.Length; i++)
            {
                if (bones[i] is null) continue;
                T other = standIn(bones[i]);
                if (other is null) continue;
                if (swapped == null) swapped = (T[])bones.Clone();
                swapped[i] = other;
            }
            return swapped;
        }
    }
}
