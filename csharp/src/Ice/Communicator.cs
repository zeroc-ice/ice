// Copyright (c) ZeroC, Inc.

#nullable enable

using Ice.Internal;
using System.Net.Security;

namespace Ice;

/// <summary>
/// Communicator is the central object in Ice. Its responsibilities include:
/// <list type="bullet">
/// <item>creating and managing outgoing connections</item>
/// <item>executing callbacks in its client thread pool</item>
/// <item>creating and destroying object adapters</item>
/// <item>loading plug-ins</item>
/// <item>managing properties (configuration), retries, logging, instrumentation, and more.</item>
/// </list>
/// A Communicator is usually the first object you create when programming with Ice.
/// You can create multiple communicators in a single program, but this is not common.
/// </summary>
/// <seealso cref="Logger"/>
/// <seealso cref="ObjectAdapter"/>
/// <seealso cref="Properties"/>
public sealed class Communicator : IDisposable, IAsyncDisposable
{
    /// <summary>
    /// Gets a task that completes when the communicator's shutdown completes. This task always completes successfully.
    /// </summary>
    /// <remarks>The shutdown of a communicator completes when all its incoming connections are closed. Awaiting this
    /// task is equivalent to calling <see cref="waitForShutdown" />.</remarks>
    /// <seealso cref="shutdown" />
    public Task shutdownCompleted
    {
        get
        {
            // It would be much nicer to wait asynchronously but doing so requires significant refactoring.
            var tcs = new TaskCompletionSource(); // created "on demand", when the user calls shutdownCompleted
            _ = Task.Run(() =>
            {
                waitForShutdown();
                tcs.SetResult();
            });
            return tcs.Task;
        }
    }

    internal Instance instance { get; }

    private const string _flushBatchRequests_name = "flushBatchRequests";

    /// <summary>
    /// Initializes a new instance of the <see cref="Communicator" /> class.
    /// </summary>
    /// <param name="initData">Options for the new communicator.</param>
    public Communicator(InitializationData? initData = null)
    {
        initData = initData is null ? new InitializationData() : initData with { };

        instance = new Instance();
        instance.initialize(this, initData);

        try
        {
            instance.finishSetup(this);
        }
        catch
        {
            instance.destroy();
            throw;
        }
    }

    /// <summary>
    /// Initializes a new instance of the <see cref="Communicator" /> class, using Ice properties parsed from
    /// command-line arguments. This constructor uses <paramref name="args"/> to create the <see cref="Properties"/>
    /// of the new communicator.
    /// </summary>
    /// <param name="args">The command-line arguments.</param>
    public Communicator(ref string[] args)
        : this(new InitializationData { properties = new Properties(ref args) })
    {
    }

    /// <summary>
    /// Disposes this communicator. This method calls <see cref="shutdown" /> implicitly. Calling dispose destroys all
    /// object adapters, and closes all outgoing connections. This method waits for all outstanding dispatches to
    /// complete before returning. This includes "bidirectional dispatches" that execute on outgoing connections.
    /// </summary>
    public void Dispose() => destroy();

    /// <summary>
    /// Disposes this communicator asynchronously. Like <see cref="Communicator.shutdownCompleted" />, this method
    /// waits for all outstanding dispatches to complete.
    /// </summary>
    /// <returns>A task that completes when the communicator is disposed.</returns>
    public ValueTask DisposeAsync()
    {
        // A truly async implementation would be nicer but requires significant refactoring.
        var tcs = new TaskCompletionSource();
        _ = Task.Run(() =>
        {
            Dispose(); // can block for a while
            tcs.SetResult();
        });

        return new(tcs.Task);
    }

    /// <summary>
    /// Destroys this communicator. It's an alias for <see cref="Dispose"/>.
    /// </summary>
    public void destroy() => instance.destroy();

    /// <summary>
    /// Shuts down this communicator. This method calls <see cref="ObjectAdapter.deactivate"/> on all object adapters
    /// created by this communicator. Shutting down a communicator has no effect on outgoing connections.
    /// </summary>
    /// <seealso cref="waitForShutdown" />
    public void shutdown()
    {
        try
        {
            instance.objectAdapterFactory().shutdown();
        }
        catch (CommunicatorDestroyedException)
        {
            // Ignore
        }
    }

    /// <summary>
    /// Waits for the shutdown of this communicator to complete.
    /// This method calls <see cref="ObjectAdapter.waitForDeactivate" /> on all object adapters created by this
    /// communicator. In a client application that does not accept incoming connections, this method returns as soon as
    /// another thread calls <see cref="shutdown" /> or <see cref="Dispose" /> on this communicator.
    /// </summary>
    public void waitForShutdown()
    {
        try
        {
            instance.objectAdapterFactory().waitForShutdown();
        }
        catch (CommunicatorDestroyedException)
        {
            // Ignore
        }
    }

    /// <summary>
    /// Checks whether or not <see cref="shutdown" /> was called on this communicator.
    /// </summary>
    /// <returns><see langword="true"/> if shutdown was called on this communicator; otherwise,
    /// <see langword="false"/>.</returns>
    public bool isShutdown()
    {
        try
        {
            return instance.objectAdapterFactory().isShutdown();
        }
        catch (CommunicatorDestroyedException)
        {
            return true;
        }
    }

    /// <summary>
    /// Converts a stringified proxy into a proxy.
    /// </summary>
    /// <param name="str">The stringified proxy to convert into a proxy.</param>
    /// <returns>The proxy, or null if <paramref name="str" /> is an empty string.</returns>
    /// <exception cref="ParseException">Thrown when <paramref name="str" /> is not a valid proxy string.</exception>
    /// <exception cref="CommunicatorDestroyedException">Thrown when the communicator has been destroyed.</exception>
    public ObjectPrx? stringToProxy(string str)
    {
        Reference? reference = instance.referenceFactory().create(str, "");
        return reference is not null ? new ObjectPrxHelper(reference) : null;
    }

    /// <summary>
    /// Converts a proxy into a string.
    /// </summary>
    /// <param name="proxy">The proxy to convert into a stringified proxy.</param>
    /// <returns>The stringified proxy, or an empty string if <paramref name="proxy" /> is null.</returns>
    public string proxyToString(ObjectPrx? proxy) =>
        proxy is null ? "" : ((ObjectPrxHelperBase)proxy).iceReference().ToString();

    /// <summary>
    /// Converts a set of proxy properties into a proxy. The "base" name supplied in the <paramref name="property" />
    /// argument refers to a property containing a stringified proxy, such as `MyProxy=id:tcp -h localhost -p 10000`.
    /// Additional properties configure local settings for the proxy.
    /// </summary>
    /// <param name="property">The base property name.</param>
    /// <returns>The proxy, or <c>null</c> if the property is not set.</returns>
    /// <exception cref="ParseException">Thrown when the property value is not a valid proxy string.</exception>
    /// <exception cref="CommunicatorDestroyedException">Thrown when the communicator has been destroyed.</exception>
    public ObjectPrx? propertyToProxy(string property)
    {
        string proxy = instance.initializationData().properties!.getProperty(property);
        Reference? reference = instance.referenceFactory().create(proxy, property);
        return reference is not null ? new ObjectPrxHelper(reference) : null;
    }

    /// <summary>
    /// Converts a proxy into a set of proxy properties.
    /// </summary>
    /// <param name="proxy">The proxy.</param>
    /// <param name="prefix">The base property name.</param>
    /// <returns>The property set.</returns>
    public Dictionary<string, string> proxyToProperty(ObjectPrx proxy, string prefix) =>
        ((ObjectPrxHelperBase)proxy).iceReference().toProperty(prefix);

    /// <summary>
    /// Converts an identity into a string.
    /// </summary>
    /// <param name="ident">The identity to convert into a string.</param>
    /// <returns>The "stringified" identity.</returns>
    /// <exception cref="ArgumentException">Thrown when the name of <paramref name="ident"/> is empty.</exception>
    public string identityToString(Identity ident) => Util.identityToString(ident, instance.toStringMode());

    /// <summary>
    /// Creates a new object adapter. The endpoints for the object adapter are taken from the property
    /// <c>name.Endpoints</c>.
    /// It is legal to create an object adapter with the empty string as its name. Such an object
    /// adapter is accessible via bidirectional connections or by collocated invocations.
    /// </summary>
    /// <param name="name">The object adapter name.</param>
    /// <param name="serverAuthenticationOptions">The SSL options for server connections.</param>
    /// <returns>The new object adapter.</returns>
    /// <exception cref="InitializationException">Thrown when a named object adapter is created for which no
    /// configuration can be found.</exception>
    /// <exception cref="CommunicatorDestroyedException">Thrown when the communicator has been destroyed.</exception>
    public ObjectAdapter createObjectAdapter(
        string name,
        SslServerAuthenticationOptions? serverAuthenticationOptions = null) =>
        instance.objectAdapterFactory().createObjectAdapter(name, null, serverAuthenticationOptions);

    /// <summary>
    /// Creates a new object adapter with endpoints. This method sets the property <c>name.Endpoints</c>,
    /// and then calls <see cref="createObjectAdapter"/>. It is provided as a convenience method.
    /// Calling this method with an empty name will result in a UUID being generated for the name.
    /// </summary>
    /// <param name="name">The object adapter name.</param>
    /// <param name="endpoints">The endpoints of the object adapter.</param>
    /// <param name="serverAuthenticationOptions">The SSL options for server connections.</param>
    /// <returns>The new object adapter.</returns>
    /// <exception cref="CommunicatorDestroyedException">Thrown when the communicator has been destroyed.</exception>
    public ObjectAdapter createObjectAdapterWithEndpoints(
        string name,
        string endpoints,
        SslServerAuthenticationOptions? serverAuthenticationOptions = null)
    {
        if (name.Length == 0)
        {
            name = Guid.NewGuid().ToString();
        }

        getProperties().setProperty(name + ".Endpoints", endpoints);
        return instance.objectAdapterFactory().createObjectAdapter(name, null, serverAuthenticationOptions);
    }

    /// <summary>
    /// Creates a new object adapter with a router.
    /// This method creates a routed object adapter. Calling this method with an empty name will result in a UUID
    /// being generated for the name.
    /// </summary>
    /// <param name="name">The object adapter name.</param>
    /// <param name="router">The router.</param>
    /// <returns>The new object adapter.</returns>
    /// <exception cref="CommunicatorDestroyedException">Thrown when the communicator has been destroyed.</exception>
    public ObjectAdapter createObjectAdapterWithRouter(string name, RouterPrx router)
    {
        if (name.Length == 0)
        {
            name = Guid.NewGuid().ToString();
        }

        //
        // We set the proxy properties here, although we still use the proxy supplied.
        //
        Dictionary<string, string> properties = proxyToProperty(router, name + ".Router");
        foreach (KeyValuePair<string, string> entry in properties)
        {
            getProperties().setProperty(entry.Key, entry.Value);
        }

        return instance.objectAdapterFactory().createObjectAdapter(name, router, serverAuthenticationOptions: null);
    }

    /// <summary>
    /// Gets the object adapter that is associated by default with new outgoing connections created by this
    /// communicator. This method returns null unless you set a non-null default object adapter using
    /// <see cref="setDefaultObjectAdapter" />.
    /// </summary>
    /// <returns>The object adapter associated by default with new outgoing connections.</returns>
    /// <exception cref="CommunicatorDestroyedException">Thrown when the communicator has been destroyed.</exception>
    /// <seealso cref="Connection.getAdapter" />
    public ObjectAdapter? getDefaultObjectAdapter() => instance.outgoingConnectionFactory().getDefaultObjectAdapter();

    /// <summary>
    /// Sets the object adapter that will be associated with new outgoing connections created by this communicator. This
    /// method has no effect on existing outgoing connections, or on incoming connections.
    /// </summary>
    /// <param name="adapter">The object adapter to associate with new outgoing connections.</param>
    /// <exception cref="CommunicatorDestroyedException">Thrown when the communicator has been destroyed.</exception>
    /// <seealso cref="Connection.setAdapter" />
    public void setDefaultObjectAdapter(ObjectAdapter? adapter) =>
        instance.outgoingConnectionFactory().setDefaultObjectAdapter(adapter);

    /// <summary>
    /// Gets the implicit context associated with this communicator.
    /// </summary>
    /// <returns>The implicit context associated with this communicator; returns null when the property
    /// Ice.ImplicitContext is not set or is set to None.</returns>
    public ImplicitContext getImplicitContext() => instance.getImplicitContext();

    /// <summary>
    /// Gets the properties for this communicator.
    /// </summary>
    /// <returns>This communicator's properties.</returns>
    public Properties getProperties() => instance.initializationData().properties!;

    /// <summary>
    /// Gets the logger for this communicator.
    /// </summary>
    /// <returns>This communicator's logger.</returns>
    public Logger getLogger() => instance.initializationData().logger!;

    /// <summary>
    /// Adds a Slice loader to this communicator, after the Slice loader set in <see cref="InitializationData" />(if
    /// any) and after other Slice loaders added by this method.
    /// </summary>
    /// <param name="loader"> The Slice loader to add.</param>
    /// <remarks>This method is not thread-safe and should only be called right after the communicator is created.
    /// It's provided for applications that cannot set the Slice loader in the <see cref="InitializationData" /> of the
    /// communicator, such as IceBox services.</remarks>
    public void addSliceLoader(SliceLoader loader) => instance.addSliceLoader(loader);

    /// <summary>
    /// Gets the observer resolver object for this communicator.
    /// </summary>
    /// <returns>This communicator's observer resolver object.</returns>
    public Instrumentation.CommunicatorObserver? getObserver() => instance.initializationData().observer;

    /// <summary>
    /// Gets the default router for this communicator.
    /// </summary>
    /// <returns>The default router for this communicator.</returns>
    /// <exception cref="CommunicatorDestroyedException">Thrown when the communicator has been destroyed.</exception>
    public RouterPrx? getDefaultRouter() => instance.referenceFactory().getDefaultRouter();

    /// <summary>
    /// Sets a default router for this communicator.
    /// All newly created proxies will use this default router. To disable the default router, null can be used. Note
    /// that this method has no effect on existing proxies. You can also set a router for an individual proxy by calling
    /// <see cref="ObjectPrx.ice_router(RouterPrx?)" /> on the proxy.
    /// </summary>
    /// <param name="router">The default router to use for this communicator.</param>
    /// <exception cref="CommunicatorDestroyedException">Thrown when the communicator has been destroyed.</exception>
    public void setDefaultRouter(RouterPrx? router) => instance.setDefaultRouter(router);

    /// <summary>
    /// Gets the default locator for this communicator.
    /// </summary>
    /// <returns>The default locator for this communicator.</returns>
    /// <exception cref="CommunicatorDestroyedException">Thrown when the communicator has been destroyed.</exception>
    public LocatorPrx? getDefaultLocator() => instance.referenceFactory().getDefaultLocator();

    /// <summary>
    /// Sets a default Ice locator for this communicator.
    /// All newly created proxy and object adapters will use this default locator. To disable the default locator, null
    /// can be used. Note that this method has no effect on existing proxies or object adapters.
    /// You can also set a locator for an individual proxy by calling <see cref="ObjectPrx.ice_locator(LocatorPrx?)" />
    /// on the proxy, or for an object adapter by calling <see cref="ObjectAdapter.setLocator(LocatorPrx)" /> on the
    /// object adapter.
    /// </summary>
    /// <param name="locator">The default locator to use for this communicator.</param>
    /// <exception cref="CommunicatorDestroyedException">Thrown when the communicator has been destroyed.</exception>
    public void setDefaultLocator(LocatorPrx? locator) => instance.setDefaultLocator(locator);

    /// <summary>
    /// Gets the plug-in manager for this communicator.
    /// </summary>
    /// <returns>This communicator's plug-in manager.</returns>
    /// <exception cref="CommunicatorDestroyedException">Thrown when the communicator has been destroyed.</exception>
    public PluginManager getPluginManager() => instance.pluginManager();

    /// <summary>
    /// Flushes any pending batch requests for this communicator.
    /// This means all batch requests invoked on fixed proxies for all connections associated with the communicator.
    /// Any errors that occur while flushing a connection are ignored.
    /// </summary>
    /// <param name="compress">Specifies whether or not the queued batch requests should be compressed before being sent
    /// over the wire.</param>
    /// <exception cref="CommunicatorDestroyedException">Thrown when the communicator has been destroyed.</exception>
    public void flushBatchRequests(CompressBatch compress)
    {
        try
        {
            var completed = new FlushBatchTaskCompletionCallback();
            var outgoing = new CommunicatorFlushBatchAsync(instance, completed);
            outgoing.invoke(_flushBatchRequests_name, compress, true);
            completed.Task.Wait();
        }
        catch (AggregateException ex)
        {
            throw ex.InnerException!;
        }
    }

    /// <summary>
    /// Flushes any pending batch requests for this communicator.
    /// This means all batch requests invoked on fixed proxies for all connections associated with the communicator.
    /// Any errors that occur while flushing a connection are ignored.
    /// </summary>
    /// <param name="compress">Specifies whether or not the queued batch requests should be compressed before being sent
    /// over the wire.</param>
    /// <param name="progress">The sent progress provider.</param>
    /// <param name="cancel">A cancellation token that receives the cancellation requests.</param>
    /// <returns>A task that completes when the flush completes for all connections.</returns>
    /// <exception cref="CommunicatorDestroyedException">Thrown synchronously when the communicator has been
    /// destroyed.</exception>
    public Task flushBatchRequestsAsync(
        CompressBatch compress,
        IProgress<bool>? progress = null,
        CancellationToken cancel = default)
    {
        var completed = new FlushBatchTaskCompletionCallback(progress, cancel);
        var outgoing = new CommunicatorFlushBatchAsync(instance, completed);
        outgoing.invoke(_flushBatchRequests_name, compress, false);
        return completed.Task;
    }

    /// <summary>
    /// Adds the Admin object with all its facets to the provided object adapter.
    /// If Ice.Admin.ServerId is set and the provided object adapter has a Locator, createAdmin registers the Admin's
    /// Process facet with the Locator's LocatorRegistry. createAdmin must only be called once; subsequent calls raise
    /// InitializationException.
    /// </summary>
    /// <param name="adminAdapter">The object adapter used to host the Admin object; if null and Ice.Admin.Endpoints is
    /// set, create, activate and use the Ice.Admin object adapter.</param>
    /// <param name="adminId">The identity of the Admin object.</param>
    /// <returns>A proxy to the main ("") facet of the Admin object.</returns>
    /// <exception cref="CommunicatorDestroyedException">Thrown when the communicator has been destroyed.</exception>
    public ObjectPrx createAdmin(ObjectAdapter adminAdapter, Identity adminId) =>
        instance.createAdmin(adminAdapter, adminId);

    /// <summary>
    /// Gets a proxy to the main facet of the Admin object.
    /// getAdmin also creates the Admin object and creates and activates the Ice.Admin object adapter to host this
    /// Admin object if Ice.Admin.Endpoints is set. The identity of the Admin object created by getAdmin is
    /// {value of Ice.Admin.InstanceName}/admin, or {UUID}/admin when  Ice.Admin.InstanceName is not set. If
    /// Ice.Admin.DelayCreation is 0 or not set, getAdmin is called  by the communicator initialization, after
    /// initialization of all plugins.
    /// </summary>
    /// <returns>A proxy to the main ("") facet of the Admin object, or a null proxy if no Admin object is configured.
    /// </returns>
    /// <exception cref="CommunicatorDestroyedException">Thrown when the communicator has been destroyed.</exception>
    public ObjectPrx? getAdmin() => instance.getAdmin();

    /// <summary>
    /// Adds a new facet to the Admin object.
    /// Adding a servant with a facet that is already registered throws AlreadyRegisteredException.
    /// </summary>
    /// <param name="servant">The servant that implements the new Admin facet.</param>
    /// <param name="facet">The name of the new Admin facet.</param>
    /// <exception cref="CommunicatorDestroyedException">Thrown when the communicator has been destroyed.</exception>
    public void addAdminFacet(Object servant, string facet) => instance.addAdminFacet(servant, facet);

    /// <summary>
    /// Removes a facet from the Admin object.
    /// Removing a facet that was not previously registered throws <see cref="NotRegisteredException" />.
    /// </summary>
    /// <param name="facet">The name of the Admin facet.</param>
    /// <returns>The servant associated with this Admin facet.</returns>
    /// <exception cref="CommunicatorDestroyedException">Thrown when the communicator has been destroyed.</exception>
    public Object removeAdminFacet(string facet) => instance.removeAdminFacet(facet);

    /// <summary>
    /// Returns a facet of the Admin object.
    /// </summary>
    /// <param name="facet">The name of the Admin facet.</param>
    /// <returns>The servant associated with this Admin facet, or null if no facet is registered with the given name.
    /// </returns>
    /// <exception cref="CommunicatorDestroyedException">Thrown when the communicator has been destroyed.</exception>
    public Object? findAdminFacet(string facet) => instance.findAdminFacet(facet);

    /// <summary>
    /// Returns a map of all facets of the Admin object.
    /// </summary>
    /// <returns>A collection containing all the facet names and servants of the Admin object.</returns>
    /// <exception cref="CommunicatorDestroyedException">Thrown when the communicator has been destroyed.</exception>
    public Dictionary<string, Object> findAllAdminFacets() => instance.findAllAdminFacets();
}

/// <summary>
/// The output mode for xxxToString methods such as identityToString and proxyToString.
/// The actual encoding format for
/// the string is the same for all modes: you don't need to specify an encoding format or mode when reading such a
/// string.
/// </summary>
public enum ToStringMode
{
    /// <summary>
    /// Characters with ordinal values greater than 127 are kept as-is in the resulting string.
    /// Non-printable ASCII
    /// characters with ordinal values 127 and below are encoded as \t, \n (etc.) or \unnnn.
    /// </summary>
    Unicode,

    /// <summary>
    /// Characters with ordinal values greater than 127 are encoded as universal character names in the resulting
    /// string: \unnnn for BMP characters and \Unnnnnnnn for non-BMP characters.
    /// Non-printable ASCII characters
    /// with ordinal values 127 and below are encoded as \t, \n (etc.) or \unnnn.
    /// </summary>
    ASCII,

    /// <summary>
    /// Characters with ordinal values greater than 127 are encoded as a sequence of UTF-8 bytes using octal escapes.
    /// Non-printable ASCII characters with ordinal values 127 and below are encoded as \t, \n (etc.) or an octal
    /// escape. Use this mode to generate strings compatible with Ice 3.6 and earlier.
    /// </summary>
    Compat
}
