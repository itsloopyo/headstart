// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using System.Globalization;
using UniversalHeadTracking.Unity.Profiles;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>A part of the game's HUD that can be moved within what it hangs under.</summary>
    internal interface IHudPart
    {
        object Thing { get; }
        string Name { get; }
        /// <summary>Where it stands within what it hangs under.</summary>
        void At(out float x, out float y);
        void Put(float x, float y);
        /// <summary>How far `screens` heights of the screen downwards are in the units of At. Null, or why it cannot be told.</summary>
        string Down(float screens, out float y);
    }

    /// <summary>
    /// [vr] under_glass: parts of the game's HUD that the glass before a VR player's aim would cover. They stand lower while
    /// it is up, and only as a frame is drawn: once it is, they are where the game has them, so a scope that comes down, a scene
    /// that goes or VR that ends finds nothing to put back.
    /// </summary>
    internal sealed class UnderGlass
    {
        private sealed class One
        {
            public UnderGlassSection Of;
            public IHudPart Part;
            // Moved in this frame, and with Own as the game's place for it from the first frame of the glass on.
            public bool Moved, Saved;
            public float OwnX, OwnY;
        }

        private readonly List<One> _all = new List<One>();
        private readonly IPathRoots _roots;
        private readonly TypeIndex _types;
        private readonly Func<object, IHudPart> _partOf;
        private readonly SaidOnce<string> _said = new SaidOnce<string>();

        /// <param name="partOf">What a path names as a part of the HUD, null where it is none.</param>
        public UnderGlass(List<UnderGlassSection> parts, IPathRoots roots, TypeIndex types, Func<object, IHudPart> partOf)
        {
            foreach (UnderGlassSection s in parts) _all.Add(new One { Of = s });
            _roots = roots;
            _types = types;
            _partOf = partOf;
        }

        /// <summary>
        /// How far below the middle of the HUD the glass' lower rim is for the player, in heights of the screen. The glass has
        /// one size in the view whatever the screen's shape, and goes with the aim, while the HUD stays before the player.
        /// `row1` and `row3` are those of the matrix that takes a point of the world to its place on the HUD, `head` where the
        /// player sees from, `to` the way from there to what the glass is over and `up` the aim's, both of length 1.
        /// </summary>
        public static float RimOnHud(float[] row1, float[] row3, float[] head, float[] to, float[] up)
        {
            float y = row1[3], w = row3[3];
            for (int i = 0; i < 3; i++)
            {
                float at = head[i] + to[i] - up[i] * Rim;
                y += row1[i] * at;
                w += row3[i] * at;
            }
            // 60 degrees down, whatever the screen's height is of that: a rim at the player's feet or behind them has no place on the HUD.
            float lowest = 0.866f * (float)Math.Sqrt(row1[0] * row1[0] + row1[1] * row1[1] + row1[2] * row1[2]);
            return w > 0f ? Math.Min(-0.5f * y / w, lowest) : lowest;
        }

        // kGlassAcrossDeg of native/common/src/vr/vr_glass.h, with the dark edge that vr_shader.h draws.
        private const float Rim = 0.26795f * 1.03f, Gap = 1 / 64f;

        // In units of a canvas, some hundreds of times what Unity loses.
        private const float GamesMove = 0.01f;

        /// <summary>Just before the HUD is drawn, in a frame that has the glass up with its rim there.</summary>
        public void Move(float rim)
        {
            PutBackLeftover();
            foreach (One o in _all)
            {
                try
                {
                    Move(o, rim);
                }
                // A path may run the game's own code, and that must not keep the game's HUD from being drawn.
                catch (Exception e)
                {
                    Say(o, "threw " + (e.InnerException ?? e).Message);
                    PutBack(o);
                }
            }
        }

        private void Move(One o, float rim)
        {
            if (!Find(o)) return;
            string not = o.Part.Down(Math.Max(0f, rim + Gap - (float)o.Of.Top), out float dy);
            if (not != null)
            {
                Say(o, o.Part.Name + " " + not);
                return;
            }
            if (dy == 0f) return;
            // Unity does not give back quite the place it was given once a frame is drawn (Outer Wilds: -121.614029 came back as
            // -121.614014), so the saved one is not read anew with each frame. The game's own move between two is a larger one.
            o.Part.At(out float x, out float y);
            if (!o.Saved || Math.Abs(x - o.OwnX) > GamesMove) o.OwnX = x;
            if (!o.Saved || Math.Abs(y - o.OwnY) > GamesMove) o.OwnY = y;
            o.Saved = true;
            o.Part.Put(o.OwnX, o.OwnY + dy);
            o.Moved = true;
            if (_said.Add(o.Of.Path.ToString(), "moved"))
                Log.Line(string.Format(CultureInfo.InvariantCulture, "vr: {0} stands {1:0.#} lower in its canvas while the glass is up ([vr] under_glass {2})", o.Part.Name, -dy, o.Of.Path));
        }

        /// <summary>Once the frame is drawn, whatever the drawing has made of the place it was put.</summary>
        public void PutBack()
        {
            foreach (One o in _all) PutBack(o);
        }

        /// <summary>As a frame begins to be drawn: a frame that never ended left them moved.</summary>
        public void PutBackLeftover()
        {
            foreach (One o in _all)
            {
                if (o.Moved) PutBack(o);
            }
        }

        private bool Find(One o)
        {
            PathValue v = o.Of.Path.Evaluate(_roots, _types);
            if (v.Ok && o.Part != null && ReferenceEquals(o.Part.Thing, v.Value)) return true;
            PutBack(o);
            o.Saved = false;
            o.Part = v.Ok ? _partOf(v.Value) : null;
            if (o.Part == null) Say(o, v.Ok ? "reads a " + v.Value.GetType().FullName + ", which is no part of a HUD" : "unreadable: " + v.Detail);
            return o.Part != null;
        }

        private void Say(One o, string what)
        {
            if (_said.Add(o.Of.Path.ToString(), what)) Log.Line("vr: [vr] under_glass " + o.Of.Path + " " + what + ", so the glass may cover it");
        }

        private static void PutBack(One o)
        {
            if (!o.Moved)
            {
                o.Saved = false;
                return;
            }
            o.Moved = false;
            if (MemberPath.IsNull(o.Part.Thing)) return;
            o.Part.Put(o.OwnX, o.OwnY);
        }
    }
}
