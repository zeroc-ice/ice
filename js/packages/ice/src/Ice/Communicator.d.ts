// Copyright (c) ZeroC, Inc.

declare module "@zeroc/ice" {
    namespace Ice {
        /**
         * Communicator is the central object in Ice. Its responsibilities include:
         * - creating and managing outgoing connections
         * - creating and destroying object adapters
         * - managing properties (configuration), retries, logging, and more.
         *
         * You create a communicator with `new Ice.Communicator()`, and it's usually the first object you create when
         * programming with Ice.
         *
         * @see {@link Logger}
         * @see {@link ObjectAdapter}
         * @see {@link Properties}
         */
        class Communicator {
            /**
             * Creates a communicator. When called without initialization data, the communicator is created with
             * default options.
             *
             * @param initData The optional initialization data for the new communicator.
             * @throws {@link InitializationException} - Thrown when an error occurs during initialization.
             */
            constructor(initData?: InitializationData);

            /**
             * Creates a communicator.
             *
             * @param args A command-line argument vector. Any Ice-related options in this vector are used to initialize
             * the communicator. This method modifies the argument vector by removing any Ice-related options.
             * @throws {@link InitializationException} - Thrown when an error occurs during initialization.
             */
            constructor(args: string[]);

            /**
             * Destroys this communicator. This method calls {@link shutdown} implicitly. Calling {@link destroy}
             * destroys all object adapters, and closes all outgoing connections. {@code destroy} waits for all
             * outstanding dispatches to complete before resolving the returned promise. This includes "bidirectional
             * dispatches" that execute on outgoing connections.
             *
             * @returns A promise that is resolved when the communicator has been destroyed.
             *
             * @see {@link shutdown}
             * @see {@link ObjectAdapter#destroy}
             */
            destroy(): Promise<void>;

            /**
             * Asynchronously disposes this communicator. It's an alias for {@link destroy}.
             */
            [Symbol.asyncDispose](): Promise<void>;

            /**
             * Shuts down this communicator. In JavaScript, shutdown resolves a promise and doesn't do anything else.
             *
             * @see {@link waitForShutdown}
             */
            shutdown(): void;

            /**
             * Waits until the application has called {@link shutdown} or {@link destroy}.
             *
             * @returns A promise that is resolved when {@link shutdown} is called.
             *
             * @see {@link shutdown}
             * @see {@link destroy}
             */
            waitForShutdown(): Promise<void>;

            /**
             * Checks whether {@link Communicator#shutdown} has been called.
             *
             * @returns {@code true} if {@link Communicator#shutdown} was called on this communicator; {@code false} otherwise.
             *
             * @see {@link Communicator#shutdown}
             */
            isShutdown(): boolean;

            /**
             * Converts a proxy string into a proxy.
             *
             * @param proxyString - The proxy string to convert.
             *
             * @returns The proxy, or `null` if `proxyString` is an empty string.
             * @throws {@link ParseException} - Thrown when `proxyString` is not a valid proxy string.
             * @throws {@link CommunicatorDestroyedException} - Thrown when the communicator has been destroyed.
             *
             * @see {@link proxyToString}
             */
            stringToProxy(proxyString: string): Ice.ObjectPrx | null;

            /**
             * Converts a proxy into a string.
             *
             * @param prx - The proxy to convert into a string.
             * @returns The string representation of the proxy, or an empty string if `prx` is `null`.
             */
            proxyToString(prx: Ice.ObjectPrx | null): string;

            /**
             * Converts a set of proxy properties into a proxy. The "base" name supplied in the`property` argument
             * refers to a property containing a stringified proxy, such as `MyProxy=id:tcp -h localhost -p 10000`.
             * Additional properties configure local settings for the proxy.
             *
             * @param property The base property name.
             * @returns The proxy, or null if the property is not set.
             * @throws {@link ParseException} - Thrown when the property value is not a valid proxy string.
             * @throws {@link CommunicatorDestroyedException} - Thrown when the communicator has been destroyed.
             */
            propertyToProxy(property: string): Ice.ObjectPrx | null;

            /**
             * Converts a proxy into a set of proxy properties.
             *
             * @param proxy - The proxy to convert.
             * @param property - The base property name to associate with the proxy.
             * @returns A dictionary containing the property set derived from the proxy.
             */
            proxyToProperty(proxy: Ice.ObjectPrx, property: string): PropertyDict;

            /**
             * Converts an identity into a string.
             *
             * @param identity - The identity to convert into a string.
             * @returns The string representation of the identity.
             * @throws `TypeError` - Thrown when the name of the identity is empty.
             */
            identityToString(identity: Identity): string;

            /**
             * Creates a new object adapter.
             *
             * It is valid to create an object adapter with an empty string as its name. Such an object adapter is
             * accessible via bidirectional connections.
             *
             * @param name - The object adapter name.
             * @returns A promise that resolves to the created object adapter.
             * @throws {@link CommunicatorDestroyedException} - Thrown when the communicator has been destroyed.
             *
             * @remarks The returned promise rejects with {@link InitializationException} when a named object adapter
             * has no configuration, with {@link PropertyException} when the adapter properties are invalid (for
             * example, `name.Endpoints` is not supported: JavaScript object adapters do not listen on endpoints; only
             * bidirectional adapters and router-associated adapters are supported), and with
             * {@link AlreadyRegisteredException} when an adapter with the same name already exists.
             *
             * @see {@link ObjectAdapter}
             * @see {@link Properties}
             */
            createObjectAdapter(name: string): Promise<Ice.ObjectAdapter>;

            /**
             * Gets the object adapter that is associated by default with new outgoing connections created by this
             * communicator. This method returns null unless you set a non-null default object adapter using
             * {@link setDefaultObjectAdapter}.
             *
             * @returns The object adapter associated by default with new outgoing connections.
             * @throws {@link CommunicatorDestroyedException} - Thrown when the communicator has been destroyed.
             *
             * @see {@link Connection#getAdapter}
             * @see {@link setDefaultObjectAdapter}
             */
            getDefaultObjectAdapter(): Ice.ObjectAdapter | null;

            /**
             * Sets the object adapter that is associated by default with new outgoing connections created by this
             * communicator. This method has no effect on existing connections.
             *
             * @param adapter - The object adapter to associate by default with new outgoing connections.
             * @throws {@link CommunicatorDestroyedException} - Thrown when the communicator has been destroyed.
             *
             * @see {@link Connection#setAdapter}
             * @see {@link getDefaultObjectAdapter}
             */
            setDefaultObjectAdapter(adapter: Ice.ObjectAdapter | null): void;

            /**
             * Creates a new object adapter with a router.
             *
             * This operation creates a routed object adapter. If the `name` parameter is an empty string, a UUID will
             * be generated and used as the object adapter name.
             *
             * @param name - The object adapter name.
             * @param router - The router to associate with the object adapter.
             * @returns A promise that resolves to the created object adapter.
             * @throws {@link CommunicatorDestroyedException} - Thrown when the communicator has been destroyed.
             *
             * @see {@link createObjectAdapter}
             * @see {@link ObjectAdapter}
             * @see {@link Properties}
             */
            createObjectAdapterWithRouter(name: string, router: RouterPrx): Promise<Ice.ObjectAdapter>;

            /**
             * Retrieves the implicit context associated with this communicator.
             *
             * @returns The implicit context associated with this communicator, or `null` if the `Ice.ImplicitContext`
             * property is not set or is set to `None`.
             */
            getImplicitContext(): Ice.ImplicitContext | null;

            /**
             * Retrieves the properties associated with this communicator.
             *
             * @returns The properties of the communicator.
             */
            getProperties(): Ice.Properties;

            /**
             * Retrieves the logger associated with this communicator.
             *
             * @returns The logger of the communicator.
             */
            getLogger(): Ice.Logger;

            /**
             * Retrieves the default router for this communicator.
             *
             * @returns The default router of the communicator.
             * @throws {@link CommunicatorDestroyedException} - Thrown when the communicator has been destroyed.
             *
             * @see {@link setDefaultRouter}
             */
            getDefaultRouter(): RouterPrx | null;

            /**
             * Sets the communicator's default router.
             *
             * All newly created proxies will use this default router. To disable the default router, pass `null`.
             * Note that this operation has no effect on existing proxies.
             *
             * You can also set a router for an individual proxy by calling {@link ObjectPrx#ice_router} on the proxy.
             *
             * @param router - The default router to use for this communicator, or `null` to disable the default router.
             * @throws {@link CommunicatorDestroyedException} - Thrown when the communicator has been destroyed.
             *
             * @see {@link getDefaultRouter}
             * @see {@link createObjectAdapterWithRouter}
             */
            setDefaultRouter(router: RouterPrx | null): void;

            /**
             * Retrieves the communicator's default locator.
             *
             * @returns The default locator of the communicator.
             * @throws {@link CommunicatorDestroyedException} - Thrown when the communicator has been destroyed.
             *
             * @see {@link setDefaultLocator}
             */
            getDefaultLocator(): LocatorPrx | null;

            /**
             * Sets the communicator's default locator.
             *
             * All newly created proxies will use this default locator. To disable the default locator, pass `null`.
             * Note that this operation has no effect on existing proxies.
             *
             * You can also set a locator for an individual proxy by calling {@link ObjectPrx#ice_locator} on the proxy.
             *
             * @param locator - The default locator to use for this communicator, or `null` to disable the default
             * locator.
             * @throws {@link CommunicatorDestroyedException} - Thrown when the communicator has been destroyed.
             *
             * @see {@link getDefaultLocator}
             */
            setDefaultLocator(locator: LocatorPrx | null): void;

            /**
             * Flushes any pending batch requests for this communicator.
             *
             * This operation flushes all batch requests invoked on fixed proxies for all connections associated with the
             * communicator. Any errors that occur while flushing a connection are ignored.
             *
             * @returns A promise that resolves when the flush operation is complete.
             * @throws {@link CommunicatorDestroyedException} - Thrown synchronously when the communicator has been
             * destroyed.
             */
            flushBatchRequests(): Promise<void>;
        }
    }
}
