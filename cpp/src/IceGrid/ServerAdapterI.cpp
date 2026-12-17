// Copyright (c) ZeroC, Inc.

#include "ServerAdapterI.h"
#include "Ice/Ice.h"
#include "NodeI.h"
#include "ServerI.h"
#include "TraceLevels.h"

using namespace std;
using namespace IceGrid;

ServerAdapterI::ServerAdapterI(
    const shared_ptr<NodeI>& node,
    const shared_ptr<ServerI>& server,
    string serverName,
    AdapterPrx proxy,
    string id,
    bool enabled)
    : _node(node),
      _this(std::move(proxy)),
      _serverId(std::move(serverName)),
      _id(std::move(id)),
      _server(server),
      _enabled(enabled)
{
}

ServerAdapterI::~ServerAdapterI() { assert(_activateCB.empty()); }

void
ServerAdapterI::activateAsync(
    function<void(const optional<Ice::ObjectPrx>&)> response,
    function<void(exception_ptr)>,
    const Ice::Current&)
{
    // Call the server before acquiring the lock to preserve the lock order (see comment on _mutex).
    auto server = getServer();
    ServerState serverState = server->getState();
    bool activatable = server->isAdapterActivatable(_id);

    {
        lock_guard lock(_mutex);
        if (_enabled && _proxy)
        {
            //
            // Return the adapter direct proxy.
            //
            response(_proxy);
            return;
        }
        else if (_activateCB.empty())
        {
            // Nothing else waits for this adapter so we must make sure that this adapter is still activatable.
            if (!_enabled || !activatable)
            {
                response(nullopt);
                return;
            }
        }

        if (_node->getTraceLevels()->adapter > 2)
        {
            Ice::Trace out(_node->getTraceLevels()->logger, _node->getTraceLevels()->adapterCat);
            out << "waiting for activation of server '" + _serverId + "' adapter '" << _id << "'";
        }

        _activateCB.push_back(response);
        if (_activateCB.size() > 1)
        {
            return;
        }
        _activateAfterDeactivating = serverState >= ServerState::Deactivating && serverState < ServerState::Destroying;
    }

    //
    // Try to start the server. Note that we start the server outside
    // the synchronization block since start() can block and callback
    // on this adapter (when the server is deactivating for example).
    //
    try
    {
        server->start(ServerI::ServerActivation::OnDemand);
        return;
    }
    catch (const ServerStartException& ex)
    {
        activationFailed(ex.reason);
    }
    catch (const Ice::ObjectNotExistException&)
    {
        activationFailed("server destroyed");
    }
    catch (const Ice::Exception& ex)
    {
        ostringstream os;
        os << "unexpected exception: " << ex;
        activationFailed(os.str());
    }
}

optional<Ice::ObjectPrx>
ServerAdapterI::getDirectProxy(const Ice::Current&) const
{
    // Call the server before acquiring the lock to preserve the lock order (see comment on _mutex).
    bool activatable = getServer()->isAdapterActivatable(_id);

    lock_guard lock(_mutex);

    //
    // Return the adapter direct proxy if it's set. Otherwise, throw. The caller can eventually
    // activate the adapter if it's activatable.
    //
    if (_proxy && _enabled)
    {
        return _proxy;
    }
    else
    {
        throw AdapterNotActiveException(_enabled && activatable);
    }
}

void
ServerAdapterI::setDirectProxy(optional<Ice::ObjectPrx> proxy)
{
    // Call the server before acquiring the lock to preserve the lock order (see comment on _mutex).
    auto server = getServer();
    ServerState serverState = server->getState();

    // The proxy is not null when the object adapter is activated; it's null when it's deactivated.
    bool activated = (proxy != nullopt);

    {
        lock_guard lock(_mutex);

        //
        // We don't allow to override an existing non-null proxy by another non-null proxy if the server is active.
        //
        if (!_node->allowEndpointsOverride() && activated && _proxy && serverState == ServerState::Active)
        {
            throw AdapterActiveException();
        }

        bool updated = _proxy != proxy;
        _proxy = std::move(proxy);

        //
        // If the server is being deactivated and the activation callback
        // was added during the deactivation, we don't send the response
        // now. The server is going to be activated again and the adapter
        // activated.
        //
        if (serverState < ServerState::Deactivating || serverState >= ServerState::Destroying ||
            !_activateAfterDeactivating)
        {
            for (const auto& response : _activateCB)
            {
                response(_proxy);
            }
            _activateCB.clear();
        }

        if (updated)
        {
            _node->observerUpdateAdapter({_id, _proxy});
        }

        if (_node->getTraceLevels()->adapter > 1)
        {
            Ice::Trace out(_node->getTraceLevels()->logger, _node->getTraceLevels()->adapterCat);
            out << "server '" + _serverId + "' adapter '" << _id << "' ";
            if (activated)
            {
                out << "activated: " << _proxy;
            }
            else
            {
                out << "deactivated";
            }
        }
    }

    if (activated)
    {
        server->adapterActivated(_id);
    }
    else
    {
        server->adapterDeactivated(_id);
    }
}

void
ServerAdapterI::setDirectProxy(optional<Ice::ObjectPrx> proxy, const Ice::Current&)
{
    setDirectProxy(std::move(proxy));
}

void
ServerAdapterI::destroy()
{
    activationFailed("adapter destroyed");
    try
    {
        _node->getAdapter()->remove(_this->ice_getIdentity());
    }
    catch (const Ice::LocalException&)
    {
        // Ignore.
    }
}

void
ServerAdapterI::updateEnabled()
{
    // Query the server outside _mutex to preserve the lock order (see _mutex in the header).
    bool enabled = getServer()->isEnabled();
    lock_guard lock(_mutex);
    _enabled = enabled;
}

void
ServerAdapterI::clear()
{
    lock_guard lock(_mutex);
    _proxy = nullopt;
    _activateAfterDeactivating = false;
}

void
ServerAdapterI::activationFailed(const std::string& reason)
{
    //
    // The server couldn't be activated, trace and return the current adapter proxy.
    //
    if (_node->getTraceLevels()->adapter > 1)
    {
        Ice::Trace out(_node->getTraceLevels()->logger, _node->getTraceLevels()->adapterCat);
        out << "server '" + _serverId + "' adapter '" << _id << "' activation failed: " << reason;
    }

    lock_guard lock(_mutex);
    for (const auto& response : _activateCB)
    {
        response(nullopt);
    }
    _activateCB.clear();
}

void
ServerAdapterI::activationCompleted()
{
    lock_guard lock(_mutex);
    if (!_proxy)
    {
        //
        // The server activation completed, but the adapter hasn't been activated.
        //
        if (_node->getTraceLevels()->adapter > 1)
        {
            Ice::Trace out(_node->getTraceLevels()->logger, _node->getTraceLevels()->adapterCat);
            out << "server '" + _serverId + "' adapter '" << _id << "' activation failed: server activation completed";
        }
    }

    for (const auto& response : _activateCB)
    {
        response(_proxy);
    }
    _activateCB.clear();
}

AdapterPrx
ServerAdapterI::getProxy() const
{
    return _this;
}

shared_ptr<ServerI>
ServerAdapterI::getServer() const
{
    // The server removes this servant from the object adapter when it's destroyed, but a request dispatched just
    // before this removal can still reach this servant after the server is gone.
    auto server = _server.lock();
    if (!server)
    {
        throw Ice::ObjectNotExistException{__FILE__, __LINE__};
    }
    return server;
}
