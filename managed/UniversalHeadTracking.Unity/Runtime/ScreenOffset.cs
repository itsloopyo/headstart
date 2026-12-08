// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>The arithmetic of ScreenElement, kept free of Unity for the tests.</summary>
    public static class ScreenOffset
    {
        /// <summary>
        /// The pixel offset from a view's centre to an NDC point in it (+-1 at its edges). The
        /// viewport sizes are the view's share of the screen (Camera.rect), 0 to 1.
        /// </summary>
        public static void Pixels(float viewportWidth, float viewportHeight, int screenWidth, int screenHeight,
            float ndcX, float ndcY, out float x, out float y)
        {
            x = ndcX * viewportWidth * screenWidth * 0.5f;
            y = ndcY * viewportHeight * screenHeight * 0.5f;
        }

        /// <summary>
        /// The pixel offset from the screen's centre to an NDC point in a view whose share of the
        /// screen (Camera.rect, 0 to 1 from the bottom left) starts at <paramref name="viewportX"/>,
        /// <paramref name="viewportY"/>.
        /// </summary>
        public static void FromScreenCentre(float viewportX, float viewportY, float viewportWidth, float viewportHeight, int screenWidth,
            int screenHeight, float ndcX, float ndcY, out float x, out float y)
        {
            Pixels(viewportWidth, viewportHeight, screenWidth, screenHeight, ndcX, ndcY, out x, out y);
            x += (viewportX + viewportWidth * 0.5f - 0.5f) * screenWidth;
            y += (viewportY + viewportHeight * 0.5f - 0.5f) * screenHeight;
        }

        /// <summary>
        /// The camera's share of a screen-space canvas, across and up, as native/unity-il2cpp's
        /// Aim::CameraShare takes it: NDC spans the camera's own pixels, and the canvas spans its
        /// rect times its scale factor in pixels (the screen for an overlay canvas, its camera's
        /// pixels for a camera canvas), so a camera drawn pillarboxed or split has less than the
        /// whole of it. A camera drawing into a texture is a share of that texture, the texture shown
        /// over the whole canvas, unless the canvas is drawn by that camera into the same texture.
        /// False when the canvas or texture has no pixels.
        /// </summary>
        /// <param name="textureWidth">The camera's target texture's width in pixels, 0 when it draws to the screen.</param>
        /// <param name="canvasOfCamera">The canvas is a camera canvas drawn by this camera.</param>
        public static bool CameraShare(float cameraPixelWidth, float cameraPixelHeight, float textureWidth, float textureHeight, bool canvasOfCamera,
            float canvasWidth, float canvasHeight, float scaleFactor, out float x, out float y)
        {
            float fullW, fullH;
            if (textureWidth > 0 && !canvasOfCamera)
            {
                fullW = textureWidth;
                fullH = textureHeight;
            }
            else
            {
                fullW = canvasWidth * scaleFactor;
                fullH = canvasHeight * scaleFactor;
            }
            x = 0f;
            y = 0f;
            if (!(fullW > 0) || !(fullH > 0)) return false;
            x = cameraPixelWidth / fullW;
            y = cameraPixelHeight / fullH;
            return true;
        }

        /// <summary>
        /// The offset in an element's parent's units (anchoredPosition's) to an NDC point across
        /// a canvas <paramref name="canvasWidth"/> by <paramref name="canvasHeight"/> of its own
        /// units, from the canvas's and the parent's lossy scales. False when the parent is
        /// scaled to nothing across or up.
        /// </summary>
        public static bool OnCanvas(float ndcX, float ndcY, float canvasWidth, float canvasHeight, float canvasScaleX, float canvasScaleY,
            float parentScaleX, float parentScaleY, out float x, out float y)
        {
            x = 0f;
            y = 0f;
            if (!(Math.Abs(parentScaleX) > 1e-6f) || !(Math.Abs(parentScaleY) > 1e-6f)) return false;
            x = ndcX * canvasWidth * 0.5f * canvasScaleX / parentScaleX;
            y = ndcY * canvasHeight * 0.5f * canvasScaleY / parentScaleY;
            return true;
        }
    }
}
