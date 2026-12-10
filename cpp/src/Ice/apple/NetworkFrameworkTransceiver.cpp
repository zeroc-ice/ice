// Copyright (c) ZeroC, Inc.

#include "../Network.h"

#if defined(ICE_USE_NETWORK_FRAMEWORK)

#    include "../NetworkProxy.h"
#    include "../ProtocolInstance.h"
#    include "Ice/Buffer.h"
#    include "Ice/Connection.h"
#    include "Ice/LocalExceptions.h"
#    include "Ice/LoggerUtil.h"
#    include "Ice/SSL/ConnectionInfo.h"
#    include "NetworkFrameworkTLS.h"
#    include "NetworkFrameworkTransceiver.h"

#    include <Security/Security.h>

#    include <cerrno>
#    include <cstring>
#    include <sstream>
#    include <utility>

using namespace std;
using namespace Ice;
using namespace IceInternal;

using AsyncState = IceInternal::NetworkFrameworkTransceiver::AsyncState;

namespace
{
    // Formats an endpoint like addrToString formats a socket address, for example 127.0.0.1:4061 or [::1]:4061. An
    // endpoint that is not an address, such as the host name an outgoing connection is created for, is formatted as
    // host:port.
    string nwEndpointToString(nw_endpoint_t endpoint)
    {
        if (nw_endpoint_get_type(endpoint) == nw_endpoint_type_address)
        {
            const sockaddr* address = nw_endpoint_get_address(endpoint);
            if (address && address->sa_len <= sizeof(sockaddr_storage))
            {
                Address addr;
                memcpy(&addr.saStorage, address, address->sa_len);
                return addrToString(addr);
            }
        }
        const char* host = nw_endpoint_get_hostname(endpoint);
        return string{host ? host : ""} + ":" + to_string(nw_endpoint_get_port(endpoint));
    }

    // How many bytes a receive asks for when the connection needs fewer: the surplus is kept for the next reads, so
    // one receive (one dispatch block and one thread pool completion) can deliver several small messages instead of
    // two receives for each message (its header, then its body). 64 KiB holds several maximum-size TLS records and
    // many small requests or replies, and bounds what a connection keeps buffered, in particular while it does not
    // read, for example when its adapter is held. Larger needs, such as the body of a large message, are requested
    // with their full length.
    constexpr size_t readAheadSize = 64 * 1024;

    // How many bytes write() hands to Network.framework before their send completions run, the equivalent of the
    // socket send buffer the BSD transports write into. A write that finds this many bytes in flight is asynchronous:
    // it completes once the bytes in flight drop to sendResumeSize, so a large message is never buffered beyond
    // sendCapacity. With 512 KiB a client writes about as much to a peer that does not read as it does with a BSD
    // socket on loopback before a write becomes asynchronous, which the tests of the back pressure rely on. A larger
    // capacity only made 16 MiB messages over TCP faster on loopback.
    constexpr size_t sendCapacity = 512 * 1024;
    constexpr size_t sendResumeSize = sendCapacity / 2;

    // How long close() lets the sends in flight complete before it cancels the connection anyway, see close().
    constexpr int64_t sendDrainTimeoutSeconds = 10;

    // The functions below are called with the state mutex held.

    // Completes the operation with its result and posts its completion to the selector, unless the operation was
    // already completed: the selector receives exactly one completion per started operation.
    template<typename Result>
    void complete(AsyncState& state, AsyncOperation<Result>& operation, SocketOperation kind, Result result)
    {
        if (operation.complete(std::move(result)))
        {
            state.nativeInfo->completed(kind);
        }
    }

    // Cancellation is the terminal result of the pending operations: the thread pool waits for their completions
    // before it finishes the connection. The blocks Network.framework invokes for these operations afterwards
    // complete nothing.
    void cancel(AsyncState& state)
    {
        complete(state, state.connect, SocketOperationConnect, AsyncState::ConnectResult{ECANCELED, false});
        complete(state, state.read, SocketOperationRead, AsyncState::ReadResult{{}, 0, ECANCELED});
        complete(state, state.write, SocketOperationWrite, AsyncState::WriteResult{0, ECANCELED});
    }

    // Completes a pending write operation of a connected connection once there is room for more data, or once a
    // send failed.
    void completeWriteIfRoom(AsyncState& state)
    {
        if (state.sendError != 0 || state.unsent <= sendResumeSize)
        {
            complete(state, state.write, SocketOperationWrite, AsyncState::WriteResult{0, state.sendError});
        }
    }

    // Takes the queued send data. Returns null, and clears the sending state, when nothing is queued.
    //
    // Only one nw_connection_send is outstanding at a time: the data written in the meantime is queued and the
    // completion of the outstanding send sends it all at once. With one send per message, many small messages written
    // back to back kept Network.framework's connection queue busy with small writes and the receives of the process's
    // connections were delayed by more than a second. The queued data is at most sendCapacity bytes and is sent in one
    // piece: sending it in halves made 1 MiB messages slower on loopback.
    DispatchRef<dispatch_data_t> takeQueuedSend(AsyncState& state)
    {
        if (!state.queuedSend)
        {
            state.sendConnection.reset();
        }
        return std::move(state.queuedSend);
    }

    // Sends data, which takeQueuedSend returned, on the connection of state.sendConnection. Called without the state
    // mutex. The completion sends the data queued in the meantime, if any.
    void startSend(const shared_ptr<AsyncState>& state, DispatchRef<dispatch_data_t> data)
    {
        const size_t length = dispatch_data_get_size(data.get());
        nw_connection_t connection;
        {
            lock_guard lock(state->mutex);
            connection = state->sendConnection.get(); // Released once no send is outstanding, see takeQueuedSend.
        }
        auto async = state; // The block captures a copy: it can run after the transceiver is destroyed.
        nw_connection_send(connection, data.get(), NW_CONNECTION_DEFAULT_MESSAGE_CONTEXT, true, ^(nw_error_t error) {
          DispatchRef<dispatch_data_t> next;
          NetworkRef<nw_connection_t> cancelConnection;
          {
              lock_guard lock(async->mutex);
              assert(async->unsent >= length);
              async->unsent -= length;
              if (error && async->sendError == 0)
              {
                  async->sendError = nw_error_get_error_code(error);
              }
              if (async->sendError != 0)
              {
                  // The connection failed: the queued data is dropped, the next write reports the error.
                  if (async->queuedSend)
                  {
                      async->unsent -= dispatch_data_get_size(async->queuedSend.get());
                      async->queuedSend.reset();
                  }
              }
              next = takeQueuedSend(*async);
              completeWriteIfRoom(*async);
              if (async->unsent == 0 || async->sendError != 0)
              {
                  cancelConnection = std::move(async->cancelAfterSends);
              }
          }
          if (next)
          {
              startSend(async, std::move(next));
          }
          if (cancelConnection)
          {
              nw_connection_cancel(cancelConnection.get()); // The deferred cancel of close().
          }
        });
    }

    AsyncState::ConnectResult connectFailure(nw_error_t error)
    {
        if (!error)
        {
            return {ECONNREFUSED, false};
        }
        return {nw_error_get_error_code(error), nw_error_get_error_domain(error) == nw_error_domain_tls};
    }

    // Copies count bytes of data, starting at offset, to destination. The content Network.framework delivers can be
    // made of several discontiguous regions; they are copied in place, without flattening data first.
    void copyData(dispatch_data_t data, size_t offset, std::byte* destination, size_t count)
    {
        const size_t end = offset + count;
        dispatch_data_apply(data, ^bool(dispatch_data_t, size_t regionOffset, const void* region, size_t regionSize) {
          const size_t regionEnd = regionOffset + regionSize;
          if (regionEnd > offset)
          {
              const size_t from = max(offset, regionOffset);
              const size_t to = min(end, regionEnd);
              memcpy(
                  destination + (from - offset),
                  static_cast<const std::byte*>(region) + (from - regionOffset),
                  to - from);
          }
          return regionEnd < end; // Stop once the last requested byte is copied.
        });
    }
}

NetworkRef<nw_parameters_t>
IceInternal::createTcpParameters(nw_parameters_configure_protocol_block_t configureTLS)
{
    return NetworkRef<nw_parameters_t>::adopt(
        nw_parameters_create_secure_tcp(configureTLS, ^(nw_protocol_options_t tcpOptions) {
          nw_tcp_options_set_no_delay(tcpOptions, true);
          nw_tcp_options_set_enable_keepalive(tcpOptions, true);
        }));
}

IceInternal::NetworkFrameworkTransceiver::AsyncState::AsyncState(NativeInfoPtr info) : nativeInfo(std::move(info)) {}

IceInternal::NetworkFrameworkTransceiver::NetworkFrameworkTransceiver(
    ProtocolInstancePtr instance,
    NetworkRef<nw_connection_t> connection,
    bool secure,
    NetworkProxyPtr proxy,
    const Address& addr)
    : _instance(std::move(instance)),
      _proxy(std::move(proxy)),
      _addr(addr),
      _nativeInfo(make_shared<NativeInfo>(INVALID_SOCKET)),
      _connection(std::move(connection)),
      _dispatchQueue(DispatchRef<dispatch_queue_t>::adopt(
          dispatch_queue_create("com.zeroc.ice.nw-connection", DISPATCH_QUEUE_SERIAL))),
      _async(make_shared<AsyncState>(_nativeInfo)),
      _state(StateNeedsConnect),
      _secure(secure)
{
    assert(_connection);
    // An accepted connection already has its path, hence both addresses, before it is started: this describes it in
    // the traces that precede initialize, such as "trying to accept". initialize describes it again once connected.
    _desc = describe();
}

NativeInfoPtr
IceInternal::NetworkFrameworkTransceiver::getNativeInfo()
{
    return _nativeInfo;
}

SocketOperation
IceInternal::NetworkFrameworkTransceiver::initialize(Buffer& readBuffer, Buffer& writeBuffer)
{
    if (_state == StateNeedsConnect)
    {
        _state = StateConnectPending;

        // The connection reports several state transitions, of which the first terminal one completes the connect
        // operation: ready, or the failure. Later transitions leave the completed operation unchanged, for example
        // a connection that fails or is cancelled once established (the read and write operations report that), or
        // a connection that becomes ready after it reported that it was waiting.
        {
            lock_guard lock(_async->mutex);
            _async->connect.start();
        }
        auto async = _async; // The block captures a copy: it can run after the transceiver is destroyed.
        nw_connection_set_state_changed_handler(_connection.get(), ^(nw_connection_state_t state, nw_error_t error) {
          lock_guard lock(async->mutex);
          switch (state)
          {
              case nw_connection_state_ready:
                  complete(*async, async->connect, SocketOperationConnect, AsyncState::ConnectResult{});
                  break;
              case nw_connection_state_waiting:
                  // Waiting for the network conditions to change: the connect fails instead, Ice has its own retry
                  // logic and does not rely on Network.framework's.
                  [[fallthrough]];
              case nw_connection_state_failed:
                  complete(*async, async->connect, SocketOperationConnect, connectFailure(error));
                  break;
              case nw_connection_state_cancelled:
                  // close() completed the pending operations already; the transition completes nothing then.
                  complete(*async, async->connect, SocketOperationConnect, AsyncState::ConnectResult{ECANCELED, false});
                  break;
              case nw_connection_state_preparing:
              case nw_connection_state_invalid:
                  break;
          }
        });

        nw_connection_set_queue(_connection.get(), _dispatchQueue.get());
        nw_connection_start(_connection.get());
        return SocketOperationConnect;
    }
    else if (_state == StateConnectPending)
    {
        AsyncState::ConnectResult result;
        {
            lock_guard lock(_async->mutex);
            result = _async->connect.consume();
        }

        if (result.error != 0)
        {
            if (_proxyFailure)
            {
                if (exception_ptr failure = _proxyFailure->exception())
                {
                    rethrow_exception(failure);
                }
            }
            if (result.tlsError)
            {
                // The verification of this outgoing connection rejected the server: report why. Otherwise the server
                // rejected this connection, for example its client certificate (ConnectionLost). An incoming
                // connection cannot tell who rejected whom, it reports the handshake failure.
                if (!_peerRejection)
                {
                    throw Ice::SecurityException(
                        __FILE__,
                        __LINE__,
                        "SSL transport: TLS handshake failed with error " + to_string(result.error));
                }
                if (exception_ptr rejection = _peerRejection->exception())
                {
                    rethrow_exception(rejection);
                }
                throw ConnectionLostException(__FILE__, __LINE__);
            }
            // A reset by the peer (for example a server that accepts then closes an over-limit connection)
            // reaches Network.framework as a failed connection rather than a lost one. Classify the error the way the
            // BSD-socket transports do, so that it reports ConnectionLostException or ConnectionRefusedException
            // rather than ConnectFailedException.
            errno = result.error;
            if (connectionRefused())
            {
                throw ConnectionRefusedException(__FILE__, __LINE__);
            }
            else if (connectionLost())
            {
                throw ConnectionLostException(__FILE__, __LINE__, result.error);
            }
            throw ConnectFailedException(__FILE__, __LINE__, result.error);
        }

        _state = (_proxy && !_secure) ? StateProxyWrite : StateConnected;
        _desc = describe();

        if (_secure && _peerVerifier)
        {
            // TLS validated the certificate the peer presented, if any. When the peer presented none (for example a
            // server that does not require client certificates), the engine's trust rules still have to run; they
            // reject the connection by throwing. Secure connections never use the proxy handshake below.
            auto info = dynamic_pointer_cast<Ice::SSL::ConnectionInfo>(getInfo(_incoming, _adapterName, ""));
            assert(info);
            if (!info->peerCertificate)
            {
                _peerVerifier(info);
            }
        }
    }

    //
    // Proxy handshake, driven by the connection's read and write buffers like StreamSocket::connect: the connection
    // request is written, the response read (finishWrite/finishRead advance the state), and the proxy finally
    // consumes any extra data before Ice starts using the connection.
    //
    if (_state == StateProxyWrite)
    {
        _proxy->beginWrite(_addr, writeBuffer);
        return SocketOperationWrite;
    }
    else if (_state == StateProxyRead)
    {
        _proxy->beginRead(readBuffer);
        return SocketOperationRead;
    }
    else if (_state == StateProxyConnected)
    {
        _proxy->finish(readBuffer, writeBuffer);

        readBuffer.b.clear();
        readBuffer.i = readBuffer.b.end();

        writeBuffer.b.clear();
        writeBuffer.i = writeBuffer.b.end();

        _state = StateConnected;
    }

    assert(_state == StateConnected);
    return SocketOperationNone;
}

SocketOperation
IceInternal::NetworkFrameworkTransceiver::closing(bool initiator, exception_ptr)
{
    if (initiator)
    {
        // When the initiator sends a close-connection message, it waits for the peer to close the TCP
        // connection. Return SocketOperationRead so the connection engine starts a read to wait for the
        // peer's close. If the peer doesn't close within the close timeout, the connection engine will
        // call close() which cancels the NF connection and forces the pending receive to complete.
        return SocketOperationRead;
    }
    return SocketOperationNone;
}

void
IceInternal::NetworkFrameworkTransceiver::close()
{
    _closed = true;

    // The connection reads nothing more. The read readiness is left as is: the thread pool does not read a closed
    // connection, and a transceiver closed before it got a connection is not registered with a thread pool.
    _readAhead.reset();
    _readAheadOffset = 0;
    _readAheadSize = 0;

    // nw_connection_cancel drops the data of the sends whose completion has not run yet: write() reported that data
    // as written, and the BSD transports deliver what they wrote before closing their socket. The cancel is deferred
    // until these sends complete, bounded by sendDrainTimeoutSeconds for a peer that stops reading. The pending
    // operations are completed now regardless: the thread pool waits for them to finish the connection. Cancelling
    // is distinct from releasing the connection, which the transceiver does when it is destroyed; the state keeps its
    // own reference until the deferred cancel.
    {
        lock_guard lock(_async->mutex);
        cancel(*_async);
        if (_async->cancelAfterSends)
        {
            return; // Already closed, the deferred cancel is pending.
        }
        if (_async->unsent > 0 && _async->sendError == 0)
        {
            _async->cancelAfterSends = NetworkRef<nw_connection_t>::retain(_connection.get());
            auto async = _async; // See initialize.
            dispatch_after(
                dispatch_time(DISPATCH_TIME_NOW, sendDrainTimeoutSeconds * static_cast<int64_t>(NSEC_PER_SEC)),
                _dispatchQueue.get(),
                ^{
                  NetworkRef<nw_connection_t> connection;
                  {
                      lock_guard drainLock(async->mutex);
                      connection = std::move(async->cancelAfterSends);
                  }
                  if (connection)
                  {
                      nw_connection_cancel(connection.get());
                  }
                });
            return;
        }
    }
    nw_connection_cancel(_connection.get());
}

SocketOperation
IceInternal::NetworkFrameworkTransceiver::write(Buffer& buf)
{
    if (buf.i == buf.b.end())
    {
        return SocketOperationNone;
    }

    // The proxy handshake keeps to the asynchronous path (startWrite/finishWrite), which advances its state.
    if (_state != StateConnected)
    {
        return SocketOperationWrite;
    }

    sendAvailable(buf);
    return buf.i == buf.b.end() ? SocketOperationNone : SocketOperationWrite;
}

SocketOperation
IceInternal::NetworkFrameworkTransceiver::read(Buffer& buf)
{
    // Network.framework has no synchronous receive: read() only serves the data a previous receive read ahead, and
    // returns SocketOperationRead to start a receive (startRead/finishRead) when the buffer needs more.
    if (_readAhead && buf.i != buf.b.end())
    {
        consumeReadAhead(buf);
        updateReadReady();
    }
    return buf.i == buf.b.end() ? SocketOperationNone : SocketOperationRead;
}

bool
IceInternal::NetworkFrameworkTransceiver::startWrite(Buffer& buf)
{
    assert(_state == StateProxyWrite || _state == StateConnected);
    assert(buf.b.end() - buf.i > 0);

    if (_state == StateConnected)
    {
        // write() handed as much as there was room for: the operation completes once there is room again, and
        // finishWrite hands the next chunk. Nothing is handed here, so the message is not known to be sent.
        lock_guard lock(_async->mutex);
        _async->write.start();
        completeWriteIfRoom(*_async);
        return false;
    }

    size_t length = static_cast<size_t>(buf.b.end() - buf.i);

    //
    // Create dispatch_data_t from the buffer. dispatch_data_create with
    // DISPATCH_DATA_DESTRUCTOR_DEFAULT copies the data.
    //
    DispatchRef<dispatch_data_t> data = DispatchRef<dispatch_data_t>::adopt(
        dispatch_data_create(&*buf.i, length, _dispatchQueue.get(), DISPATCH_DATA_DESTRUCTOR_DEFAULT));

    {
        lock_guard lock(_async->mutex);
        _async->write.start();
    }
    auto async = _async; // See initialize.
    nw_connection_send(
        _connection.get(),
        data.get(),
        NW_CONNECTION_DEFAULT_MESSAGE_CONTEXT,
        true, // The message is complete: all the data is sent.
        ^(nw_error_t error) {
          lock_guard lock(async->mutex);
          complete(
              *async,
              async->write,
              SocketOperationWrite,
              error ? AsyncState::WriteResult{0, nw_error_get_error_code(error)} : AsyncState::WriteResult{length, 0});
        });

    return true;
}

void
IceInternal::NetworkFrameworkTransceiver::finishWrite(Buffer& buf)
{
    assert(_state == StateProxyWrite || _state == StateConnected);

    AsyncState::WriteResult result;
    {
        lock_guard lock(_async->mutex);
        result = _async->write.consume();
    }

    if (result.error != 0)
    {
        throw ConnectionLostException(__FILE__, __LINE__, result.error);
    }

    if (_state == StateConnected)
    {
        // The operation completed because there is room: hand the next chunk, so that the asynchronous write makes
        // progress like a completed socket send does. Not once closed: the operation can complete just before
        // close(), and the connection finishes it afterwards. The rest of a message handed then could still be
        // delivered by the deferred cancel, although the connection reports the message as not sent and the
        // invocation can be retried.
        if (!_closed)
        {
            sendAvailable(buf);
        }
        return;
    }

    buf.i += result.count;
    _state = toState(_proxy->endWrite(buf));
}

void
IceInternal::NetworkFrameworkTransceiver::startRead(Buffer& buf)
{
    assert(_state == StateProxyRead || _state == StateConnected);
    assert(buf.b.end() - buf.i > 0);
    // The thread pool reads instead of starting a receive while read-ahead data is available, see updateReadReady.
    assert(!_readAhead);
    size_t length = static_cast<size_t>(buf.b.end() - buf.i);
    _readLength = length;

    // The proxy handshake receives exactly what it asks for: it only advances in finishRead, where endRead sizes the
    // buffer for the next step, so nothing that follows the proxy response is received before the connection reads
    // it as its own data.
    size_t maximum = _state == StateConnected ? max(length, readAheadSize) : length;

    {
        lock_guard lock(_async->mutex);
        _async->read.start();
    }
    auto async = _async; // See initialize.
    nw_connection_receive(
        _connection.get(),
        1,                              // minimum bytes
        static_cast<uint32_t>(maximum), // maximum bytes
        ^(dispatch_data_t content, nw_content_context_t, bool, nw_error_t error) {
          // The result is built before the state is locked.
          AsyncState::ReadResult result;
          if (error)
          {
              result.error = nw_error_get_error_code(error);
          }
          else if (content && dispatch_data_get_size(content) > 0)
          {
              // The block only borrows content: the result keeps its own reference until finishRead copies it.
              result.size = dispatch_data_get_size(content);
              result.data = DispatchRef<dispatch_data_t>::retain(content);
          }
          // Otherwise the peer closed the connection gracefully: finishRead reports the empty result as a
          // connection loss without an error code, like the BSD transports do for recv returning 0.

          lock_guard lock(async->mutex);
          complete(*async, async->read, SocketOperationRead, std::move(result));
        });
}

void
IceInternal::NetworkFrameworkTransceiver::finishRead(Buffer& buf)
{
    assert(_state == StateProxyRead || _state == StateConnected);

    AsyncState::ReadResult result;
    {
        lock_guard lock(_async->mutex);
        result = _async->read.consume();
    }

    if (result.error != 0)
    {
        throw ConnectionLostException(__FILE__, __LINE__, result.error);
    }

    if (!result.data)
    {
        throw ConnectionLostException(__FILE__, __LINE__);
    }

    // No more than startRead was asked for, even when the buffer has more room now: a WSTransceiver shrinks the buffer
    // to the end of the current frame for startRead only, and the bytes of the next frame must stay in the read-ahead
    // data for it to parse.
    size_t remaining = static_cast<size_t>(buf.b.end() - buf.i);
    size_t count = min(result.size, min(remaining, _readLength));

    copyData(result.data.get(), 0, &*buf.i, count);
    buf.i += count;

    if (count < result.size)
    {
        assert(_state == StateConnected);
        _readAhead = std::move(result.data);
        _readAheadOffset = count;
        _readAheadSize = result.size;
        updateReadReady();
    }

    if (_state == StateProxyRead)
    {
        _state = toState(_proxy->endRead(buf));
    }
}

string
IceInternal::NetworkFrameworkTransceiver::protocol() const
{
    return _instance->protocol();
}

string
IceInternal::NetworkFrameworkTransceiver::toString() const
{
    return _desc;
}

string
IceInternal::NetworkFrameworkTransceiver::toDetailedString() const
{
    return toString();
}

ConnectionInfoPtr
IceInternal::NetworkFrameworkTransceiver::getInfo(bool incoming, string adapterName, string connectionId) const
{
    // For Network.framework, we don't have a socket FD to query. Build connection info from
    // the nw_connection endpoint.
    string localAddress;
    int localPort = -1;
    string remoteAddress;
    int remotePort = -1;

    auto path = NetworkRef<nw_path_t>::adopt(nw_connection_copy_current_path(_connection.get()));
    if (path)
    {
        auto localEndpoint = NetworkRef<nw_endpoint_t>::adopt(nw_path_copy_effective_local_endpoint(path.get()));
        if (localEndpoint)
        {
            localAddress = nw_endpoint_get_hostname(localEndpoint.get());
            localPort = nw_endpoint_get_port(localEndpoint.get());
        }
        auto remoteEndpoint = NetworkRef<nw_endpoint_t>::adopt(nw_path_copy_effective_remote_endpoint(path.get()));
        if (remoteEndpoint)
        {
            remoteAddress = nw_endpoint_get_hostname(remoteEndpoint.get());
            remotePort = nw_endpoint_get_port(remoteEndpoint.get());
        }
    }

    if (_proxy)
    {
        // Like the socket transports, report the proxy as the remote peer: it is the peer of the transport
        // connection. For secure connections Network.framework reports the destination as the effective remote
        // endpoint even though the connection goes through the proxy.
        addrToAddressAndPort(_proxy->getAddress(), remoteAddress, remotePort);
    }

    auto tcpInfo = make_shared<TCPConnectionInfo>(
        incoming,
        std::move(adapterName),
        std::move(connectionId),
        std::move(localAddress),
        localPort,
        std::move(remoteAddress),
        remotePort,
        _rcvSize,
        _sndSize);

    if (_secure)
    {
        // Extract the peer certificate from the TLS protocol metadata.
        __block SecCertificateRef peerCertificate = nullptr;

        auto tlsDefinition = NetworkRef<nw_protocol_definition_t>::adopt(nw_protocol_copy_tls_definition());
        auto tlsMetadata = NetworkRef<nw_protocol_metadata_t>::adopt(
            nw_connection_copy_protocol_metadata(_connection.get(), tlsDefinition.get()));
        if (tlsMetadata)
        {
            auto secMetadata =
                SecRef<sec_protocol_metadata_t>::adopt(nw_tls_copy_sec_protocol_metadata(tlsMetadata.get()));
            if (secMetadata)
            {
                sec_protocol_metadata_access_peer_certificate_chain(secMetadata.get(), ^(sec_certificate_t cert) {
                  if (!peerCertificate)
                  {
                      peerCertificate = sec_certificate_copy_ref(cert); // Owned by the connection info.
                  }
                });
            }
        }

        return make_shared<Ice::SSL::ConnectionInfo>(tcpInfo, peerCertificate);
    }

    return tcpInfo;
}

void
IceInternal::NetworkFrameworkTransceiver::checkSendSize(const Buffer&)
{
}

string
IceInternal::NetworkFrameworkTransceiver::describe() const
{
    // The format of fdToString(fd, proxy, target) for the BSD socket transports. With a proxy, the transport peer is
    // the proxy and the destination address follows. Without a path, which an outgoing connection only gets once it
    // is started, the local address is not available and the remote address is the endpoint the connection was
    // created for, like fdToString reports the target of a socket that is not connected yet.
    string localAddress = "<not available>";
    string remoteAddress;
    auto path = NetworkRef<nw_path_t>::adopt(nw_connection_copy_current_path(_connection.get()));
    if (path)
    {
        auto localEndpoint = NetworkRef<nw_endpoint_t>::adopt(nw_path_copy_effective_local_endpoint(path.get()));
        if (localEndpoint)
        {
            localAddress = nwEndpointToString(localEndpoint.get());
        }
        auto remoteEndpoint = NetworkRef<nw_endpoint_t>::adopt(nw_path_copy_effective_remote_endpoint(path.get()));
        if (remoteEndpoint)
        {
            remoteAddress = nwEndpointToString(remoteEndpoint.get());
        }
    }
    if (remoteAddress.empty())
    {
        auto endpoint = NetworkRef<nw_endpoint_t>::adopt(nw_connection_copy_endpoint(_connection.get()));
        remoteAddress = endpoint ? nwEndpointToString(endpoint.get()) : "<not connected>";
    }

    ostringstream os;
    os << "local address = " << localAddress;
    if (_proxy)
    {
        os << "\n" << _proxy->getName() << " proxy address = " << addrToString(_proxy->getAddress());
        os << "\nremote address = " << addrToString(_addr);
    }
    else
    {
        os << "\nremote address = " << remoteAddress;
    }
    return os.str();
}

void
IceInternal::NetworkFrameworkTransceiver::sendAvailable(Buffer& buf)
{
    assert(_state == StateConnected);
    size_t length;
    {
        lock_guard lock(_async->mutex);
        assert(!_async->write.pending());
        if (_async->sendError != 0)
        {
            // A send that write() or finishWrite reported as written failed since.
            throw ConnectionLostException(__FILE__, __LINE__, _async->sendError);
        }
        if (_async->unsent >= sendCapacity)
        {
            return;
        }
        length = min(static_cast<size_t>(buf.b.end() - buf.i), sendCapacity - _async->unsent);
        _async->unsent += length;
    }

    // DISPATCH_DATA_DESTRUCTOR_DEFAULT copies the data, outside the state mutex: the buffer can be reused once this
    // returns.
    DispatchRef<dispatch_data_t> data = DispatchRef<dispatch_data_t>::adopt(
        dispatch_data_create(&*buf.i, length, _dispatchQueue.get(), DISPATCH_DATA_DESTRUCTOR_DEFAULT));
    buf.i += length;

    DispatchRef<dispatch_data_t> chunk;
    {
        lock_guard lock(_async->mutex);
        if (_async->sendError != 0)
        {
            // A send failed in the meantime: the data is dropped like the queued data, the next write reports it.
            _async->unsent -= length;
            return;
        }
        _async->queuedSend =
            _async->queuedSend
                ? DispatchRef<dispatch_data_t>::adopt(dispatch_data_create_concat(_async->queuedSend.get(), data.get()))
                : std::move(data);
        if (!_async->sendConnection)
        {
            // No send is outstanding: this one sends the data, otherwise the completion of the outstanding one does.
            _async->sendConnection = NetworkRef<nw_connection_t>::retain(_connection.get());
            chunk = takeQueuedSend(*_async);
        }
    }
    if (chunk)
    {
        startSend(_async, std::move(chunk));
    }
}

IceInternal::NetworkFrameworkTransceiver::State
IceInternal::NetworkFrameworkTransceiver::toState(SocketOperation operation)
{
    switch (operation)
    {
        case SocketOperationRead:
            return StateProxyRead;
        case SocketOperationWrite:
            return StateProxyWrite;
        default:
            return StateProxyConnected;
    }
}

void
IceInternal::NetworkFrameworkTransceiver::consumeReadAhead(Buffer& buf)
{
    assert(_readAhead);
    size_t count = min(_readAheadSize - _readAheadOffset, static_cast<size_t>(buf.b.end() - buf.i));
    copyData(_readAhead.get(), _readAheadOffset, &*buf.i, count);
    buf.i += count;
    _readAheadOffset += count;
    if (_readAheadOffset == _readAheadSize)
    {
        _readAhead.reset();
        _readAheadOffset = 0;
        _readAheadSize = 0;
    }
}

void
IceInternal::NetworkFrameworkTransceiver::updateReadReady()
{
    // While the read readiness is set, the thread pool calls message() to read the connection instead of starting
    // a receive (ThreadPool::startMessage and finishMessage), and it does so only while the connection registers
    // reads: a connection that is held, or that reached its maximum number of dispatches, leaves the data buffered.
    // The readiness must be clear whenever read() needs a receive, otherwise the thread pool would keep calling
    // message() without ever starting one. Only the transitions are reported, as reporting locks the thread pool.
    // A WSTransceiver layered on this transceiver also sets the readiness for the frames it buffers; it clears it
    // itself when it needs more data, which it only does once this transceiver's read() needs a receive.
    bool ready = static_cast<bool>(_readAhead);
    if (ready != _readReady)
    {
        _readReady = ready;
        _nativeInfo->ready(SocketOperationRead, ready);
    }
}

void
IceInternal::NetworkFrameworkTransceiver::setBufferSize(int rcvSize, int sndSize)
{
    _rcvSize = rcvSize;
    _sndSize = sndSize;
}

#endif
