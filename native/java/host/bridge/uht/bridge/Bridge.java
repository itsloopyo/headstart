// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

package uht.bridge;

/**
 * The one class the game's own code calls into. It sits on the boot class path
 * because the patched classes resolve it through their own class loader, which
 * cannot see the host's. It may name nothing but java.base.
 */
public final class Bridge {
    /** Null until the host is ready, and again once it has turned itself off. */
    public static volatile Hooks hooks;

    private Bridge() {
    }

    /** True asks the patched method to return at once (sites that may skip). */
    public static boolean call(int site, Object a, Object b) {
        Hooks h = hooks;
        return h != null && h.call(site, a, b);
    }
}
