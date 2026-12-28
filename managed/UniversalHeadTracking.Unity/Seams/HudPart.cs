// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using UniversalHeadTracking.Unity.Runtime;
using UnityEngine;

namespace UniversalHeadTracking.Unity
{
    /// <summary>An element of uGUI, moved by its anchoredPosition.</summary>
    internal sealed class HudPart : IHudPart
    {
        private readonly Component _named;
        private readonly RectTransform _rect;

        private HudPart(Component named, RectTransform rect)
        {
            _named = named;
            _rect = rect;
        }

        /// <summary>Null for what is on no RectTransform.</summary>
        public static IHudPart Of(object value)
        {
            var named = value as Component;
            var rect = named == null ? null : named.transform as RectTransform;
            return rect == null ? null : new HudPart(named, rect);
        }

        public object Thing => _named;

        public string Name => _rect.name;

        public void At(out float x, out float y)
        {
            Vector2 at = _rect.anchoredPosition;
            x = at.x;
            y = at.y;
        }

        public void Put(float x, float y) => _rect.anchoredPosition = new Vector2(x, y);

        public string Down(float screens, out float y)
        {
            y = 0f;
            Canvas root = Canvases.RootCanvas(_rect);
            if (root == null) return "is under no canvas";
            if (root.renderMode == RenderMode.WorldSpace) return "is on a world-space canvas, which has no height of the screen";
            Rect all = ((RectTransform)root.transform).rect;
            Vector3 canvas = root.transform.lossyScale, parent = _rect.parent == null ? canvas : _rect.parent.lossyScale;
            return ScreenOffset.OnCanvas(0f, -2f * screens, all.width, all.height, canvas.x, canvas.y, parent.x, parent.y, out _, out y) ? null : "has a parent scaled to nothing";
        }
    }
}
