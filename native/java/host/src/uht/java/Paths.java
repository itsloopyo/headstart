// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

package uht.java;

import java.lang.reflect.Array;
import java.lang.reflect.Field;
import java.lang.reflect.Member;
import java.lang.reflect.Method;
import java.lang.reflect.Modifier;
import java.util.Collection;
import java.util.HashMap;
import java.util.Map;

/**
 * Reads a profile path such as {@code minecraft.level.players()}: a root the
 * profile defines, then fields and no-argument methods. Each step is resolved
 * once, on the type the step before declares, so a misspelt name is found at
 * start and not on the first frame that reaches it.
 */
final class Paths {
    /** A resolved path: the root's static member, then one member per step. */
    static final class Path {
        final String text;
        final Member[] steps;

        Path(String text, Member[] steps) {
            this.text = text;
            this.steps = steps;
        }

        /** The type the last step declares. */
        Class<?> type() {
            return typeOf(steps[steps.length - 1]);
        }
    }

    private final Members members;
    private final Map<String, Member> roots = new HashMap<>();

    Paths(Members members) {
        this.members = members;
    }

    /** `spec` names a class and a static member: {@code a.b.C.getInstance()} or {@code a.b.C.FIELD}. */
    void root(String name, String spec) {
        String member = spec.endsWith("()") ? spec.substring(0, spec.length() - 2) : spec;
        int dot = member.lastIndexOf('.');
        if (dot <= 0) {
            members.missing.add("root " + name + " = '" + spec + "' names no class and member");
            return;
        }
        Class<?> owner = members.type(member.substring(0, dot));
        String last = member.substring(dot + 1);
        Member m = spec.endsWith("()") ? members.method(owner, last + "()") : members.field(owner, last);
        if (m == null) return;
        if (!Modifier.isStatic(m.getModifiers())) {
            members.missing.add("root " + name + " = '" + spec + "' is not static");
            return;
        }
        roots.put(name, m);
    }

    /**
     * `text` is one path, or several with " | " between them where builds of the game
     * keep the same thing in different places: the first that resolves is the path.
     */
    Path resolve(String text) {
        int before = members.missing.size();
        for (String one : text.split(" \\| ")) {
            Path path = resolveOne(one);
            if (path != null) {
                members.missing.subList(before, members.missing.size()).clear();
                return path;
            }
        }
        return null;
    }

    private Path resolveOne(String text) {
        String[] parts = text.split("\\.");
        Member root = roots.get(parts[0]);
        if (root == null) {
            members.missing.add("path " + text + " starts from '" + parts[0] + "', which is no root the profile defines");
            return null;
        }
        Member[] steps = new Member[parts.length];
        steps[0] = root;
        Class<?> type = typeOf(root);
        for (int i = 1; i < parts.length; i++) {
            String part = parts[i];
            Member m = part.endsWith("()") ? members.method(type, part) : members.field(type, part);
            if (m == null) return null;
            steps[i] = m;
            type = typeOf(m);
        }
        return new Path(text, steps);
    }

    /**
     * The path's value as a number: a boolean as 1 or 0, a collection, map or
     * array as its length, any other object as 1 and null as 0. NaN when a link
     * before the last is null, which is a path that does not read.
     */
    static double read(Path path) {
        Object at = walk(path);
        return at == BROKEN ? Double.NaN : number(at);
    }

    /** What the path reaches, or null when it or any link before it is null. */
    static Object object(Path path) {
        Object at = walk(path);
        return at == BROKEN ? null : at;
    }

    /** What {@link #walk} gives when a link before the last is null. */
    private static final Object BROKEN = new Object();

    private static Object walk(Path path) {
        Object at = null;
        for (int i = 0; i < path.steps.length; i++) {
            if (i > 0 && at == null) return BROKEN;
            at = step(path.steps[i], at);
        }
        return at;
    }

    static double number(Object o) {
        if (o == null) return 0;
        if (o instanceof Boolean b) return b ? 1 : 0;
        if (o instanceof Number n) return n.doubleValue();
        if (o instanceof Character c) return c;
        if (o instanceof Collection<?> c) return c.size();
        if (o instanceof Map<?, ?> m) return m.size();
        if (o.getClass().isArray()) return Array.getLength(o);
        return 1;
    }

    private static Object step(Member m, Object on) {
        try {
            if (m instanceof Method method) return method.invoke(on);
            return ((Field) m).get(on);
        } catch (ReflectiveOperationException e) {
            throw new IllegalStateException("reading " + m + ": " + e.getCause(), e);
        }
    }

    private static Class<?> typeOf(Member m) {
        return m instanceof Method method ? method.getReturnType() : ((Field) m).getType();
    }
}
