// Copyright (c) ZeroC, Inc.

package test.Ice.stream.Serialize;

import java.io.IOException;
import java.io.ObjectInputStream;
import java.io.Serializable;

/** A serializable class that records whether an instance was deserialized. */
public class Unlisted implements Serializable {
    public static volatile boolean deserialized;

    @java.io.Serial
    private void readObject(ObjectInputStream in) throws IOException, ClassNotFoundException {
        in.defaultReadObject();
        deserialized = true;
    }

    @java.io.Serial
    private static final long serialVersionUID = 0L;
}
