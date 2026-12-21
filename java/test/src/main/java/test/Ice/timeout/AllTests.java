// Copyright (c) ZeroC, Inc.

package test.Ice.timeout;

import com.zeroc.Ice.CloseTimeoutException;
import com.zeroc.Ice.Communicator;
import com.zeroc.Ice.ConnectTimeoutException;
import com.zeroc.Ice.Connection;
import com.zeroc.Ice.InitializationData;
import com.zeroc.Ice.InvocationTimeoutException;
import com.zeroc.Ice.LocalException;
import com.zeroc.Ice.ObjectAdapter;
import com.zeroc.Ice.ObjectPrx;
import com.zeroc.Ice.OperationMode;
import com.zeroc.Ice.OutputStream;

import test.Ice.timeout.Test.ControllerPrx;
import test.Ice.timeout.Test.TimeoutPrx;
import test.TestHelper;

import java.io.PrintWriter;
import java.util.concurrent.CompletionException;

public class AllTests {
    private static void test(boolean b) {
        if (!b) {
            throw new RuntimeException();
        }
    }

    private static Connection connect(ObjectPrx prx) {
        int nRetry = 10;
        while (--nRetry > 0) {
            try {
                prx.ice_getConnection();
                break;
            } catch (ConnectTimeoutException ex) {
                // Can sporadically occur with slow machines
            }
        }
        return prx.ice_getConnection(); // Establish connection
    }

    public static void allTests(TestHelper helper) {
        var controller =
            ControllerPrx.createProxy(
                helper.communicator(), "controller:" + helper.getTestEndpoint(1));

        // Make sure the controller is connected before we proceed.
        connect(controller);

        try {
            allTestsWithController(helper, controller);
        } catch (Exception ex) {
            // Ensure the adapter is not in the holding state when an unexpected exception occurs to
            // prevent the test from hanging on exit in case a connection which disables timeouts is
            // still opened.
            controller.resumeAdapter();
            throw ex;
        }
    }

    public static void allTestsWithController(TestHelper helper, ControllerPrx controller) {
        Communicator communicator = helper.communicator();
        PrintWriter out = helper.getWriter();

        String sref = "timeout:" + helper.getTestEndpoint(0);
        TimeoutPrx timeout = TimeoutPrx.uncheckedCast(communicator.stringToProxy(sref));

        out.print("testing connect timeout... ");
        out.flush();
        {
            //
            // Expect ConnectTimeoutException.
            //
            controller.holdAdapter(-1);
            try {
                TimeoutPrx.uncheckedCast(timeout.ice_connectionId("connection-1")).op();
                test(false);
            } catch (ConnectTimeoutException ex) {
                // Expected.
            }

            try {
                TimeoutPrx.uncheckedCast(timeout.ice_connectionId("connection-2")).op();
                test(false);
            } catch (ConnectTimeoutException ex) {
                // Expected.
            }
            controller.resumeAdapter();
            // Retrying with a new connection.
            TimeoutPrx.uncheckedCast(timeout.ice_connectionId("connection-3")).op();
        }
        {
            //
            // Expect success.
            //
            var properties = communicator.getProperties()._clone();
            properties.setProperty("Ice.Connection.Client.ConnectTimeout", "-1");
            var initData = new InitializationData();
            initData.properties = properties;
            try (var communicator2 = helper.initialize(initData)) {
                TimeoutPrx to = TimeoutPrx.uncheckedCast(communicator2.stringToProxy(sref));
                controller.holdAdapter(100);
                try {
                    to.op();
                } catch (ConnectTimeoutException e) {
                    test(false);
                }
            }
        }
        out.println("ok");

        out.print("testing invocation timeout... ");
        out.flush();
        {
            Connection connection = timeout.ice_getConnection();
            TimeoutPrx to = timeout.ice_invocationTimeout(100);
            test(connection == to.ice_getConnection());
            try {
                to.sleep(1000);
                test(false);
            } catch (InvocationTimeoutException ex) {}
            timeout.ice_ping();
            to = timeout.ice_invocationTimeout(1000);
            test(connection == to.ice_getConnection());
            try {
                to.sleep(100);
            } catch (InvocationTimeoutException ex) {
                test(false);
            }
            test(connection == to.ice_getConnection());
        }
        {
            //
            // Expect InvocationTimeoutException.
            //
            TimeoutPrx to = timeout.ice_invocationTimeout(100);
            try {
                to.sleepAsync(1000).join();
                test(false);
            } catch (CompletionException ex) {
                test(ex.getCause() instanceof InvocationTimeoutException);
            }
            timeout.ice_ping();
        }
        {
            //
            // Expect InvocationTimeoutException from ice_invoke.
            //
            var os = new OutputStream(communicator);
            os.startEncapsulation();
            os.writeInt(1000);
            os.endEncapsulation();
            try {
                timeout.ice_invocationTimeout(100).ice_invoke("sleep", OperationMode.Normal, os.finished());
                test(false);
            } catch (InvocationTimeoutException ex) {}
            timeout.ice_ping();
        }
        {
            //
            // Expect success.
            //
            TimeoutPrx to = timeout.ice_invocationTimeout(1000);
            try {
                to.sleepAsync(100).join();
            } catch (CompletionException ex) {
                test(false);
            }
        }
        out.println("ok");

        out.print("testing close timeout... ");
        out.flush();
        {
            // This test wants to call some local methods while our connection is in the `Closing`
            // state, before it eventually transitions to the `Closed` state due to hitting the
            // close timeout.
            //
            // However, in Java `close` blocks until the connection is closed. So, in order to
            // access the `Closing` state, we initiate the close in a separate thread, wait 50ms to
            // let the thread start the closure process, and hope that we're in the `Closing` state
            // by then.

            // Get the connection, and put the OA in the `Hold` state.
            var connection = connect(timeout);
            controller.holdAdapter(-1);

            // Initiate the connection closure.
            var closureThread =
                new Thread(
                    () -> {
                        try {
                            connection.close();
                            test(false);
                        } catch (CloseTimeoutException ex) {
                            // Expected.
                        }
                    });

            closureThread.start();
            try {
                Thread.sleep(50);
            } catch (InterruptedException ex) {}

            // We set a connect timeout of '1s', so the connection should still be usable here.
            try {
                connection.getInfo(); // getInfo() doesn't throw in the closing state.
            } catch (LocalException ex) {
                test(false);
            }

            try {
                closureThread.join(); // Ensure the connection closure completed.
            } catch (InterruptedException ex) {}

            try {
                connection.getInfo();
            } catch (CloseTimeoutException ex) {
                // Expected.
            }

            try {
                closureThread.join(); // Ensure the connection closure thread completed.
            } catch (InterruptedException ex) {}

            controller.resumeAdapter();
            timeout.op(); // Ensure adapter is active.
        }
        out.println("ok");

        out.print("testing invocation timeouts with collocated calls... ");
        out.flush();
        {
            communicator
                .getProperties()
                .setProperty("TimeoutCollocated.AdapterId", "timeoutAdapter");

            ObjectAdapter adapter =
                communicator.createObjectAdapter("TimeoutCollocated");
            adapter.activate();

            TimeoutPrx proxy = TimeoutPrx.uncheckedCast(adapter.addWithUUID(new TimeoutI()));
            proxy = proxy.ice_invocationTimeout(100);
            try {
                proxy.sleep(500);
                test(false);
            } catch (InvocationTimeoutException ex) {}

            try {
                proxy.sleepAsync(500).join();
                test(false);
            } catch (CompletionException ex) {
                test(ex.getCause() instanceof InvocationTimeoutException);
            }

            proxy.ice_invocationTimeout(-1).ice_ping();

            TimeoutPrx batchTimeout = proxy.ice_batchOneway();
            batchTimeout.ice_ping();
            batchTimeout.ice_ping();
            batchTimeout.ice_ping();
            proxy.ice_invocationTimeout(-1).sleepAsync(500); // Keep the server thread pool busy.
            try {
                batchTimeout.ice_flushBatchRequestsAsync().join();
                test(false);
            } catch (CompletionException ex) {
                test(ex.getCause() instanceof InvocationTimeoutException);
            }

            adapter.destroy();
        }
        out.println("ok");

        controller.shutdown();
    }

    private AllTests() {}
}
