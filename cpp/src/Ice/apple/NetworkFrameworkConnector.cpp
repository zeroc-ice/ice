// Copyright (c) ZeroC, Inc.

#include "../Network.h"

#if defined(ICE_USE_NETWORK_FRAMEWORK)

#    include "../Network.h"
#    include "../NetworkProxy.h"
#    include "../ProtocolInstance.h"
#    include "Ice/LocalExceptions.h"
#    include "NetworkFrameworkConnector.h"
#    include "NetworkFrameworkProxy.h"
#    include "NetworkFrameworkTransceiver.h"

#    include <cassert>
#    include <utility>

using namespace std;
using namespace Ice;
using namespace IceInternal;

namespace
{
    NetworkRef<nw_endpoint_t> createEndpoint(const string& host, int port)
    {
        auto endpoint =
            NetworkRef<nw_endpoint_t>::adopt(nw_endpoint_create_host(host.c_str(), to_string(port).c_str()));
        if (!endpoint)
        {
            throw ConnectFailedException(__FILE__, __LINE__, 0);
        }
        return endpoint;
    }
}

TransceiverPtr
IceInternal::NetworkFrameworkConnector::connect()
{
    NetworkRef<nw_parameters_t> parameters = createTcpParameters(NW_PARAMETERS_DISABLE_PROTOCOL);
    if (!parameters)
    {
        throw ConnectFailedException(__FILE__, __LINE__, 0);
    }
    return connect(Protocol::TCP, std::move(parameters));
}

shared_ptr<NetworkFrameworkTransceiver>
IceInternal::NetworkFrameworkConnector::connect(Protocol protocol, NetworkRef<nw_parameters_t> parameters) const
{
    assert(parameters);

    // With a network proxy, the connection is established with the proxy: see Protocol for the proxy handshake.
    string host = _host;
    int port = _port;
    shared_ptr<NetworkFrameworkProxy::HandshakeFailure> proxyFailure;
    if (_proxy)
    {
        addrToAddressAndPort(_proxy->getAddress(), host, port);
        if (protocol == Protocol::TLS)
        {
            proxyFailure = make_shared<NetworkFrameworkProxy::HandshakeFailure>();
            NetworkFrameworkProxy::insertHandshake(parameters.get(), _proxy, _addr, proxyFailure);
        }
    }
    NetworkRef<nw_endpoint_t> endpoint = createEndpoint(host, port);

    // The source address configured on the endpoint (--sourceAddress), if any.
    if (isAddressValid(_sourceAddr))
    {
        auto localEndpoint = NetworkRef<nw_endpoint_t>::adopt(nw_endpoint_create_address(&_sourceAddr.sa));
        if (!localEndpoint)
        {
            throw ConnectFailedException(__FILE__, __LINE__, 0);
        }
        nw_parameters_set_local_endpoint(parameters.get(), localEndpoint.get());
    }

    auto connection = NetworkRef<nw_connection_t>::adopt(nw_connection_create(endpoint.get(), parameters.get()));
    if (!connection)
    {
        throw ConnectFailedException(__FILE__, __LINE__, 0);
    }

    // The transceiver owns the connection. With a proxy, it describes the connection with the destination address.
    auto transceiver = make_shared<NetworkFrameworkTransceiver>(
        _instance,
        std::move(connection),
        protocol == Protocol::TLS,
        _proxy,
        _addr);
    transceiver->setProxyFailure(std::move(proxyFailure));
    return transceiver;
}

int16_t
IceInternal::NetworkFrameworkConnector::type() const
{
    return _instance->type();
}

string
IceInternal::NetworkFrameworkConnector::toString() const
{
    return _host + ":" + to_string(_port);
}

bool
IceInternal::NetworkFrameworkConnector::operator==(const Connector& r) const
{
    const auto* p = dynamic_cast<const NetworkFrameworkConnector*>(&r);
    if (!p)
    {
        return false;
    }

    if (_host != p->_host)
    {
        return false;
    }

    if (_port != p->_port)
    {
        return false;
    }

    if (_timeout != p->_timeout)
    {
        return false;
    }

    if (compareAddress(_sourceAddr, p->_sourceAddr) != 0)
    {
        return false;
    }

    if (_connectionId != p->_connectionId)
    {
        return false;
    }

    return true;
}

bool
IceInternal::NetworkFrameworkConnector::operator<(const Connector& r) const
{
    const auto* p = dynamic_cast<const NetworkFrameworkConnector*>(&r);
    if (!p)
    {
        return type() < r.type();
    }

    if (_host < p->_host)
    {
        return true;
    }
    else if (p->_host < _host)
    {
        return false;
    }

    if (_port < p->_port)
    {
        return true;
    }
    else if (p->_port < _port)
    {
        return false;
    }

    if (_timeout < p->_timeout)
    {
        return true;
    }
    else if (p->_timeout < _timeout)
    {
        return false;
    }

    int rc = compareAddress(_sourceAddr, p->_sourceAddr);
    if (rc < 0)
    {
        return true;
    }
    else if (rc > 0)
    {
        return false;
    }

    return _connectionId < p->_connectionId;
}

IceInternal::NetworkFrameworkConnector::NetworkFrameworkConnector(
    ProtocolInstancePtr instance,
    const Address& addr,
    NetworkProxyPtr proxy,
    const Address& sourceAddr,
    int32_t timeout,
    string connectionId)
    : _instance(std::move(instance)),
      _addr(addr),
      _proxy(std::move(proxy)),
      _port(0),
      _sourceAddr(sourceAddr),
      _timeout(timeout),
      _connectionId(std::move(connectionId))
{
    addrToAddressAndPort(_addr, _host, _port);
}

IceInternal::NetworkFrameworkConnector::~NetworkFrameworkConnector() = default;

#endif
