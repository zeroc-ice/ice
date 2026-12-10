// Copyright (c) ZeroC, Inc.

using System.Net.Security;

namespace Ice.Internal;

internal sealed class WSEndpoint : EndpointI
{
    internal WSEndpoint(ProtocolInstance instance, EndpointI del, string res)
    {
        _instance = instance;
        _delegate = del;
        _resource = res;
    }

    internal WSEndpoint(ProtocolInstance instance, EndpointI del, List<string> args)
    {
        _instance = instance;
        _delegate = del;

        initWithOptions(args);

        _resource ??= "/";

        if (checkResourceAndHost() is string problem)
        {
            throw new ParseException(problem);
        }
    }

    internal WSEndpoint(ProtocolInstance instance, EndpointI del, Ice.InputStream s)
    {
        _instance = instance;
        _delegate = del;

        _resource = s.readString();

        if (checkResourceAndHost() is string problem)
        {
            throw new MarshalException(problem);
        }
    }

    public override EndpointInfo getInfo() => new WSEndpointInfo(_delegate.getInfo(), _resource);

    public override short type() => _delegate.type();

    public override string protocol() => _delegate.protocol();

    public override void streamWriteImpl(Ice.OutputStream s)
    {
        _delegate.streamWriteImpl(s);
        s.writeString(_resource);
    }

    public override int timeout() => _delegate.timeout();

    public override EndpointI timeout(int timeout)
    {
        if (timeout == _delegate.timeout())
        {
            return this;
        }
        else
        {
            return new WSEndpoint(_instance, _delegate.timeout(timeout), _resource);
        }
    }

    public override string connectionId() => _delegate.connectionId();

    public override EndpointI connectionId(string connectionId)
    {
        if (connectionId.Equals(_delegate.connectionId(), StringComparison.Ordinal))
        {
            return this;
        }
        else
        {
            return new WSEndpoint(_instance, _delegate.connectionId(connectionId), _resource);
        }
    }

    public override bool compress() => _delegate.compress();

    public override EndpointI compress(bool compress)
    {
        if (compress == _delegate.compress())
        {
            return this;
        }
        else
        {
            return new WSEndpoint(_instance, _delegate.compress(compress), _resource);
        }
    }

    public override bool datagram() => _delegate.datagram();

    public override bool secure() => _delegate.secure();

    public override Transceiver transceiver() => null;

    private sealed class EndpointI_connectorsI : EndpointI_connectors
    {
        public EndpointI_connectorsI(ProtocolInstance instance, string host, string res, EndpointI_connectors cb)
        {
            _instance = instance;
            _host = host;
            _resource = res;
            _callback = cb;
        }

        public void connectors(List<Connector> connectors)
        {
            var l = new List<Connector>();
            foreach (Connector c in connectors)
            {
                l.Add(new WSConnector(_instance, c, _host, _resource));
            }
            _callback.connectors(l);
        }

        public void exception(Ice.LocalException ex) => _callback.exception(ex);

        private readonly ProtocolInstance _instance;
        private readonly string _host;
        private readonly string _resource;
        private readonly EndpointI_connectors _callback;
    }

    public override void connectors_async(EndpointI_connectors callback)
    {
        string host = "";
        for (Ice.EndpointInfo p = _delegate.getInfo(); p != null; p = p.underlying)
        {
            if (p is Ice.IPEndpointInfo)
            {
                var ipInfo = (Ice.IPEndpointInfo)p;
                host = ipInfo.host + ":" + ipInfo.port;
                break;
            }
        }
        _delegate.connectors_async(new EndpointI_connectorsI(_instance, host, _resource, callback));
    }

    public override Acceptor acceptor(string adapterName, SslServerAuthenticationOptions serverAuthenticationOptions)
    {
        // Parse AllowedOrigins before creating the delegate acceptor so a malformed property doesn't leave an open
        // socket behind.
        HashSet<string> allowedOrigins;
        if (adapterName.Length > 0)
        {
            string propertyName = $"{adapterName}.AllowedOrigins";
            allowedOrigins = parseAllowedOrigins(_instance.properties().getPropertyAsList(propertyName), propertyName);
        }
        else
        {
            allowedOrigins = new HashSet<string>();
        }
        return new WSAcceptor(
            this,
            _instance,
            _delegate.acceptor(adapterName, serverAuthenticationOptions),
            allowedOrigins);
    }

    // Parse the values of the ObjectAdapter property "AllowedOrigins" into a canonicalized set of origins.
    // Each entry is "scheme://host[:port]", lowercased, with the default port for the scheme (80/443) omitted.
    // The literal "*" disables enforcement; in that case the returned set is empty, since handleRequest treats an
    // empty allowlist as "allow any origin" -- the two cases (unset and wildcard) collapse into one.
    // Throws PropertyException if any entry is not a syntactically valid origin; propertyName is included in the
    // message so the operator can identify which adapter is misconfigured.
    private static HashSet<string> parseAllowedOrigins(string[] entries, string propertyName)
    {
        var result = new HashSet<string>();
        foreach (string entry in entries)
        {
            if (entry == "*")
            {
                return new HashSet<string>();
            }
            try
            {
                result.Add(WSTransceiver.canonicalizeOrigin(entry));
            }
            catch (ArgumentException)
            {
                throw new PropertyException($"malformed origin '{entry}' in property '{propertyName}'");
            }
        }
        return result;
    }

    public WSEndpoint endpoint(EndpointI delEndp)
    {
        if (delEndp == _delegate)
        {
            return this;
        }
        else
        {
            return new WSEndpoint(_instance, delEndp, _resource);
        }
    }

    public override List<EndpointI> expandHost() =>
        _delegate.expandHost().Select(e => endpoint(e) as EndpointI).ToList();

    public override bool isLoopbackOrMulticast() => _delegate.isLoopbackOrMulticast();

    public override EndpointI toPublishedEndpoint(string publishedHost) =>
        endpoint(_delegate.toPublishedEndpoint(publishedHost));

    public override bool equivalent(EndpointI endpoint)
    {
        if (!(endpoint is WSEndpoint))
        {
            return false;
        }
        var wsEndpointI = (WSEndpoint)endpoint;
        return _delegate.equivalent(wsEndpointI._delegate);
    }

    public override string options()
    {
        //
        // WARNING: Certain features, such as proxy validation in Glacier2,
        // depend on the format of proxy strings. Changes to toString() and
        // methods called to generate parts of the reference string could break
        // these features. Please review for all features that depend on the
        // format of proxyToString() before changing this and related code.
        //
        string s = _delegate.options();

        if (_resource != null && _resource.Length > 0)
        {
            s += " -r ";
            bool addQuote = _resource.Contains(':', StringComparison.Ordinal);
            if (addQuote)
            {
                s += "\"";
            }
            s += _resource;
            if (addQuote)
            {
                s += "\"";
            }
        }

        return s;
    }

    public override int GetHashCode() => HashCode.Combine(_delegate.GetHashCode(), _resource);

    public override int CompareTo(EndpointI obj)
    {
        if (!(obj is WSEndpoint))
        {
            return type() < obj.type() ? -1 : 1;
        }

        var p = (WSEndpoint)obj;
        if (this == p)
        {
            return 0;
        }

        int v = string.Compare(_resource, p._resource, StringComparison.Ordinal);
        if (v != 0)
        {
            return v;
        }

        return _delegate.CompareTo(p._delegate);
    }

    protected override bool checkOption(string option, string argument, string endpoint)
    {
        switch (option[1])
        {
            case 'r':
            {
                _resource = argument ?? throw new ParseException(
                    $"no argument provided for -r option in endpoint '{endpoint}{_delegate.options()}'");
                return true;
            }

            default:
            {
                return false;
            }
        }
    }

    /// <summary>Checks whether a string can be written into the HTTP upgrade request of a WebSocket connection: the
    /// request target and the Host header field of an HTTP request contain no space or control character.</summary>
    /// <param name="value">The resource or the host of a WebSocket endpoint.</param>
    /// <returns><see langword="true"/> if <paramref name="value"/> contains a space or an ASCII control character;
    /// otherwise, <see langword="false"/>.</returns>
    private static bool hasSpaceOrControlCharacter(string value) => value.Any(c => c <= 0x20 || c == 0x7f);

    /// <summary>Checks the resource of this endpoint and the host of its underlying endpoint.</summary>
    /// <returns>The description of the first problem found, or <see langword="null"/> when the resource and the host
    /// are valid.</returns>
    private string checkResourceAndHost()
    {
        if (hasSpaceOrControlCharacter(_resource))
        {
            return "The resource of the WebSocket endpoint contains a space or a control character.";
        }
        for (Ice.EndpointInfo p = _delegate.getInfo(); p != null; p = p.underlying)
        {
            if (p is Ice.IPEndpointInfo ipInfo)
            {
                return hasSpaceOrControlCharacter(ipInfo.host) ?
                    "The host of the WebSocket endpoint contains a space or a control character." : null;
            }
        }
        return null;
    }

    private readonly ProtocolInstance _instance;
    private readonly EndpointI _delegate;
    private string _resource;
}

public class WSEndpointFactory : EndpointFactoryWithUnderlying
{
    public WSEndpointFactory(ProtocolInstance instance, short type)
        : base(instance, type)
    {
    }

    public override EndpointFactory cloneWithUnderlying(ProtocolInstance instance, short underlying) =>
        new WSEndpointFactory(instance, underlying);

    protected override EndpointI createWithUnderlying(EndpointI underlying, List<string> args, bool oaEndpoint) =>
        new WSEndpoint(instance_, underlying, args);

    protected override EndpointI readWithUnderlying(EndpointI underlying, Ice.InputStream s) =>
        new WSEndpoint(instance_, underlying, s);
}
