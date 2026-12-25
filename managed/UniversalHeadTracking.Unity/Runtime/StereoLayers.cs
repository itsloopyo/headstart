// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>
    /// Which of the cameras that draw to the screen draw the scene, which is drawn once for each
    /// eye, and which draw the HUD over it, which is drawn once. The cameras come in the order they
    /// draw. The HUD's are the flat ones after the last that is not.
    /// </summary>
    internal struct StereoLayers
    {
        /// <summary>How many of the first cameras draw the scene; 0 when no camera has depth.</summary>
        public int Scene;
        /// <summary>The camera depth between the scene's last camera and the HUD's first, where the scene is taken.</summary>
        public float SplitDepth;

        public static StereoLayers Of(IList<float> depths, IList<bool> flat)
        {
            var layers = new StereoLayers();
            for (int i = 0; i < flat.Count; i++)
            {
                if (!flat[i]) layers.Scene = i + 1;
            }
            if (layers.Scene == 0) return layers;
            float last = depths[layers.Scene - 1];
            // Unity draws cameras of one depth in an order of its own, so the split cannot go between
            // two of them: a HUD camera level with the scene is drawn with it, once for each eye.
            while (layers.Scene < depths.Count && !Between(last, depths[layers.Scene], out layers.SplitDepth)) layers.Scene++;
            if (layers.Scene == depths.Count) layers.SplitDepth = last + 1f;
            return layers;
        }

        /// <summary>From one distance towards another, as near after `seconds` however they are cut into frames.</summary>
        public static float Eased(float from, float to, float rate, float seconds) => to + (from - to) * (float)Math.Exp(-rate * seconds);

        /// <summary>
        /// How far off the middle a lens has its picture's left or lower edge, per metre ahead. `scale` and `shift` are its
        /// projection's m00 and m02, or m11 and m12.
        /// </summary>
        public static float LowEdge(float scale, float shift) => (1f - shift) / scale;

        /// <summary>How far to the right or up the middle of a lens's picture is, per metre ahead, from the same two.</summary>
        public static float Middle(float scale, float shift) => shift / scale;

        /// <summary>
        /// Where a lens has what one that is centred has at `at` of its picture, both from -1 to 1. `tan` is of half the
        /// centred one's field, `scale` and `shift` are the other's m00 and m02, or m11 and m12.
        /// </summary>
        public static float FromCentred(float at, float tan, float scale, float shift) => scale * at * tan - shift;

        /// <summary>
        /// The last HUD camera that draws between two of the scene's (The Forest's, under the camera of
        /// its prompts), with the depth at which it draws over them all instead; -1 when there is none.
        /// One that has no camera with depth beneath it is a background and stays where it is.
        /// </summary>
        public static int HudUnderScene(IList<float> depths, IList<bool> flat, out float over)
        {
            over = 0f;
            int last = depths.Count - 1;
            while (last >= 0 && flat[last]) last--;
            if (last < 0) return -1;
            int hud = last - 1;
            while (hud >= 0 && !(flat[hud] && depths[hud] < depths[last] && HasDepthBeneath(depths, flat, hud))) hud--;
            if (hud < 0) return -1;
            if (last == depths.Count - 1) over = depths[last] + 1f;
            else if (!Between(depths[last], depths[last + 1], out over)) return -1;
            return hud;
        }

        /// <summary>
        /// Whether cameras with these views draw one picture, which one distance between the eyes can
        /// give depth. Players' views beside or above one another do not, even over a camera that covers
        /// the whole screen. Black bars leave a view in the middle, and mirrors and maps take little room.
        /// </summary>
        public static bool OnePicture(IList<ScreenCell> views)
        {
            int main = -1;
            for (int i = 0; i < views.Count; i++)
            {
                if (main < 0 || Rank(views[i]) > Rank(views[main])) main = i;
            }
            if (main < 0) return false;
            float others = 0f;
            for (int i = 0; i < views.Count; i++)
            {
                if (InTheMiddle(views[i]) || Same(views[i], views[main])) continue;
                bool counted = false;
                for (int j = 0; j < i && !counted; j++) counted = Same(views[i], views[j]);
                if (!counted) others += Area(views[i]);
            }
            return others < 0.25f * Area(views[main]);
        }

        /// <summary>
        /// Whether views that are no one picture can still have depth: players' views one above another. The second
        /// eye's picture goes sideways as a whole, which would take views side by side over the line between them.
        /// </summary>
        public static bool Stacked(IList<ScreenCell> views)
        {
            for (int i = 0; i < views.Count; i++)
            {
                if (views[i].X != views[0].X || views[i].Width != views[0].Width) return false;
            }
            return views.Count > 0 && Math.Abs(views[0].X + views[0].Width / 2f - 0.5f) < 0.01f;
        }

        // The largest in the middle, or the largest of all where none is.
        private static float Rank(ScreenCell v) => Area(v) + (InTheMiddle(v) ? 1f : 0f);

        private static float Area(ScreenCell v) => v.Width * v.Height;

        private static bool InTheMiddle(ScreenCell v) =>
            Math.Abs(v.X + v.Width / 2f - 0.5f) < 0.01f && Math.Abs(v.Y + v.Height / 2f - 0.5f) < 0.01f;

        private static bool Same(ScreenCell a, ScreenCell b) => a.X == b.X && a.Y == b.Y && a.Width == b.Width && a.Height == b.Height;

        /// <summary>
        /// How far to the right the second eye's camera goes, in the units of its view. `across` is the
        /// first entry of its projection and `width` the share of the screen its view takes.
        /// </summary>
        public static float EyeMove(bool flat, float across, float width, float horizon, float screenAt, float hud) =>
            2f * (flat ? horizon - hud : horizon * screenAt) / (across * width);

        /// <summary>
        /// Whether a [[scope]] method on a flat screen sees through the lens at GameFov: what works out what is drawn does,
        /// and what places marks on a HUD that is laid out by it.
        /// </summary>
        public static bool LensAtGameFov(bool drawn, bool onHud) => drawn || onHud;

        /// <summary>
        /// The first entry of the projection by which Unity made a canvas as wide as it is in the world, that far ahead of
        /// its camera.
        /// </summary>
        public static float LensOfCanvas(float wide, float reach) => 2f * reach / wide;

        /// <summary>
        /// How far to the left the second eye sees what is on the screen itself, in halves of its picture, with its camera
        /// EyeMove to the right. What is nearer goes as far where it is to look level with the screen.
        /// </summary>
        public static float LevelWithScreen(float across, float move, float screenAt) => across * move / screenAt;

        /// <summary>
        /// How far to the right a canvas goes for the second eye that its camera draws `reach` in front of itself, in the
        /// units of its view: to where the HUD is held. One behind the screen may be a backdrop and stays as deep as it is,
        /// and so does one of a flat camera, which EyeMove takes to the HUD's place.
        /// </summary>
        public static float CanvasMove(bool flat, float across, float width, float horizon, float screenAt, float hud, float reach) =>
            flat || reach > screenAt ? 0f : 2f * (horizon * (screenAt - reach) + hud * reach) / (across * width);

        /// <summary>
        /// How far to the right of its place a flat part of the second eye's own picture goes, in halves of that picture,
        /// which takes `width` of the screen: as far as EyeMove takes what a flat camera draws.
        /// </summary>
        public static float FlatMove(float width, float horizon, float hud) => 2f * (hud - horizon) / width;

        /// <summary>
        /// Along one side: where a picture `own` pixels long starts to be copied `from` and lands (`to`), and how much of
        /// it, when it goes `at` halves of a picture `whole` long from the middle of that one. Nothing is left where
        /// `length` is not above 0.
        /// </summary>
        public static void Clip(int own, int whole, float at, out int from, out int to, out int length)
        {
            int start = (int)Math.Round((whole - own + at * whole) / 2f);
            from = Math.Max(0, -start);
            to = start + from;
            length = Math.Min(own, whole - start) - from;
        }

        /// <summary>Whether a choice in a game's list of them works from the frame before.</summary>
        public static bool TemporalChoice(string name) => name.StartsWith("Temporal") || name == "STP";

        /// <summary>What stands in for it, of the list's names.</summary>
        public static string InsteadOf(string[] names) =>
            Array.Find(names, n => n.StartsWith("Subpixel")) ?? Array.Find(names, n => n == "Auto") ?? "None";

        /// <summary>RenderingPath.UsePlayerSettings.</summary>
        public const int PlayerSettings = -1;

        /// <summary>
        /// Whether Camera.Render, under HDRP, draws a camera into a texture of Unity's own that never comes to the
        /// screen. HDRP has no use for a camera's rendering path, so a game may have left one on it (Deferred, in
        /// one HDRP game); Camera.Render minds it all the same. URP's picture does come to the screen
        /// (PEAK and Wobbly Life with Deferred put on their cameras).
        /// </summary>
        public static bool DrawsAside(int renderingPath) => renderingPath != PlayerSettings;

        private static bool HasDepthBeneath(IList<float> depths, IList<bool> flat, int at)
        {
            for (int i = 0; i < at; i++)
            {
                if (!flat[i] && depths[i] < depths[at]) return true;
            }
            return false;
        }

        private static bool Between(float a, float b, out float middle)
        {
            middle = a + (b - a) / 2f;
            return middle > a && middle < b;
        }

        /// <summary>Whether the UI, drawn at half cover, left the cover times itself in alpha (UiBlend).</summary>
        public static bool CoverSquared(float halfCoverLeft)
        {
            if (System.Math.Abs(halfCoverLeft - 0.25f) < 0.05f) return true;
            if (System.Math.Abs(halfCoverLeft - 0.5f) < 0.05f) return false;
            throw new System.InvalidOperationException("the UI drawn at half cover left " + halfCoverLeft + " in alpha, so its layer cannot be laid over the picture");
        }
    }
}
