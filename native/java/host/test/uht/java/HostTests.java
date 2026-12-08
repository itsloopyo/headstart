// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

package uht.java;

import java.io.InputStream;
import java.lang.reflect.Method;
import java.util.ArrayList;
import java.util.List;

import com.cameraunlock.core.bytecode.Patch;
import uht.bridge.Bridge;

/** Runs every check, reports each failure, and prints one tally last. */
public final class HostTests {
    private static int checks;
    private static int failures;

    private static void check(boolean ok, String what) {
        checks++;
        if (!ok) {
            failures++;
            System.out.println("FAIL: " + what);
        }
    }

    private static void group(String name, ThrowingRunnable body) {
        try {
            body.run();
        } catch (Throwable t) {
            checks++;
            failures++;
            System.out.println("FAIL: " + name + " threw " + t);
            t.printStackTrace(System.out);
        }
    }

    interface ThrowingRunnable {
        void run() throws Exception;
    }

    public static void main(String[] args) {
        group("paths", HostTests::paths);
        group("members", HostTests::members);
        group("contracts", HostTests::contracts);
        group("patches", HostTests::patches);
        group("objects", HostTests::objects);
        group("module keys", HostTests::moduleKeys);
        group("hand turn", HostTests::handTurn);
        System.out.println(checks + " checks, " + failures + " failed");
        System.exit(failures == 0 ? 0 : 1);
    }

    private static void paths() {
        Members m = new Members(HostTests.class.getClassLoader());
        Paths p = new Paths(m);
        p.root("fx", "uht.java.Fixture.getInstance()");
        p.root("none", "uht.java.Fixture.empty");
        check(Paths.read(p.resolve("fx.flag")) == 1, "a true boolean reads 1");
        check(Paths.read(p.resolve("fx.speed")) == 2.5, "a float reads as itself");
        check(Paths.read(p.resolve("fx.names")) == 3, "a list reads as its length");
        check(Paths.read(p.resolve("fx.count()")) == 3, "a no-argument method is called");
        check(Paths.read(p.resolve("fx.child")) == 0, "a null last step reads 0");
        check(Double.isNaN(Paths.read(p.resolve("fx.child.flag"))), "a null link before the last reads NaN");
        check(Double.isNaN(Paths.read(p.resolve("none.flag"))), "a null root reads NaN");
        check(m.missing.isEmpty(), "nothing missing so far: " + m.missing);
        check(p.resolve("fx.nothere") == null, "a missing field resolves to nothing");
        check(p.resolve("nobody.flag") == null, "an unknown root resolves to nothing");
        p.root("bad", "uht.java.Fixture.count()");
        check(m.missing.size() == 3, "each miss is written down: " + m.missing);
        check(m.missing.get(0).contains("nothere") && m.missing.get(2).contains("not static"), "misses name what is missing");
    }

    private static void members() {
        Members m = new Members(HostTests.class.getClassLoader());
        Method clip = m.method(Fixture.Level.class, "clip(java.lang.String)");
        check(clip != null, "a default method is found through the class's interfaces");
        check(m.method(Fixture.class, "align(float)") != null, "a private method is found");
        check(m.declared(Fixture.Level.class, "clip(java.lang.String)") == null, "declared refuses an inherited method");
        check(m.method(Fixture.class, "align") == null, "a spec without parentheses is refused");
        check(m.type("no.such.Type") == null, "an absent class resolves to nothing");
        check(m.missing.size() == 3, "three misses written down: " + m.missing);
        check(m.type("float") == float.class && m.type("boolean") == boolean.class && m.type("char") == char.class,
                "primitive names are the primitive types");
        check(m.type("java.lang.String") == String.class, "a class name loads through the loader");
        check(m.method(Fixture.class, "update(int)") != null, "a method with a primitive parameter is found");
        check(m.missing.size() == 3, "and none of those is a miss: " + m.missing);
    }

    private static void contracts() {
        Members m = new Members(HostTests.class.getClassLoader());
        check(m.fieldTypeDeclaring(Fixture.Renderer.class, "submit") == Fixture.Hands.class,
                "the field type declaring the method is found among the holder's fields");
        Method submit = m.declaredNamed(Fixture.Hands.class, "submit");
        check(submit != null && submit.getParameterCount() == 3, "the one method by that name is found");
        Method turn = m.bySignature(Fixture.Stack.class, void.class, String.class);
        check(turn != null && turn.getName().equals("turn"), "a method is found by its return and parameters");
        check(Minecraft.slotOf(m, submit, Fixture.Stack.class) == 3, "a double before the stack takes two slots");
        check(m.missing.isEmpty(), "nothing missing so far: " + m.missing);
        check(m.fieldTypeDeclaring(Fixture.TwoRenderers.class, "submit") == null, "two field types declaring it is refused");
        check(m.declaredNamed(Fixture.TwoHands.class, "submit") == null, "two methods by the name are refused");
        check(m.bySignature(Fixture.Stack.class, void.class, Long.class) == null, "no method with the signature is refused");
        check(m.declaredNamed(Fixture.Hands.class, "absent") == null, "no method by the name is refused");
        Method twice = m.method(Fixture.TwoHands.class, "submit(uht.java.Fixture$Stack,uht.java.Fixture$Stack)");
        check(twice != null && Minecraft.slotOf(m, twice, Fixture.Stack.class) == -1, "a method taking the type twice is refused");
        check(Minecraft.slotOf(m, submit, String.class) == -1, "a method not taking the type is refused");
        check(m.bySignature(Fixture.TwoTurns.class, void.class, String.class) == null, "two methods with the signature are refused");
        check(Minecraft.slotOf(m, m.declaredNamed(Fixture.StaticHands.class, "submit"), Fixture.Stack.class) == -1,
                "a static method is refused");
        check(m.missing.size() == 8, "each refusal is written down: " + m.missing);
    }

    private static void objects() {
        Members m = new Members(HostTests.class.getClassLoader());
        Paths p = new Paths(m);
        p.root("fx", "uht.java.Fixture.getInstance()");
        p.root("none", "uht.java.Fixture.empty");
        check(Paths.object(p.resolve("fx")) == Fixture.instance, "a root alone reaches the root's value");
        check(Paths.object(p.resolve("fx.names")) == Fixture.instance.names, "an object path reaches the object");
        check(Paths.object(p.resolve("fx.child")) == null, "a null last step is null");
        check(Paths.object(p.resolve("fx.child.flag")) == null, "a null link before the last is null too");
        check(Paths.object(p.resolve("none.flag")) == null, "as is a null root");
        check(Boolean.TRUE.equals(Paths.object(p.resolve("fx.flag"))), "a boolean comes back boxed");
        check(Paths.number('A') == 65 && Paths.number(new int[4]) == 4 && Paths.number(java.util.Map.of(1, 2)) == 1
                && Paths.number(new Object()) == 1 && Paths.number(null) == 0, "number reads chars, arrays, maps, objects and null");
    }

    private static void moduleKeys() {
        Members m = new Members(HostTests.class.getClassLoader());
        java.util.Map<String, String> keys = new java.util.HashMap<>();
        keys.put("name", "x");
        keys.put("list", "a,b,c");
        keys.put("empty", "");
        keys.put("n", "2.5");
        keys.put("bad", "two");
        keys.put("extra", "1");
        ModuleKeys k = new ModuleKeys("java.test", keys, m);
        check(k.get("name").equals("x"), "a key reads as its text");
        check(java.util.Arrays.equals(k.list("list"), new String[] {"a", "b", "c"}), "a list splits on commas");
        check(k.list("empty").length == 0, "an empty list is no names");
        check(k.number("n") == 2.5, "a number parses");
        check(m.missing.isEmpty(), "nothing missing so far: " + m.missing);
        check(k.number("bad") == 0, "a bad number reads 0");
        check(k.get("absent").isEmpty(), "a missing key reads empty");
        check(k.number("absent2") == 0, "a missing number reads 0");
        k.finish();
        check(m.missing.equals(java.util.List.of("the java.test module's bad as a number, not two",
                "the java.test module needs the key absent", "the java.test module needs the key absent2",
                "the java.test module has no key extra")), "each miss is written down in order: " + m.missing);
    }

    /**
     * The pixel a view-space direction (x right, y up, -z forward) is drawn on through a
     * perspective of vertical angle `fovDeg` at a w x h window, as JOML's setPerspective
     * builds both the level's and the hand's projection.
     */
    private static double[] pixel(double[] d, double fovDeg, double w, double h) {
        double t = Math.tan(Math.toRadians(fovDeg) / 2);
        double nx = d[0] / -d[2] / (t * w / h), ny = d[1] / -d[2] / t;
        return new double[] {(nx + 1) / 2 * w, (1 - ny) / 2 * h};
    }

    /** The unit quaternion (x, y, z, w) turning `deg` about the unit axis (ax, ay, az). */
    private static double[] about(double ax, double ay, double az, double deg) {
        double s = Math.sin(Math.toRadians(deg) / 2);
        return new double[] {ax * s, ay * s, az * s, Math.cos(Math.toRadians(deg) / 2)};
    }

    private static double[] mul(double[] a, double[] b) {
        return new double[] {a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1],
                a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
                a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3],
                a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2]};
    }

    /**
     * The hand, turned by Minecraft.handTurn and drawn through its own projection, points
     * within half a pixel of where the level's projection puts the clean aim, at three
     * window shapes and with the hand's 70 degrees narrower and wider than the level's;
     * turned back by the head alone, as before, it lands far off; centred it is untouched.
     */
    private static void handTurn() {
        double handFov = 70;  // Camera.calculateHudFov's angle out of water and alive
        // viewToAim for the head turned 25 degrees right, 10 up and rolled 5: the clean
        // aim seen from the turned view.
        double[] head = mul(mul(about(0, 1, 0, -25), about(1, 0, 0, 10)), about(0, 0, 1, 5));
        double[] viewToAim = {-head[0], -head[1], -head[2], head[3]};
        double[] aim = Minecraft.rotate(viewToAim[0], viewToAim[1], viewToAim[2], viewToAim[3], 0, 0, -1);
        double[][] screens = {{1920, 1080}, {3440, 1440}, {5120, 1440}};
        for (double[] s : screens) {
            for (double levelFov : new double[] {50, 110}) {
                String at = (int) s[0] + "x" + (int) s[1] + " at level FOV " + levelFov;
                double ratio = Minecraft.handFovRatio(handFov, levelFov);
                double[] target = pixel(aim, levelFov, s[0], s[1]);
                double[] q = Minecraft.handTurn(viewToAim[0], viewToAim[1], viewToAim[2], viewToAim[3], ratio);
                double[] hand = pixel(Minecraft.rotate(q[0], q[1], q[2], q[3], 0, 0, -1), handFov, s[0], s[1]);
                check(Math.hypot(hand[0] - target[0], hand[1] - target[1]) < 0.5,
                        "the hand lands on the clean aim at " + at + ": " + hand[0] + "," + hand[1] + " for " + target[0] + "," + target[1]);
                double[] old = pixel(aim, handFov, s[0], s[1]);
                check(Math.hypot(old[0] - target[0], old[1] - target[1]) > 20,
                        "turned back by the head alone the hand misses the clean aim at " + at);
                double[] still = Minecraft.handTurn(0, 0, 0, 1, ratio);
                check(still[0] == 0 && still[1] == 0 && still[2] == 0 && still[3] == 1, "centred, the hand is not turned at " + at);
            }
        }
        double[] same = Minecraft.handTurn(viewToAim[0], viewToAim[1], viewToAim[2], viewToAim[3], 1);
        check(Math.abs(same[0] - viewToAim[0]) + Math.abs(same[1] - viewToAim[1]) + Math.abs(same[2] - viewToAim[2])
                + Math.abs(same[3] - viewToAim[3]) < 1e-12, "at the level's own angle the hand takes the head's turn alone");
    }

    static final class Recorder implements uht.bridge.Hooks {
        final List<String> calls = new ArrayList<>();
        boolean skip;

        @Override
        public boolean call(int site, Object a, Object b) {
            calls.add(site + ":" + (a == null ? "null" : a.getClass().getSimpleName()) + ":" + b);
            return site == 2 && skip;
        }
    }

    private static void patches() throws Exception {
        Members m = new Members(HostTests.class.getClassLoader());
        Method update = m.declared(Fixture.class, "update(int)");
        Method align = m.method(Fixture.class, "align(float)");
        Method draw = m.declared(Fixture.class, "draw(java.lang.Object)");
        byte[] original;
        try (InputStream in = HostTests.class.getResourceAsStream("Fixture.class")) {
            original = in.readAllBytes();
        }
        byte[] patched = Patch.apply(original, List.of(
                new Patch(Patch.Kind.AFTER_CALL, 1, update, align, 0, -1),
                new Patch(Patch.Kind.SKIP_AT_START, 2, draw, null, 1, -1),
                new Patch(Patch.Kind.BEFORE_RETURN, 3, draw, null, 0, 1)), HostTests.class.getClassLoader(), Bridge.class.getName());

        ClassLoader isolated = new ClassLoader(HostTests.class.getClassLoader()) {
            @Override
            protected Class<?> loadClass(String name, boolean resolve) throws ClassNotFoundException {
                if (name.equals("uht.java.Fixture")) {
                    synchronized (getClassLoadingLock(name)) {
                        Class<?> c = findLoadedClass(name);
                        return c != null ? c : defineClass(name, patched, 0, patched.length);
                    }
                }
                return super.loadClass(name, resolve);
            }
        };
        Class<?> type = isolated.loadClass("uht.java.Fixture");
        Object fixture = type.getConstructor().newInstance();
        @SuppressWarnings("unchecked")
        List<String> trace = (List<String>) type.getField("trace").get(fixture);
        Recorder recorder = new Recorder();
        Bridge.hooks = recorder;

        type.getMethod("update", int.class).invoke(fixture, 1);
        check(recorder.calls.equals(List.of("1:Fixture:null")), "the hook runs once, after the call: " + recorder.calls);
        check(trace.equals(List.of("before", "align 1.0", "after")), "the method still runs whole: " + trace);

        recorder.calls.clear();
        trace.clear();
        type.getMethod("draw", Object.class).invoke(fixture, "g");
        check(recorder.calls.equals(List.of("2:String:null", "3:Fixture:g")), "start and return hooks both run: " + recorder.calls);
        check(trace.equals(List.of("draw g", "drawn")), "draw runs when not skipped: " + trace);

        recorder.calls.clear();
        trace.clear();
        type.getMethod("draw", Object.class).invoke(fixture, (Object) null);
        check(recorder.calls.equals(List.of("2:null:null", "3:Fixture:null")), "the early return gets its hook too: " + recorder.calls);

        recorder.calls.clear();
        trace.clear();
        recorder.skip = true;
        type.getMethod("draw", Object.class).invoke(fixture, "g");
        check(trace.isEmpty(), "a true answer at the start returns at once: " + trace);
        check(recorder.calls.equals(List.of("2:String:null")), "and runs nothing after: " + recorder.calls);

        Bridge.hooks = null;
        trace.clear();
        type.getMethod("draw", Object.class).invoke(fixture, "g");
        check(trace.equals(List.of("draw g", "drawn")), "with no hooks the patched code is the game's own: " + trace);

        boolean threw = false;
        try {
            Method count = m.declared(Fixture.class, "count()");
            Patch.apply(original, List.of(new Patch(Patch.Kind.AFTER_CALL, 1, count, align, 0, -1)), HostTests.class.getClassLoader(), Bridge.class.getName());
        } catch (IllegalStateException e) {
            threw = e.getMessage().contains("found nowhere");
        }
        check(threw, "a call the method never makes refuses the patch");
    }
}
