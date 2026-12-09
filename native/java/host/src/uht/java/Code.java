// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

package uht.java;

import java.io.IOException;
import java.io.InputStream;
import java.io.UncheckedIOException;
import java.lang.classfile.ClassFile;
import java.lang.classfile.CodeElement;
import java.lang.classfile.MethodModel;
import java.lang.classfile.Opcode;
import java.lang.classfile.instruction.ConstantInstruction;
import java.lang.classfile.instruction.FieldInstruction;
import java.lang.classfile.instruction.InvokeInstruction;
import java.lang.invoke.MethodType;
import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.lang.reflect.Modifier;
import java.util.ArrayList;
import java.util.Collection;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Set;
import java.util.function.Predicate;

import com.cameraunlock.core.bytecode.Patch;

/**
 * Finds the game's methods by what their code does, read from the class files,
 * so a build that renames a method or changes its parameters is still found.
 * As in {@link Members}, anything but one answer is written down as missing.
 */
final class Code {
    private final Members members;

    Code(Members members) {
        this.members = members;
    }

    /** The one instance method of `owner` that calls `callee`. */
    Method caller(Class<?> owner, Method callee) {
        if (owner == null || callee == null) return null;
        List<Method> found = methods(owner, e -> e instanceof InvokeInstruction call && calls(call, callee));
        Method caller = only(found, owner.getName() + " has", "methods calling " + callee.getName());
        if (caller != null && Modifier.isStatic(caller.getModifiers())) {
            members.missing.add(caller + " is static, and the hook reads its arguments as an instance method's");
            return null;
        }
        return caller;
    }

    /**
     * The one method `caller`'s code calls that takes an `argument` and is declared by
     * the type of one of `caller`'s fields. Its name has to have `word` in it.
     */
    Method calledOnField(Class<?> caller, Class<?> argument, String word) {
        if (caller == null || argument == null) return null;
        Set<Method> candidates = new LinkedHashSet<>();
        for (Class<?> t : fieldTypes(caller)) {
            if (t == caller) continue;
            for (Method m : declaredMethods(t)) {
                if (!m.isSynthetic() && List.of(m.getParameterTypes()).contains(argument)) candidates.add(m);
            }
        }
        Set<Method> found = new LinkedHashSet<>();
        for (MethodModel mm : methodModels(caller)) {
            for (CodeElement e : code(mm)) {
                if (!(e instanceof InvokeInstruction call)) continue;
                for (Method m : candidates) {
                    if (calls(call, m)) found.add(m);
                }
            }
        }
        return named(word, only(found, caller.getName() + " calls", "methods taking a " + argument.getName() + " on its fields"));
    }

    /**
     * The one method, on `holder` or on the type of one of its fields, that draws the
     * sprite the resource id `id` names: the one that loads the id itself, or the static
     * field the class's initialiser keeps it in. Resource packs replace a sprite by its
     * id, so the id outlives the names of the code that draws it. The method's name has
     * to have `word` in it: one the game inlined it into would draw more than the sprite.
     */
    Method drawing(Class<?> holder, String id, String word) {
        if (holder == null) return null;
        Set<Class<?>> owners = new LinkedHashSet<>();
        owners.add(holder);
        owners.addAll(fieldTypes(holder));
        List<Method> found = new ArrayList<>();
        for (Class<?> owner : owners) {
            Set<String> fields = fieldsKeeping(owner, id);
            String own = Patch.internalName(owner);
            found.addAll(methods(owner, e -> loads(e, id) || e instanceof FieldInstruction f && f.opcode() == Opcode.GETSTATIC
                    && f.owner().asInternalName().equals(own) && fields.contains(f.name().stringValue())));
        }
        return named(word, only(found, holder.getName() + " and its fields have", "methods drawing " + id));
    }

    /** The static fields `owner`'s initialiser fills from the string `id`. */
    private Set<String> fieldsKeeping(Class<?> owner, String id) {
        Set<String> fields = new LinkedHashSet<>();
        for (MethodModel mm : methodModels(owner)) {
            if (!mm.methodName().equalsString("<clinit>")) continue;
            boolean loaded = false;
            for (CodeElement e : code(mm)) {
                if (loads(e, id)) {
                    loaded = true;
                } else if (e instanceof FieldInstruction f && f.opcode() == Opcode.PUTSTATIC) {
                    if (loaded) fields.add(f.name().stringValue());
                    loaded = false;
                }
            }
        }
        return fields;
    }

    private static boolean loads(CodeElement e, String text) {
        return e instanceof ConstantInstruction c && text.equals(c.constantValue());
    }

    private static boolean calls(InvokeInstruction call, Method callee) {
        return call.owner().asInternalName().equals(Patch.internalName(callee.getDeclaringClass()))
                && call.name().equalsString(callee.getName()) && call.type().equalsString(descriptor(callee));
    }

    private static String descriptor(Method m) {
        return MethodType.methodType(m.getReturnType(), m.getParameterTypes()).toMethodDescriptorString();
    }

    /** The methods `owner` declares with an instruction `wanted` accepts. */
    private List<Method> methods(Class<?> owner, Predicate<CodeElement> wanted) {
        List<Method> found = new ArrayList<>();
        for (MethodModel mm : methodModels(owner)) {
            if (code(mm).stream().noneMatch(wanted)) continue;
            for (Method m : declaredMethods(owner)) {
                if (mm.methodName().equalsString(m.getName()) && mm.methodType().equalsString(descriptor(m))) found.add(m);
            }
        }
        return found;
    }

    private static List<CodeElement> code(MethodModel mm) {
        return mm.code().map(c -> c.elementList()).orElse(List.of());
    }

    private Set<Class<?>> fieldTypes(Class<?> holder) {
        Set<Class<?>> out = new LinkedHashSet<>();
        try {
            for (Field f : holder.getDeclaredFields()) {
                if (!f.getType().isPrimitive() && !f.getType().isArray()) out.add(f.getType());
            }
        } catch (LinkageError e) {
            members.missing.add(holder.getName() + " does not load its fields: " + e);
        }
        return out;
    }

    private Method[] declaredMethods(Class<?> owner) {
        try {
            return owner.getDeclaredMethods();
        } catch (LinkageError e) {
            members.missing.add(owner.getName() + " does not load its methods: " + e);
            return new Method[0];
        }
    }

    /** The methods in the class file `owner` came from, none when the game's loader serves no such file. */
    private List<MethodModel> methodModels(Class<?> owner) {
        try (InputStream in = members.loader.getResourceAsStream(Patch.internalName(owner) + ".class")) {
            return in == null ? List.of() : ClassFile.of().parse(in.readAllBytes()).methods();
        } catch (IOException e) {
            throw new UncheckedIOException("reading the class file of " + owner.getName(), e);
        }
    }

    private Method named(String word, Method m) {
        if (m == null || m.getName().contains(word)) return m;
        members.missing.add(m + " is where a method with " + word + " in its name was looked for");
        return null;
    }

    private Method only(Collection<Method> found, String where, String what) {
        if (found.size() != 1) {
            members.missing.add(where + " " + found.size() + " " + what + ", not one: " + found);
            return null;
        }
        Method m = found.iterator().next();
        m.setAccessible(true);
        return m;
    }
}
