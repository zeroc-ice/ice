// Copyright (c) ZeroC, Inc.

#ifndef ICE_NETWORK_FRAMEWORK_PROXY_H
#define ICE_NETWORK_FRAMEWORK_PROXY_H

#include "../Network.h"
#include "../NetworkProxyF.h"

#include <Network/Network.h>

#include <exception>
#include <memory>
#include <mutex>

// The network proxy handshake of the TLS connections of Network.framework.
//
// Network.framework starts the TLS handshake as soon as the transport connection is established, so the transceiver
// cannot perform the proxy handshake on the connection first, as it does for plain TCP connections. The handshake is
// instead performed by a framer, a protocol of the connection placed between TCP and TLS: TLS only starts once the
// framer reports that it is ready, which it does when the proxy accepted the request. From then on the framer passes
// the data through untouched.
namespace IceInternal::NetworkFrameworkProxy
{
    // The reason the proxy handshake of one connection failed: the exception NetworkProxy reported, which the
    // connection reports instead of a generic connection failure. Shared by the framer, which runs on a dispatch
    // queue, and the transceiver, which reads it once the connection failed.
    class HandshakeFailure
    {
    public:
        void record(std::exception_ptr exception)
        {
            std::lock_guard lock(_mutex);
            _exception = std::move(exception);
        }

        // Returns the exception of the failed handshake, or null when the proxy handshake did not fail.
        [[nodiscard]] std::exception_ptr exception() const
        {
            std::lock_guard lock(_mutex);
            return _exception;
        }

    private:
        mutable std::mutex _mutex;
        std::exception_ptr _exception;
    };

    // Places the handshake with proxy for the destination address below the application protocols of parameters
    // (TLS). The connection created from these parameters must be established with the proxy. failure records why
    // the handshake failed.
    void insertHandshake(
        nw_parameters_t parameters,
        NetworkProxyPtr proxy,
        const Address& destination,
        std::shared_ptr<HandshakeFailure> failure);
}

#endif
