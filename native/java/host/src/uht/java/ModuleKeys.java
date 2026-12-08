// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

package uht.java;

import java.util.HashSet;
import java.util.Map;
import java.util.Set;

/**
 * A module's keys from the profile, each required. A key that is missing or
 * does not read is written down in {@link Members#missing}, and so is any key
 * left unread at {@link #finish}, which is a misspelling.
 */
final class ModuleKeys {
    private final String module;
    private final Map<String, String> keys;
    private final Members members;
    private final Set<String> read = new HashSet<>();

    ModuleKeys(String module, Map<String, String> keys, Members members) {
        this.module = module;
        this.keys = keys;
        this.members = members;
    }

    /** The key's text, or "" once its absence is written down. */
    String get(String name) {
        read.add(name);
        String v = keys.get(name);
        if (v == null) {
            members.missing.add("the " + module + " module needs the key " + name);
            return "";
        }
        return v;
    }

    /** A comma-joined list, as the native side joins a TOML array. */
    String[] list(String name) {
        String v = get(name);
        return v.isEmpty() ? new String[0] : v.split(",");
    }

    /** The key as a number, or 0 once its absence or bad text is written down. */
    double number(String name) {
        String v = get(name);
        try {
            return v.isEmpty() ? 0 : Double.parseDouble(v);
        } catch (NumberFormatException e) {
            members.missing.add("the " + module + " module's " + name + " as a number, not " + v);
            return 0;
        }
    }

    void finish() {
        for (String key : keys.keySet()) {
            if (!read.contains(key)) members.missing.add("the " + module + " module has no key " + key);
        }
    }
}
