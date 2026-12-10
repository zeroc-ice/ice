// Copyright (c) ZeroC, Inc.

#include "../Network.h"

#if defined(ICE_USE_NETWORK_FRAMEWORK)

#    include "../NetworkProxy.h"
#    include "Ice/Buffer.h"
#    include "NetworkFrameworkProxy.h"
#    include "ObjectRef.h"

#    include <algorithm>
#    include <cerrno>
#    include <cstring>
#    include <utility>
#    include <vector>

using namespace std;
using namespace IceInternal;

namespace
{
    // The state of the handshake of one connection, only accessed by the blocks of its framer, which
    // Network.framework serializes.
    struct Handshake
    {
        NetworkProxyPtr proxy;
        Address destination;
        shared_ptr<NetworkFrameworkProxy::HandshakeFailure> failure;
        Buffer readBuffer;
        Buffer writeBuffer;
        bool done{false}; // The proxy accepted or refused the request.
    };

    // Reads the response of the proxy, which NetworkProxy sizes step by step: the framer consumes exactly the
    // response, and what follows it is left for TLS.
    void readResponse(nw_framer_t framer, Handshake& handshake)
    {
        Buffer& readBuffer = handshake.readBuffer;
        while (!handshake.done)
        {
            const auto remaining = static_cast<size_t>(readBuffer.b.end() - readBuffer.i);
            byte* const destination = &*readBuffer.i;
            __block size_t copied = 0;
            nw_framer_parse_input(framer, 1, remaining, nullptr, ^size_t(uint8_t* buffer, size_t length, bool) {
              if (buffer)
              {
                  copied = min(length, remaining);
                  memcpy(destination, buffer, copied);
              }
              return copied;
            });
            if (copied == 0)
            {
                break; // Wait for more input.
            }
            readBuffer.i += static_cast<ptrdiff_t>(copied);

            if (readBuffer.i == readBuffer.b.end() && handshake.proxy->endRead(readBuffer) == SocketOperationNone)
            {
                handshake.done = true;
                handshake.proxy->finish(readBuffer, handshake.writeBuffer); // Throws when the proxy refused.
                nw_framer_pass_through_input(framer);
                nw_framer_pass_through_output(framer);
                nw_framer_mark_ready(framer);
            }
        }
    }
}

void
IceInternal::NetworkFrameworkProxy::insertHandshake(
    nw_parameters_t parameters,
    NetworkProxyPtr proxy,
    const Address& destination,
    shared_ptr<HandshakeFailure> failure)
{
    auto handshake = make_shared<Handshake>();
    handshake->proxy = std::move(proxy);
    handshake->destination = destination;
    handshake->failure = std::move(failure);

    auto definition = NetworkRef<nw_protocol_definition_t>::adopt(
        nw_framer_create_definition("com.zeroc.ice.proxy", NW_FRAMER_CREATE_FLAGS_DEFAULT, ^(nw_framer_t framer) {
          // Runs when the connection with the proxy is established: sends the request, then reads the response.
          handshake->proxy->beginWrite(handshake->destination, handshake->writeBuffer);
          nw_framer_write_output(
              framer,
              reinterpret_cast<const uint8_t*>(&*handshake->writeBuffer.b.begin()),
              handshake->writeBuffer.b.size());
          handshake->proxy->beginRead(handshake->readBuffer);

          nw_framer_set_input_handler(framer, ^size_t(nw_framer_t inputFramer) {
            try
            {
                readResponse(inputFramer, *handshake);
            }
            catch (...)
            {
                handshake->failure->record(current_exception());
                nw_framer_mark_failed_with_error(inputFramer, ECONNABORTED);
            }
            return 0;
          });

          // TLS sends nothing before the framer is ready, and the output is passed through afterwards.
          nw_framer_set_output_handler(
              framer,
              ^(nw_framer_t, nw_framer_message_t, size_t, bool){
              });
          return nw_framer_start_result_will_mark_ready;
        }));
    auto framerOptions = NetworkRef<nw_protocol_options_t>::adopt(nw_framer_create_options(definition.get()));

    // A protocol can only be added above the application protocols already in the stack: remove them, add the
    // framer, and add them back above it.
    auto stack = NetworkRef<nw_protocol_stack_t>::adopt(nw_parameters_copy_default_protocol_stack(parameters));
    __block vector<NetworkRef<nw_protocol_options_t>> applicationProtocols;
    nw_protocol_stack_iterate_application_protocols(stack.get(), ^(nw_protocol_options_t options) {
      applicationProtocols.push_back(NetworkRef<nw_protocol_options_t>::retain(options));
    });
    nw_protocol_stack_clear_application_protocols(stack.get());
    nw_protocol_stack_prepend_application_protocol(stack.get(), framerOptions.get());
    for (auto p = applicationProtocols.rbegin(); p != applicationProtocols.rend(); ++p)
    {
        nw_protocol_stack_prepend_application_protocol(stack.get(), p->get());
    }
}

#endif
