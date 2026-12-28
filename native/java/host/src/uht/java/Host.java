// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

package uht.java;

import java.io.PrintWriter;
import java.io.StringWriter;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

import com.cameraunlock.core.bytecode.Patch;

import uht.bridge.Bridge;
import uht.bridge.Hooks;

/**
 * What the native bootstrap calls. The native side owns the pose (trackers,
 * smoothing, gates' meaning, ease, zoom compensation, the lean clamp), the same
 * code every native backend runs; the host reads the game, writes the camera
 * and patches the classes, which only Java can do well.
 */
public final class Host {
    private static Members members;
    private static final List<Paths.Path> gates = new ArrayList<>();
    private static double[] gateValues;
    private static Minecraft module;
    private static Paths roots;
    private static Eyes eyes;
    private static final Map<String, List<Patch>> eyePatches = new LinkedHashMap<>();
    private static final Map<String, List<Patch>> patchesByClass = new LinkedHashMap<>();

    /** Implemented by the bootstrap through RegisterNatives. */
    static native boolean frame(double[] in, double[] gates, double[] out);

    static native void log(String line);

    /** How this frame is to be drawn (Eyes' modes). Waits for the headset's next frame while it is up. */
    static native int eyesBegin();

    /**
     * Whether the player stands inside this frame; `out` is Eyes.standing then. `throughGlass` is whether they look through
     * a spyglass, and `fovSetting` their own field of view.
     */
    static native boolean eyesStand(double[] in, double[] gates, boolean throughGlass, double fovSetting, double[] out);

    /** The shot goes from (x, y, z) along the unit (dx, dy, dz) and meets something so many metres on. */
    static native void eyesAim(double x, double y, double z, double dx, double dy, double dz, double metres, boolean marked);

    /** Where the crosshair is on the left eye's picture in 3D, 0 to 1 from the top left, and how far off what it is on is. */
    static native void eyesCrosshair(double x, double y, double metres);

    /** How many metres the right eye is to the right of the left in 3D, by the projection's scale across. */
    static native double eyesApart(double scaleX);

    /** Whether `work` is to be submitted for the pictures in `in`. */
    static native boolean eyesTake(long[] in, long[] work);

    /** It has been: whether `work` is what is to be submitted next. */
    static native boolean eyesTaken(long[] work);

    /** 3D and VR are off in this game from here on. */
    static native void eyesRefuse(String why);

    private Host() {
    }

    /**
     * Resolves every name the profile gives. Throws, naming each one that is
     * missing, before anything in the game has been touched.
     *
     * @param roots  name, spec pairs
     * @param config the module's keys as name, value pairs, lists comma-joined
     */
    public static void start(ClassLoader game, String[] roots, String[] gatePaths, String moduleName, String[] config) {
        members = new Members(game);
        Paths paths = new Paths(members);
        Host.roots = paths;
        for (int i = 0; i + 1 < roots.length; i += 2) paths.root(roots[i], roots[i + 1]);
        for (String text : gatePaths) gates.add(paths.resolve(text));
        gateValues = new double[gates.size()];
        Map<String, String> keys = new HashMap<>();
        for (int i = 0; i + 1 < config.length; i += 2) keys.put(config[i], config[i + 1]);
        if (!moduleName.equals("java.minecraft")) {
            throw new IllegalStateException("the host has no module named " + moduleName);
        }
        Minecraft mc = new Minecraft(members, paths, keys);
        if (!members.missing.isEmpty()) {
            throw new IllegalStateException("not found in this game: " + String.join("; ", members.missing));
        }
        module = mc;
        for (Patch p : mc.patches()) {
            patchesByClass.computeIfAbsent(Patch.internalName(p.target.getDeclaringClass()), k -> new ArrayList<>()).add(p);
            log("patch: " + p.describe());
        }
    }

    /** The classes to retransform. */
    public static Class<?>[] targets() {
        List<Class<?>> out = new ArrayList<>();
        for (List<Patch> list : patchesByClass.values()) out.add(list.get(0).target.getDeclaringClass());
        for (List<Patch> list : eyePatches.values()) {
            Class<?> c = list.get(0).target.getDeclaringClass();
            if (!out.contains(c)) out.add(c);
        }
        return out.toArray(new Class<?>[0]);
    }

    /**
     * Finds all that drawing a frame for each eye needs, for targets() and transform() to have from now on. Throws,
     * naming what is missing, with the patches as they were.
     */
    public static void eyesFind() {
        List<String> before = List.copyOf(members.missing);
        members.missing.clear();
        Eyes found = new Eyes(members, roots);
        List<String> missing = List.copyOf(members.missing);
        members.missing.clear();
        members.missing.addAll(before);
        if (!missing.isEmpty()) throw new IllegalStateException(String.join("; ", missing));
        eyes = found;
        for (Patch p : found.patches()) {
            eyePatches.computeIfAbsent(Patch.internalName(p.target.getDeclaringClass()), k -> new ArrayList<>()).add(p);
            log("patch: " + p.describe());
        }
    }

    /** The patches for the eyes could not all be written: targets() still names their classes, and transform() leaves them out. */
    public static void eyesDrop() {
        eyes = null;
    }

    /** Called once every class has the patches of eyesFind. */
    public static void eyesInstall() {
        module.see(eyes);
    }

    /** The class with this host's patches written in, or null when it has none. */
    public static byte[] transform(String internalName, byte[] bytes) {
        List<Patch> patches = new ArrayList<>(patchesByClass.getOrDefault(internalName, List.of()));
        if (eyes != null) patches.addAll(eyePatches.getOrDefault(internalName, List.of()));
        if (patches.isEmpty()) return null;
        return Patch.apply(bytes, patches, members.loader, Bridge.class.getName());
    }

    /** Called once every class is patched. */
    public static void install() {
        Bridge.hooks = new Guard(module);
        log("host: hooks live");
    }

    /** The lean clamp's world query; see Module.clip. */
    public static double clip(double sx, double sy, double sz, double ex, double ey, double ez) {
        return module.clip(sx, sy, sz, ex, ey, ez);
    }

    /** Every gate path read this frame, in a buffer the host keeps for the next one. */
    static double[] readGates() {
        for (int i = 0; i < gateValues.length; i++) gateValues[i] = Paths.read(gates.get(i));
        return gateValues;
    }

    interface Module extends Hooks {
        /** Metres to the first block from start towards end, -1 when clear, NaN when it cannot ask. */
        double clip(double sx, double sy, double sz, double ex, double ey, double ez);

        /** The hooks are out: `why`. Nothing calls it again. */
        void stopped(Throwable why);
    }

    /**
     * A hook that throws would throw out of the game's render loop. The first
     * one logs what happened and takes every hook out, so the game carries on
     * as it would without the backend.
     */
    private static final class Guard implements Hooks {
        private final Module inner;

        Guard(Module inner) {
            this.inner = inner;
        }

        @Override
        public boolean call(int site, Object a, Object b) {
            try {
                return inner.call(site, a, b);
            } catch (Eyes.GameThrew t) {
                // As if the game had called it itself.
                throw Host.<RuntimeException>unchecked(t.getCause());
            } catch (Throwable t) {
                Bridge.hooks = null;
                StringWriter trace = new StringWriter();
                t.printStackTrace(new PrintWriter(trace));
                log("FATAL: hook site " + site + " threw, and the backend has taken its hooks out: " + trace);
                try {
                    inner.stopped(t);
                } catch (Throwable more) {
                    log("the hooks are out, and not all could be let go of: " + more);
                }
                return false;
            }
        }
    }

    @SuppressWarnings("unchecked")
    private static <T extends Throwable> T unchecked(Throwable t) throws T {
        throw (T) t;
    }
}
