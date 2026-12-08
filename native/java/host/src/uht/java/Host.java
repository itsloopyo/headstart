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
    private static Module module;
    private static final Map<String, List<Patch>> patchesByClass = new LinkedHashMap<>();

    /** Implemented by the bootstrap through RegisterNatives. */
    static native boolean frame(double[] in, double[] gates, double[] out);

    static native void log(String line);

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
        return out.toArray(new Class<?>[0]);
    }

    /** The class with this host's patches written in, or null when it has none. */
    public static byte[] transform(String internalName, byte[] bytes) {
        List<Patch> patches = patchesByClass.get(internalName);
        if (patches == null) return null;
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
            } catch (Throwable t) {
                Bridge.hooks = null;
                StringWriter trace = new StringWriter();
                t.printStackTrace(new PrintWriter(trace));
                log("FATAL: hook site " + site + " threw, and the backend has taken its hooks out: " + trace);
                return false;
            }
        }
    }
}
