// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>HDRP's BitArray128, a bit for each FrameSettingsField.</summary>
    public struct FrameSettingsBits
    {
        public ulong Low, High;

        public void Set(int bit)
        {
            if (bit < 64) Low |= 1ul << bit;
            else High |= 1ul << (bit - 64);
        }

        /// <summary>
        /// What a camera draws otherwise than the game's others do, with every bit of `ours` as it is in `on`: the bits
        /// under `mask`, and none of them on a camera that is not `custom`, whatever mask it happens to carry.
        /// </summary>
        public static void WithOurs(bool custom, FrameSettingsBits ours, FrameSettingsBits on, ref FrameSettingsBits mask, ref FrameSettingsBits bits)
        {
            mask.Low = (custom ? mask.Low : 0ul) | ours.Low;
            mask.High = (custom ? mask.High : 0ul) | ours.High;
            bits.Low = (bits.Low & ~ours.Low) | (on.Low & ours.Low);
            bits.High = (bits.High & ~ours.High) | (on.High & ours.High);
        }
    }
}
