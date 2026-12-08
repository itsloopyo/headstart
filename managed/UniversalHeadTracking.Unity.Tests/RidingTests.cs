// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System.Collections.Generic;
using UniversalHeadTracking.Unity.Runtime;
using Xunit;

namespace UniversalHeadTracking.Unity.Tests
{
    public class RidingTests
    {
        private sealed class Node
        {
            public readonly Node Parent;
            public Node(Node parent) { Parent = parent; }
        }

        private static bool Under(Node a, Node b)
        {
            for (Node n = a.Parent; n != null; n = n.Parent)
                if (ReferenceEquals(n, b)) return true;
            return false;
        }

        private static bool[] Rides(List<Node> parts, List<Node> movers)
        {
            bool[] rides = new bool[parts.Count];
            Riding.Parts(parts, movers, Under, rides);
            return rides;
        }

        [Fact]
        public void A_placed_part_under_a_moved_element_rides_on_it()
        {
            // Shipbreaker, read in game: Reticule-Centre (CrosshairIcon) and Reticule-Denied sit
            // directly under Grapple Crosshair Controller, which [reticle] elements moves.
            Node controller = new Node(null);
            Node icon = new Node(controller);
            Node denied = new Node(controller);
            Node cutter = new Node(null);
            Assert.Equal(new[] { true, true }, Rides(new List<Node> { icon, denied }, new List<Node> { icon, denied, controller, cutter }));
        }

        [Fact]
        public void A_part_rides_on_a_mover_further_up_than_its_parent()
        {
            Node controller = new Node(null);
            Node icon = new Node(new Node(controller));
            Assert.Equal(new[] { true }, Rides(new List<Node> { icon }, new List<Node> { icon, controller }));
        }

        [Fact]
        public void A_part_does_not_ride_on_itself_or_on_a_sibling()
        {
            Node root = new Node(null);
            Node a = new Node(root);
            Node b = new Node(root);
            Assert.Equal(new[] { false, false }, Rides(new List<Node> { a, b }, new List<Node> { a, b }));
        }

        [Fact]
        public void Only_the_lower_of_two_nested_parts_rides()
        {
            Node outer = new Node(null);
            Node inner = new Node(outer);
            Assert.Equal(new[] { false, true }, Rides(new List<Node> { outer, inner }, new List<Node> { outer, inner }));
        }

        [Fact]
        public void A_part_or_mover_not_there_this_frame_takes_no_part()
        {
            Node mover = new Node(null);
            Node part = new Node(mover);
            Assert.Equal(new[] { false, true }, Rides(new List<Node> { null, part }, new List<Node> { null, mover }));
            Assert.Equal(new[] { false }, Rides(new List<Node> { part }, new List<Node> { null }));
        }

        [Fact]
        public void A_reused_array_is_cleared_for_a_part_that_no_longer_rides()
        {
            Node mover = new Node(null);
            Node part = new Node(mover);
            bool[] rides = new bool[2];
            Riding.Parts(new List<Node> { part }, new List<Node> { mover }, Under, rides);
            Assert.True(rides[0]);
            Riding.Parts(new List<Node> { part }, new List<Node>(), Under, rides);
            Assert.False(rides[0]);
        }
    }
}
