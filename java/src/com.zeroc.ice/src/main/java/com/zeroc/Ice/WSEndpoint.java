// Copyright (c) ZeroC, Inc.

package com.zeroc.Ice;

import com.zeroc.Ice.SSL.SSLEngineFactory;

import java.util.ArrayList;
import java.util.List;
import java.util.stream.Collectors;

final class WSEndpoint extends EndpointI {
    public WSEndpoint(ProtocolInstance instance, EndpointI del, String res) {
        _instance = instance;
        _delegate = del;
        _resource = res;
    }

    public WSEndpoint(ProtocolInstance instance, EndpointI del, ArrayList<String> args) {
        _instance = instance;
        _delegate = del;

        initWithOptions(args);

        if (_resource == null) {
            _resource = "/";
        }

        String problem = checkResourceAndHost();
        if (problem != null) {
            throw new ParseException(problem);
        }
    }

    public WSEndpoint(ProtocolInstance instance, EndpointI del, InputStream s) {
        _instance = instance;
        _delegate = del;
        _resource = s.readString();

        String problem = checkResourceAndHost();
        if (problem != null) {
            throw new MarshalException(problem);
        }
    }

    @Override
    public EndpointInfo getInfo() {
        return new WSEndpointInfo(_delegate.getInfo(), _resource);
    }

    @Override
    public short type() {
        return _delegate.type();
    }

    @Override
    public String protocol() {
        return _delegate.protocol();
    }

    @Override
    public void streamWriteImpl(OutputStream s) {
        _delegate.streamWriteImpl(s);
        s.writeString(_resource);
    }

    @Override
    public int timeout() {
        return _delegate.timeout();
    }

    @Override
    public EndpointI timeout(int timeout) {
        if (timeout == _delegate.timeout()) {
            return this;
        } else {
            return new WSEndpoint(_instance, _delegate.timeout(timeout), _resource);
        }
    }

    @Override
    public String connectionId() {
        return _delegate.connectionId();
    }

    @Override
    public EndpointI connectionId(String connectionId) {
        if (connectionId.equals(_delegate.connectionId())) {
            return this;
        } else {
            return new WSEndpoint(_instance, _delegate.connectionId(connectionId), _resource);
        }
    }

    @Override
    public boolean compress() {
        return _delegate.compress();
    }

    @Override
    public EndpointI compress(boolean compress) {
        if (compress == _delegate.compress()) {
            return this;
        } else {
            return new WSEndpoint(_instance, _delegate.compress(compress), _resource);
        }
    }

    @Override
    public boolean datagram() {
        return _delegate.datagram();
    }

    @Override
    public boolean secure() {
        return _delegate.secure();
    }

    @Override
    public Transceiver transceiver() {
        return null;
    }

    @Override
    public void connectors_async(final EndpointI_connectors callback) {
        IPEndpointInfo ipInfo = null;
        for (EndpointInfo p = _delegate.getInfo(); p != null; p = p.underlying) {
            if (p instanceof IPEndpointInfo) {
                ipInfo = (IPEndpointInfo) p;
                break;
            }
        }
        final String host = ipInfo != null ? (ipInfo.host + ":" + ipInfo.port) : "";
        EndpointI_connectors cb =
            new EndpointI_connectors() {
                @Override
                public void connectors(List<Connector> connectors) {
                    List<Connector> l = new ArrayList<>();
                    for (Connector c : connectors) {
                        l.add(new WSConnector(_instance, c, host, _resource));
                    }
                    callback.connectors(l);
                }

                @Override
                public void exception(LocalException ex) {
                    callback.exception(ex);
                }
            };
        _delegate.connectors_async(cb);
    }

    @Override
    public Acceptor acceptor(String adapterName, SSLEngineFactory factory) {
        // Parse AllowedOrigins before creating the delegate acceptor so a malformed property doesn't leave an open
        // server socket behind.
        java.util.Set<String> allowedOrigins;
        if (adapterName.isEmpty()) {
            allowedOrigins = new java.util.HashSet<>();
        } else {
            String propertyName = adapterName + ".AllowedOrigins";
            allowedOrigins =
                parseAllowedOrigins(_instance.properties().getPropertyAsList(propertyName), propertyName);
        }
        Acceptor delAcc = _delegate.acceptor(adapterName, factory);
        return new WSAcceptor(this, _instance, delAcc, allowedOrigins);
    }

    // Parse the values of the ObjectAdapter property "AllowedOrigins" into a canonicalized set of origins.
    // Each entry is "scheme://host[:port]", lowercased, with the default port for the scheme (80/443) omitted.
    // The literal "*" disables enforcement; in that case the returned set is empty, since handleRequest treats an
    // empty allowlist as "allow any origin" -- the two cases (unset and wildcard) collapse into one.
    // Throws PropertyException if any entry is not a syntactically valid origin; propertyName is included in the
    // message so the operator can identify which adapter is misconfigured.
    private static java.util.Set<String> parseAllowedOrigins(String[] entries, String propertyName) {
        java.util.Set<String> result = new java.util.HashSet<>();
        for (String entry : entries) {
            if ("*".equals(entry)) {
                return new java.util.HashSet<>();
            }
            try {
                result.add(WSTransceiver.canonicalizeOrigin(entry));
            } catch (IllegalArgumentException ex) {
                throw new PropertyException("malformed origin '" + entry + "' in property '" + propertyName + "'");
            }
        }
        return result;
    }

    public WSEndpoint endpoint(EndpointI delEndp) {
        if (delEndp == _delegate) {
            return this;
        } else {
            return new WSEndpoint(_instance, delEndp, _resource);
        }
    }

    @Override
    public List<EndpointI> expandHost() {
        return _delegate.expandHost().stream().map(this::endpoint).collect(Collectors.toList());
    }

    @Override
    public boolean isLoopbackOrMulticast() {
        return _delegate.isLoopbackOrMulticast();
    }

    @Override
    public EndpointI toPublishedEndpoint(String publishedHost) {
        return endpoint(_delegate.toPublishedEndpoint(publishedHost));
    }

    @Override
    public boolean equivalent(EndpointI endpoint) {
        if (!(endpoint instanceof WSEndpoint)) {
            return false;
        }
        WSEndpoint wsEndpointI = (WSEndpoint) endpoint;
        return _delegate.equivalent(wsEndpointI._delegate);
    }

    @Override
    public int hashCode() {
        int h = _delegate.hashCode();
        h = HashUtil.hashAdd(h, _resource);
        return h;
    }

    @Override
    public String options() {
        //
        // WARNING: Certain features, such as proxy validation in Glacier2,
        // depend on the format of proxy strings. Changes to toString() and
        // methods called to generate parts of the reference string could break
        // these features. Please review for all features that depend on the
        // format of proxyToString() before changing this and related code.
        //
        String s = _delegate.options();

        if (_resource != null && !_resource.isEmpty()) {
            s += " -r ";
            boolean addQuote = _resource.indexOf(':') != -1;
            if (addQuote) {
                s += "\"";
            }
            s += _resource;
            if (addQuote) {
                s += "\"";
            }
        }

        return s;
    }

    @Override
    public int compareTo(EndpointI obj) {
        if (!(obj instanceof WSEndpoint)) {
            return type() < obj.type() ? -1 : 1;
        }

        WSEndpoint p = (WSEndpoint) obj;
        if (this == p) {
            return 0;
        }

        int v = _resource.compareTo(p._resource);
        if (v != 0) {
            return v;
        }

        return _delegate.compareTo(p._delegate);
    }

    public EndpointI delegate() {
        return _delegate;
    }

    @Override
    protected boolean checkOption(String option, String argument, String endpoint) {
        if (option.charAt(1) == 'r') {
            if (argument == null) {
                throw new ParseException(
                    "no argument provided for -r option in endpoint '" + endpoint + _delegate.options() + "'");
            }
            _resource = argument;
            return true;
        }
        return false;
    }

    /**
     * Checks whether a string can be written into the HTTP upgrade request of a WebSocket connection: the request
     * target and the Host header field of an HTTP request contain no space or control character.
     *
     * @param value the resource or the host of a WebSocket endpoint
     * @return {@code true} if {@code value} contains a space or an ASCII control character, {@code false} otherwise
     */
    private static boolean hasSpaceOrControlCharacter(String value) {
        return value.chars().anyMatch(c -> c <= 0x20 || c == 0x7f);
    }

    /**
     * Checks the resource of this endpoint and the host of its underlying endpoint.
     *
     * @return the description of the first problem found, or {@code null} when the resource and the host are valid
     */
    private String checkResourceAndHost() {
        if (hasSpaceOrControlCharacter(_resource)) {
            return "the resource of the WebSocket endpoint contains a space or a control character";
        }
        for (EndpointInfo p = _delegate.getInfo(); p != null; p = p.underlying) {
            if (p instanceof IPEndpointInfo) {
                return hasSpaceOrControlCharacter(((IPEndpointInfo) p).host)
                    ? "the host of the WebSocket endpoint contains a space or a control character"
                    : null;
            }
        }
        return null;
    }

    private final ProtocolInstance _instance;
    private EndpointI _delegate;
    private String _resource;
}
