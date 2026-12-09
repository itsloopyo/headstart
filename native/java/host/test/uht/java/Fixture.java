// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

package uht.java;

import java.util.ArrayList;
import java.util.List;

/** Stands in for the game's classes in HostTests. */
public class Fixture {
    public static Fixture instance = new Fixture();
    public static Fixture empty;

    public final List<String> trace = new ArrayList<>();
    public Fixture child;
    public List<String> names = List.of("a", "b", "c");
    public boolean flag = true;
    public float speed = 2.5f;

    public static Fixture getInstance() {
        return instance;
    }

    public void update(int frames) {
        trace.add("before");
        align(frames);
        if (frames > 1) {
            trace.add("many");
            return;
        }
        trace.add("after");
    }

    private void align(float frames) {
        trace.add("align " + frames);
    }

    public int count() {
        return names.size();
    }

    public void draw(Object graphics) {
        trace.add("draw " + graphics);
        if (graphics == null) {
            return;
        }
        trace.add("drawn");
    }

    public interface Shape {
        default String clip(String what) {
            return "clipped " + what;
        }
    }

    public static class Level implements Shape {
    }

    public static class Stack {
        public void turn(String by) {
        }

        public void turn(Integer by) {
        }

        public int depth(String by) {
            return 0;
        }
    }

    public static class TwoTurns {
        public void turn(String by) {
        }

        public void spin(String by) {
        }
    }

    public static class StaticHands {
        public static void submit(Stack stack) {
        }
    }

    public static class StaticCaller {
        public static void run(Stack stack) {
            StaticHands.submit(stack);
        }
    }

    public static class Hands {
        public void submit(double partial, Stack stack, int light) {
        }
    }

    public static class TwoHands {
        public void submit(Stack stack) {
        }

        public void submit(Stack stack, Stack other) {
        }
    }

    public static class Renderer {
        public final Hands hands = new Hands();
        public final TwoHands uncalled = new TwoHands();
        public final List<String> names = List.of();
        public int frames;

        public void render(Stack stack) {
            bob(stack);
            hands.submit(0.5, stack, 15);
        }

        private void bob(Stack stack) {
        }
    }

    public static class TwoRenderers {
        public Hands first;
        public TwoHands second;

        public void render(Stack stack) {
            first.submit(0.5, stack, 15);
            second.submit(stack);
        }
    }

    public static class Gui {
        public Hud hud;
    }

    public static class Hud {
        private static final String FULL = id("hud/crosshair_full");
        private static final String CROSSHAIR = id("hud/crosshair");
        private static final String HOTBAR = id("hud/hotbar");

        private static String id(String path) {
            return "minecraft:" + path;
        }

        public String aim() {
            return CROSSHAIR + FULL;
        }

        public String charge() {
            return FULL;
        }

        public String hearts() {
            return id("hud/hearts");
        }

        public String bar() {
            return HOTBAR;
        }

        public String offhand() {
            return HOTBAR;
        }
    }
}
