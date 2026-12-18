// Copyright (c) ZeroC, Inc.

package test.Ice.stream.Serialize;

import java.io.Serializable;

/**
 * A serializable class that records its initialization in the system property
 * {@code test.Ice.stream.Serialize.Unloaded.initialized}. A test checks this property without referring to this class,
 * since using the class initializes it.
 */
public class Unloaded implements Serializable {
    static {
        System.setProperty("test.Ice.stream.Serialize.Unloaded.initialized", "true");
    }

    @java.io.Serial
    private static final long serialVersionUID = 0L;
}
