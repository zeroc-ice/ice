// Copyright (c) ZeroC, Inc.

package test.Ice.inactivityTimeout;

import com.zeroc.Ice.Identity;

import test.TestHelper;

public class Server extends TestHelper {
    public void run(String[] args) {
        var properties = createTestProperties(args);
        // We configure a low idle timeout to make sure we send heartbeats frequently. It's the
        // sending of the heartbeats that schedules the inactivity timer.
        properties.setProperty("Ice.Connection.Server.IdleTimeout", "1");
        // The idle check aborts a connection that reads nothing for the duration of the idle
        // timeout. We disable this check because this test needs only the heartbeats, and a busy
        // machine can delay a heartbeat long enough to trip the check.
        properties.setProperty("Ice.Connection.Server.EnableIdleCheck", "0");
        properties.setProperty("TestAdapter.Connection.InactivityTimeout", "5");
        properties.setProperty("TestAdapter3s.Connection.InactivityTimeout", "3");

        try (var communicator = initialize(properties)) {
            communicator.getProperties().setProperty("TestAdapter.Endpoints", getTestEndpoint(0));
            communicator.getProperties().setProperty("TestAdapter3s.Endpoints", getTestEndpoint(1));

            var adapter = communicator.createObjectAdapter("TestAdapter");
            adapter.add(new TestIntfI(), new Identity("test", ""));
            adapter.activate();

            var adapter3s = communicator.createObjectAdapter("TestAdapter3s");
            adapter3s.add(new TestIntfI(), new Identity("test", ""));
            adapter3s.activate();

            serverReady();
            communicator.waitForShutdown();
        }
    }
}
