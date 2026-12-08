// Copyright (c) ZeroC, Inc.

import { Ice } from "@zeroc/ice";
import { TestHelper, test } from "../../Common/TestHelper.js";
import { Test } from "./Test.js";

export class Client extends TestHelper {
    async run(args: string[]) {
        let communicator: Ice.Communicator | null = null;
        try {
            const [properties] = this.createTestProperties(args);
            [communicator] = this.initialize(properties);

            const prx = new Test.MyObjectPrx(communicator, `test: ${this.getTestEndpoint()}`);
            await prx.getName();
            await this.testRequestWithEmptyIdentityName(communicator, await prx.ice_getConnection());
            await prx.shutdown();
        } finally {
            if (communicator) {
                await communicator.destroy();
            }
        }
    }

    // Verifies the IncomingRequest constructor rejects a request whose identity has an empty name.
    async testRequestWithEmptyIdentityName(communicator: Ice.Communicator, connection: Ice.Connection) {
        const out = this.getWriter();
        out.write("testing request with an empty identity name... ");

        const adapter = await communicator.createObjectAdapter("");

        const os = new Ice.OutputStream(communicator);
        Ice.Identity.write(os, new Ice.Identity("", "category"));
        Ice.StringSeqHelper.write(os, []);
        os.writeString("op");
        os.writeByte(Ice.OperationMode.Normal.value);
        os.writeSize(0); // empty context
        os.startEncapsulation();
        os.endEncapsulation();

        const inputStream = new Ice.InputStream(communicator, os.finished());

        try {
            new Ice.IncomingRequest(1, connection, adapter, inputStream);
            test(false);
        } catch (ex) {
            test(ex instanceof Ice.MarshalException);
        }

        adapter.destroy();
        out.writeLine("ok");
    }
}
