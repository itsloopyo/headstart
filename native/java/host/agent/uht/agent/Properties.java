// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

package uht.agent;

import java.io.IOException;
import java.io.Reader;
import java.nio.file.Files;
import java.nio.file.Path;

/**
 * Sets the system properties in the file its argument names. Headstart attaches it to a Java game
 * on Linux just before a package's agent, which reads them (crates/headstart-core/src/inject_java.rs):
 * the JVM's attach has no way to set a property itself.
 */
public final class Properties {
    private Properties() {}

    public static void agentmain(String file) throws IOException {
        java.util.Properties read = new java.util.Properties();
        try (Reader in = Files.newBufferedReader(Path.of(file))) {
            read.load(in);
        }
        for (String key : read.stringPropertyNames()) {
            System.setProperty(key, read.getProperty(key));
        }
    }
}
