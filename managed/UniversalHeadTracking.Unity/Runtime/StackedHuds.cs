// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System.Collections.Generic;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>A camera that URP stacks over the scene's.</summary>
    public struct Stacked
    {
        public bool Orthographic;
        /// <summary>It is under a camera the head moves, or is one, so each eye has its own view through it.</summary>
        public bool GoesWithHead;
        /// <summary>It runs post-processing, which works on all that is beneath it.</summary>
        public bool Post;
        public int CullingMask;
    }

    /// <summary>What URP's cameras are, for <see cref="StackedHuds"/>.</summary>
    internal interface IStackedCameras<T>
    {
        bool DrawnWithAnother(T cam);
        /// <summary>Whether it draws where the player's camera does.</summary>
        bool FillsView(T cam);
        /// <summary>What is stacked over it, in order.</summary>
        IEnumerable<T> Over(T cam);
        /// <summary>All but GoesWithHead.</summary>
        Stacked Looks(T cam);
        bool GoesWithHead(T cam);
    }

    /// <summary>The IL2CPP host's stereo_layers.h has the same.</summary>
    internal static class StackedHuds
    {
        public const int UiLayer = 1 << 5;

        /// <summary>
        /// Whether it draws the HUD, which a headset shows on a panel, and not a part of what each eye sees. One that
        /// goes with the head may draw prompts that stand in the world, or the gun together with the ammo count on it.
        /// </summary>
        public static bool IsHud(Stacked c) => !c.Post && (c.Orthographic || (!c.GoesWithHead && (c.CullingMask & UiLayer) != 0));

        /// <summary>
        /// Which of the cameras that URP stacks over those that draw to the screen, `screen` in the order they draw,
        /// draw the HUD.
        /// </summary>
        public static List<T> Among<T>(IList<T> screen, IStackedCameras<T> of)
        {
            var hud = new List<T>();
            foreach (T under in screen)
            {
                // What is stacked over a camera draws where that one does, and a map in a corner has a HUD of its own.
                if (of.DrawnWithAnother(under) || !of.FillsView(under)) continue;
                // Before anything with depth is drawn, a flat camera draws a background.
                bool scene = !of.Looks(under).Orthographic;
                foreach (T c in of.Over(under))
                {
                    Stacked s = of.Looks(c);
                    if (scene && IsHud(s)) s.GoesWithHead = of.GoesWithHead(c);
                    if (scene && IsHud(s) && screen.Contains(c) && !hud.Contains(c)) hud.Add(c);
                    scene = scene || !s.Orthographic;
                }
            }
            return hud;
        }
    }
}
