// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>What tells Unity's scriptable render pipelines apart, by the name of their asset's type; null is Unity's own.</summary>
    internal static class Pipelines
    {
        public static bool IsHdrp(string asset) => asset != null && asset.IndexOf("HDRenderPipeline", StringComparison.Ordinal) >= 0;

        /// <summary>
        /// Whether a camera's pose stays on until its whole round has drawn. HDRP says that a camera is done before it
        /// hands over what it draws, and only then are Unity's own matrices filled from the camera. A canvas in the world
        /// is drawn with those: with the pose off by then, the screens of Shipbreaker's kiosks came off them as the head
        /// turned.
        /// </summary>
        public static bool DrawsAfterItsEnd(string asset, bool saysOfRounds) => saysOfRounds && IsHdrp(asset);
    }
}
