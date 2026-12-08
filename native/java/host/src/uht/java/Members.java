// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

package uht.java;

import java.lang.reflect.Constructor;
import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

/**
 * Finds the game's classes and members by the names a profile gives, through
 * the game's own class loader. Nothing missing throws here: every miss is
 * written down, so one log line names all of them, and the host refuses to
 * patch anything while the list is not empty.
 */
final class Members {
    final ClassLoader loader;
    final List<String> missing = new ArrayList<>();

    Members(ClassLoader loader) {
        this.loader = loader;
    }

    Class<?> type(String name) {
        Class<?> primitive = switch (name) {
            case "boolean" -> boolean.class;
            case "byte" -> byte.class;
            case "char" -> char.class;
            case "short" -> short.class;
            case "int" -> int.class;
            case "long" -> long.class;
            case "float" -> float.class;
            case "double" -> double.class;
            default -> null;
        };
        if (primitive != null) return primitive;
        try {
            return Class.forName(name, false, loader);
        } catch (ClassNotFoundException | LinkageError e) {
            missing.add("class " + name);
            return null;
        }
    }

    /** {@code name(type,type)}; the parentheses are required, empty for none. */
    Method method(Class<?> owner, String spec) {
        if (owner == null) return null;
        int open = spec.indexOf('(');
        if (open <= 0 || !spec.endsWith(")")) {
            missing.add("a method spec as name(types): '" + spec + "'");
            return null;
        }
        String name = spec.substring(0, open);
        Class<?>[] params = parameters(spec.substring(open + 1, spec.length() - 1));
        if (params == null) return null;
        for (Class<?> c = owner; c != null; c = c.getSuperclass()) {
            try {
                Method m = c.getDeclaredMethod(name, params);
                m.setAccessible(true);
                return m;
            } catch (NoSuchMethodException e) {
                // the next superclass may declare it
            }
        }
        // getMethod finds public methods on every superinterface too, which is
        // where default methods such as BlockGetter.clip live.
        try {
            Method m = owner.getMethod(name, params);
            m.setAccessible(true);
            return m;
        } catch (NoSuchMethodException e) {
            missing.add(owner.getName() + " has no method " + spec);
            return null;
        }
    }

    /** A method declared by `owner` itself, which is what a patch can rewrite. */
    Method declared(Class<?> owner, String spec) {
        Method m = method(owner, spec);
        if (m != null && m.getDeclaringClass() != owner) {
            missing.add(owner.getName() + " inherits " + spec + " from " + m.getDeclaringClass().getName()
                    + ", and the patch needs it declared there");
            return null;
        }
        return m;
    }

    /** The one method `owner` itself declares by this name, whatever its parameters. */
    Method declaredNamed(Class<?> owner, String name) {
        if (owner == null) return null;
        List<Method> found = new ArrayList<>();
        for (Method m : owner.getDeclaredMethods()) {
            if (m.getName().equals(name) && !m.isSynthetic()) found.add(m);
        }
        if (found.size() != 1) {
            missing.add(owner.getName() + " declares " + found.size() + " methods named " + name + ", not one: " + found);
            return null;
        }
        found.get(0).setAccessible(true);
        return found.get(0);
    }

    /** The type of the one field of `holder` whose class declares a method named `method`. */
    Class<?> fieldTypeDeclaring(Class<?> holder, String method) {
        if (holder == null) return null;
        List<Class<?>> found = new ArrayList<>();
        for (Field f : holder.getDeclaredFields()) {
            Class<?> t = f.getType();
            if (t.isPrimitive() || t.isArray() || found.contains(t)) continue;
            Method[] methods;
            try {
                methods = t.getDeclaredMethods();
            } catch (LinkageError e) {
                missing.add(holder.getName() + "." + f.getName() + "'s type " + t.getName() + " does not load its methods: " + e);
                continue;
            }
            for (Method m : methods) {
                if (m.getName().equals(method) && !m.isSynthetic()) {
                    found.add(t);
                    break;
                }
            }
        }
        if (found.size() != 1) {
            missing.add(holder.getName() + " has " + found.size() + " field types declaring " + method + ", not one: " + found);
            return null;
        }
        return found.get(0);
    }

    /** The one public method of `owner` with this return and these parameters, whatever it is called. */
    Method bySignature(Class<?> owner, Class<?> returns, Class<?>... params) {
        if (owner == null || returns == null) return null;
        for (Class<?> p : params) {
            if (p == null) return null;
        }
        List<Method> found = new ArrayList<>();
        for (Method m : owner.getMethods()) {
            if (m.getReturnType() == returns && Arrays.equals(m.getParameterTypes(), params)) found.add(m);
        }
        if (found.size() != 1) {
            missing.add(owner.getName() + " has " + found.size() + " public methods " + returns.getName() + " "
                    + Arrays.toString(params) + ", not one: " + found);
            return null;
        }
        found.get(0).setAccessible(true);
        return found.get(0);
    }

    Constructor<?> constructor(Class<?> owner, String types) {
        if (owner == null) return null;
        Class<?>[] params = parameters(types);
        if (params == null) return null;
        try {
            Constructor<?> c = owner.getDeclaredConstructor(params);
            c.setAccessible(true);
            return c;
        } catch (NoSuchMethodException e) {
            missing.add(owner.getName() + " has no constructor (" + types + ")");
            return null;
        }
    }

    Field field(Class<?> owner, String name) {
        if (owner == null) return null;
        for (Class<?> c = owner; c != null; c = c.getSuperclass()) {
            try {
                Field f = c.getDeclaredField(name);
                f.setAccessible(true);
                return f;
            } catch (NoSuchFieldException e) {
                // the next superclass may declare it
            }
        }
        missing.add(owner.getName() + " has no field " + name);
        return null;
    }

    /** The value of a static field, such as an enum constant. */
    Object constant(Class<?> owner, String name) {
        Field f = field(owner, name);
        if (f == null) return null;
        try {
            return f.get(null);
        } catch (IllegalAccessException e) {
            missing.add(owner.getName() + "." + name + " does not read: " + e);
            return null;
        }
    }

    private Class<?>[] parameters(String list) {
        String trimmed = list.trim();
        if (trimmed.isEmpty()) return new Class<?>[0];
        String[] names = trimmed.split(",");
        Class<?>[] out = new Class<?>[names.length];
        for (int i = 0; i < names.length; i++) {
            out[i] = type(names[i].trim());
            if (out[i] == null) return null;
        }
        return out;
    }
}
