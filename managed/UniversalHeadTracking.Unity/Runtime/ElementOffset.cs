// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>
    /// The game's own place for a crosshair element that the aim moves, and the place the aim
    /// last wrote over it. A value other than the one written last is the game's own move.
    /// </summary>
    internal sealed class ElementOffset
    {
        private float _originalX, _originalY, _writtenX, _writtenY;
        private bool _on;

        public bool On => _on;

        /// <summary>What the element read back after the last write.</summary>
        public float WrittenX => _writtenX;
        public float WrittenY => _writtenY;

        /// <summary>How far the last write put the element from the game's place.</summary>
        public float MovedX => _writtenX - _originalX;
        public float MovedY => _writtenY - _originalY;

        /// <summary>Whether the element holds something other than the last write while the offset is on.</summary>
        public bool MovedSince(float liveX, float liveY) => _on && (liveX != _writtenX || liveY != _writtenY);

        /// <summary>Where to put the element, <paramref name="dx"/>, <paramref name="dy"/> from the game's place, given what it holds now.</summary>
        public void Offset(float liveX, float liveY, float dx, float dy, out float x, out float y)
        {
            if (!_on || liveX != _writtenX || liveY != _writtenY)
            {
                _originalX = liveX;
                _originalY = liveY;
            }
            x = _originalX + dx;
            y = _originalY + dy;
        }

        /// <summary>What the element reads back after the write, which is what a later read is compared with.</summary>
        public void Written(float x, float y)
        {
            _writtenX = x;
            _writtenY = y;
            _on = true;
        }

        /// <summary>
        /// The offset comes off. True when the element still holds what was written, and then
        /// <paramref name="x"/>, <paramref name="y"/> are the game's place to put back; a value
        /// the game wrote since stands.
        /// </summary>
        public bool TakeOff(float liveX, float liveY, out float x, out float y)
        {
            x = _originalX;
            y = _originalY;
            if (!_on) return false;
            _on = false;
            return liveX == _writtenX && liveY == _writtenY;
        }

        /// <summary>The element is gone: nothing is put back.</summary>
        public void Drop() => _on = false;
    }
}
