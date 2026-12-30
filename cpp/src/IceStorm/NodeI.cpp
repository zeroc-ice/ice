// Copyright (c) ZeroC, Inc.

#include "NodeI.h"
#include "Ice/Ice.h"
#include "Observers.h"
#include "TraceLevels.h"

using namespace IceStorm;
using namespace IceStormElection;
using namespace std;

namespace
{
    class CheckTask : public IceInternal::TimerTask
    {
        const shared_ptr<NodeI> _node;

    public:
        CheckTask(shared_ptr<NodeI> node) : _node(std::move(node)) {}
        void runTimerTask() override { _node->check(); }
    };

    class MergeTask : public IceInternal::TimerTask
    {
        const shared_ptr<NodeI> _node;
        const set<int> _s;

    public:
        MergeTask(shared_ptr<NodeI> node, const set<int>& s) : _node(std::move(node)), _s(s) {}
        void runTimerTask() override { _node->merge(_s); }
    };

    class MergeContinueTask : public IceInternal::TimerTask
    {
        const shared_ptr<NodeI> _node;

    public:
        MergeContinueTask(shared_ptr<NodeI> node) : _node(std::move(node)) {}
        void runTimerTask() override { _node->mergeContinue(); }
    };

    class TimeoutTask : public IceInternal::TimerTask
    {
        const shared_ptr<NodeI> _node;

    public:
        TimeoutTask(shared_ptr<NodeI> node) : _node(std::move(node)) {}
        void runTimerTask() override { _node->timeout(); }
    };
}

namespace
{
    LogUpdate emptyLU = {0, 0};

    // The request context entry carried by the updates a replica forwards to its coordinator.
    const char* const forwardedContextKey = "_IceStorm.Forwarded";

    const char* const forwardedUpdateRefusal =
        "forwarded update refused: this replica is not the master; if this error persists, check that the published "
        "endpoints of the IceStorm.TopicManager adapter are different on each replica";
}

GroupNodeInfo::GroupNodeInfo(int i) : id(i), llu(emptyLU) {}

GroupNodeInfo::GroupNodeInfo(int i, LogUpdate l, optional<Ice::ObjectPrx> o) : id(i), llu(l), observer(std::move(o)) {}

bool
GroupNodeInfo::operator<(const GroupNodeInfo& rhs) const
{
    return id < rhs.id;
}

bool
GroupNodeInfo::operator==(const GroupNodeInfo& rhs) const
{
    return id == rhs.id;
}

namespace
{
    static chrono::seconds getTimeout(const shared_ptr<Instance>& instance, const string& key)
    {
        auto properties = instance->communicator()->getProperties();
        auto traceLevels = instance->traceLevels();

        auto t = chrono::seconds{properties->getIcePropertyAsInt(key)};
        if (t < 0s)
        {
            // TODO: Maybe we should just throw an exception here
            Ice::Warning out(traceLevels->logger);
            out << traceLevels->electionCat << ": " << key << " < 0; Adjusted to 1";
            t = 1s;
        }
        return t;
    }

    static string toString(const set<int>& s)
    {
        ostringstream os;
        os << "(";
        for (auto p = s.begin(); p != s.end(); ++p)
        {
            if (p != s.begin())
            {
                os << ",";
            }
            os << *p;
        }
        os << ")";
        return os.str();
    }
}

NodeI::NodeI(
    const shared_ptr<Instance>& instance,
    shared_ptr<Replica> replica,
    Ice::ObjectPrx replicaProxy,
    int id,
    const map<int, NodePrx>& nodes)
    : _timer(instance->timer()),
      _traceLevels(instance->traceLevels()),
      _observers(instance->observers()),
      _replica(std::move(replica)),
      _replicaProxy(std::move(replicaProxy)),
      _id(id),
      _nodes(nodes),
      _masterTimeout(getTimeout(instance, "IceStorm.Election.MasterTimeout")),
      _electionTimeout(getTimeout(instance, "IceStorm.Election.ElectionTimeout")),
      _mergeTimeout(getTimeout(instance, "IceStorm.Election.ResponseTimeout"))
{
    for (const auto& node : _nodes)
    {
        const_cast<map<int, NodePrx>&>(_nodesOneway).insert({node.first, node.second->ice_oneway()});
    }
}

void
NodeI::start()
{
    // As an optimization we want the initial election to occur as
    // soon as possible.
    //
    // However, if we have the node trigger the election immediately
    // upon startup then we'll have a clash with lower priority nodes
    // starting an election denying a higher priority node the
    // opportunity to start the election that results in it becoming
    // the leader. Of course, things will eventually reach a stable
    // state but it will take longer.
    //
    // As such as we schedule the initial election check inversely
    // proportional to our priority.
    //
    // By setting _checkTask first we stop recovery() from setting it
    // to the regular election interval.
    //

    //
    // We use this lock to ensure that recovery is called before CheckTask
    // is scheduled, even if timeout is 0
    //
    unique_lock<mutex> lock(_mutex);

    _checkTask = make_shared<CheckTask>(shared_from_this());
    // Stagger the initial check by node id. Node ids need not be contiguous, so clamp at zero to avoid an
    // out-of-range (negative) delay when the id is larger than the node count.
    _timer->schedule(_checkTask, chrono::seconds(std::max<int64_t>(0, static_cast<int64_t>(_nodes.size()) - _id) * 2));
    recovery(lock);
}

void
NodeI::check()
{
    {
        unique_lock<mutex> lock(_mutex);
        if (_destroy)
        {
            return;
        }
        assert(!_mergeTask);

        if (_state == NodeState::NodeStateElection || _state == NodeState::NodeStateReorganization || _coord != _id)
        {
            assert(_checkTask);
            _timer->schedule(_checkTask, chrono::seconds(_electionTimeout.count()));
            return;
        }

        // Next get the set of nodes that were detected as unreachable
        // from the replica and remove them from our slave list.
        vector<int> dead;
        _observers->getReapedSlaves(dead);
        if (!dead.empty())
        {
            for (const auto& node : dead)
            {
                auto q = _up.find(GroupNodeInfo(node));
                if (q != _up.end())
                {
                    if (_traceLevels->election > 0)
                    {
                        Ice::Trace out(_traceLevels->logger, _traceLevels->electionCat);
                        out << "node " << _id << ": reaping slave " << node;
                    }
                    _up.erase(q);
                }
            }

            // If we no longer have the majority of the nodes under our
            // care then we need to stop our replica.
            if (_up.size() < _nodes.size() / 2)
            {
                if (_traceLevels->election > 0)
                {
                    Ice::Trace out(_traceLevels->logger, _traceLevels->electionCat);
                    out << "node " << _id << ": stopping replica";
                }
                // Clear _checkTask -- recovery(), or the election that
                // replaces it, will reset the timer.
                assert(_checkTask);
                _checkTask = nullptr;
                recovery(lock);
                return;
            }
        }
    }

    // See if other groups exist for possible merge.
    set<int> tmpset;
    int max = -1;
    for (const auto& node : _nodes)
    {
        if (node.first == _id)
        {
            continue;
        }
        try
        {
            if (node.second->areYouCoordinator())
            {
                if (node.first > max)
                {
                    max = node.first;
                }
                tmpset.insert(node.first);
            }
        }
        catch (const Ice::Exception& ex)
        {
            if (_traceLevels->election > 0)
            {
                Ice::Trace out(_traceLevels->logger, _traceLevels->electionCat);
                out << "node " << _id << ": call on node " << node.first << " failed: " << ex;
            }
        }
    }

    lock_guard lock(_mutex);

    // If the node state has changed while the mutex has been released
    // then bail. We don't schedule a re-check since we're either
    // destroyed in which case we're going to terminate or the end of
    // the election/reorg will re-schedule the check.
    if (_destroy || _state == NodeState::NodeStateElection || _state == NodeState::NodeStateReorganization ||
        _coord != _id)
    {
        _checkTask = nullptr;
        return;
    }

    // If we didn't find any coordinators then we're done. Reschedule
    // the next check and terminate.
    if (tmpset.empty())
    {
        assert(_checkTask);
        _timer->schedule(_checkTask, _electionTimeout);
        return;
    }

    // _checkTask == 0 means that the check isn't scheduled.
    _checkTask = nullptr;

    if (_traceLevels->election > 0)
    {
        Ice::Trace out(_traceLevels->logger, _traceLevels->electionCat);
        out << "node " << _id << ": highest priority node count: " << max;
    }

    chrono::seconds delay = 0s;
    if (_id < max)
    {
        // Reschedule timer proportional to p-i.
        delay = _mergeTimeout + _mergeTimeout * (max - _id);
        if (_traceLevels->election > 0)
        {
            Ice::Trace out(_traceLevels->logger, _traceLevels->electionCat);
            out << "node " << _id << ": scheduling merge in " << delay.count() << " seconds";
        }
    }

    assert(!_mergeTask);
    _mergeTask = make_shared<MergeTask>(shared_from_this(), tmpset);
    _timer->schedule(_mergeTask, delay);
}

// Called if the node has not heard from the coordinator in some time.
void
NodeI::timeout()
{
    int myCoord;
    string myGroup;
    {
        lock_guard lock(_mutex);
        // If we're destroyed or we are our own coordinator then we're
        // done.
        if (_destroy || _coord == _id)
        {
            return;
        }
        myCoord = _coord;
        myGroup = _group;
    }

    bool failed = false;
    try
    {
        auto p = _nodes.find(myCoord);
        assert(p != _nodes.end());
        if (!p->second->areYouThere(myGroup, _id))
        {
            if (_traceLevels->election > 0)
            {
                Ice::Trace out(_traceLevels->logger, _traceLevels->electionCat);
                out << "node " << _id << ": lost connection to coordinator " << myCoord
                    << ": areYouThere returned false";
            }
            failed = true;
        }
    }
    catch (const Ice::Exception& ex)
    {
        if (_traceLevels->election > 0)
        {
            Ice::Trace out(_traceLevels->logger, _traceLevels->electionCat);
            out << "node " << _id << ": lost connection to coordinator " << myCoord << ": " << ex;
        }
        failed = true;
    }
    if (failed)
    {
        unique_lock<mutex> lock(_mutex);
        // Apply the recovery only if the coordinator and group we probed are still the node's: the node may have
        // moved to another group while the mutex was released.
        if (_coord == myCoord && _group == myGroup)
        {
            recovery(lock);
        }
    }
}

void
NodeI::merge(const set<int>& coordinatorSet)
{
    set<int> invited;
    string gp;
    {
        unique_lock<mutex> lock(_mutex);

        // recovery() and destroy() clear _mergeTask to abandon the merge, even after the timer has started running
        // it.
        if (!_mergeTask)
        {
            return;
        }
        _mergeTask = nullptr;

        // The node is never in an election or reorganizing while _mergeTask is set.
        assert(_state != NodeState::NodeStateElection && _state != NodeState::NodeStateReorganization);

        // This state change prevents this node from accepting
        // invitations while the merge is executing.
        setState(NodeState::NodeStateElection);

        // No more replica changes are permitted.
        while (!_destroy && _updateCounter > 0)
        {
            _condVar.wait(lock);
        }
        if (_destroy)
        {
            return;
        }

        ostringstream os;
        os << _id << ":" << Ice::generateUUID();
        _group = os.str();
        gp = _group;

        _invitesAccepted.clear();
        _invitesIssued.clear();

        // Construct a set of node ids to invite. This is the union of
        // _up and set of coordinators gathered in the check stage.
        invited = coordinatorSet;
        for (const auto& node : _up)
        {
            invited.insert(node.id);
        }

        _coord = _id;
        _up.clear();

        if (_traceLevels->election > 0)
        {
            Ice::Trace out(_traceLevels->logger, _traceLevels->electionCat);
            out << "node " << _id << ": inviting " << toString(invited) << " to group " << _group;
        }
    }

    auto p = invited.begin();
    while (p != invited.end())
    {
        try
        {
            if (_traceLevels->election > 0)
            {
                Ice::Trace out(_traceLevels->logger, _traceLevels->electionCat);
                out << "node " << _id << ": inviting node " << *p << " to group " << gp;
            }
            auto node = _nodesOneway.find(*p);
            assert(node != _nodesOneway.end());
            node->second->invitation(_id, gp);
            ++p;
        }
        catch (const Ice::Exception&)
        {
            invited.erase(p++);
        }
    }

    // Now we wait for responses to our invitation.
    {
        lock_guard lock(_mutex);
        if (_destroy)
        {
            return;
        }

        // Add each of the invited nodes in the invites issued set.
        _invitesIssued.insert(invited.begin(), invited.end());

        if (_traceLevels->election > 0)
        {
            Ice::Trace out(_traceLevels->logger, _traceLevels->electionCat);
            out << "node " << _id << ": invites pending: " << toString(_invitesIssued);
        }

        // Schedule the mergeContinueTask.
        assert(_mergeContinueTask == nullptr);
        _mergeContinueTask = make_shared<MergeContinueTask>(shared_from_this());

        // At this point we may have already accepted all of the
        // invitations, if so then we want to schedule the
        // mergeContinue immediately.
        chrono::seconds timeout = _mergeTimeout;
        if (_up.size() == _nodes.size() - 1 || _invitesIssued == _invitesAccepted)
        {
            timeout = 0s;
        }
        _timer->schedule(_mergeContinueTask, timeout);
    }
}

void
NodeI::mergeContinue()
{
    string gp;
    set<GroupNodeInfo> tmpSet;
    {
        unique_lock<mutex> lock(_mutex);
        if (_destroy)
        {
            return;
        }

        // Copy variables for thread safety.
        gp = _group;
        tmpSet = set<GroupNodeInfo>(_up);

        assert(_mergeContinueTask);
        _mergeContinueTask = nullptr;

        // The node is now reorganizing.
        assert(_state == NodeState::NodeStateElection);
        setState(NodeState::NodeStateReorganization);

        if (_traceLevels->election > 0)
        {
            Ice::Trace out(_traceLevels->logger, _traceLevels->electionCat);
            out << "node " << _id << ": coordinator for " << (tmpSet.size() + 1) << " nodes (including myself)";
        }

        // Now we need to decide whether we can start serving content. If
        // we're on initial startup then we need all nodes to participate
        // in the election. If we're running a subsequent election then we
        // need a majority of the nodes to be active in order to start
        // running.
        auto ingroup = static_cast<unsigned int>(tmpSet.size());
        if ((_max != _nodes.size() && ingroup != _nodes.size() - 1) || ingroup < _nodes.size() / 2)
        {
            if (_traceLevels->election > 0)
            {
                Ice::Trace out(_traceLevels->logger, _traceLevels->electionCat);
                out << "node " << _id << ": not enough nodes " << (ingroup + 1) << "/" << _nodes.size()
                    << " for replication to commence";
                if (_max != _nodes.size())
                {
                    out << " (require full participation for startup)";
                }
            }
            recovery(lock);
            return;
        }
    }

    // Find out who has the highest available set of database
    // updates.
    int maxid = -1;
    LogUpdate maxllu = {-1, 0};
    for (const auto& n : tmpSet)
    {
        if (_traceLevels->election > 0)
        {
            Ice::Trace out(_traceLevels->logger, _traceLevels->electionCat);
            out << "node id=" << n.id << " llu=" << n.llu.generation << "/" << n.llu.iteration;
        }
        if (n.llu.generation > maxllu.generation ||
            (n.llu.generation == maxllu.generation && n.llu.iteration > maxllu.iteration))
        {
            maxid = n.id;
            maxllu = n.llu;
        }
    }

    LogUpdate myLlu = _replica->getLastLogUpdate();
    if (_traceLevels->election > 0)
    {
        Ice::Trace out(_traceLevels->logger, _traceLevels->electionCat);
        out << "node id=" << _id << " llu=" << myLlu.generation << "/" << myLlu.iteration;
    }

    // If it's not us then we have to get the latest database data from
    // the replica with the latest set.
    // if(maxllu > _replica->getLastLogUpdate())
    if (maxllu > myLlu)
    {
        if (_traceLevels->election > 0)
        {
            Ice::Trace out(_traceLevels->logger, _traceLevels->electionCat);
            out << "node " << _id << ": syncing database state with node " << maxid;
        }

        try
        {
            auto node = _nodes.find(maxid);
            assert(node != _nodes.end());
            optional<Ice::ObjectPrx> syncPrx = node->second->sync();
            if (!syncPrx)
            {
                ostringstream os;
                os << "node " << node->second->ice_toString() << " returned null sync proxy";
                throw Ice::MarshalException{__FILE__, __LINE__, os.str()};
            }
            _replica->sync(*syncPrx);
        }
        catch (const Ice::Exception& ex)
        {
            if (_traceLevels->election > 0)
            {
                Ice::Trace out(_traceLevels->logger, _traceLevels->electionCat);
                out << "node " << _id << ": syncing database state with node " << maxid << " failed: " << ex;
            }
            recovery();
            return;
        }
    }
    else
    {
        if (_traceLevels->election > 0)
        {
            Ice::Trace out(_traceLevels->logger, _traceLevels->electionCat);
            out << "node " << _id << ": I have the latest database state.";
        }
    }

    // At this point we've ensured that we have the latest database
    // state, as such we can set our _max flag.
    unsigned int max = static_cast<unsigned int>(tmpSet.size()) + 1;
    {
        lock_guard lock(_mutex);
        if (max > _max)
        {
            _max = max;
        }
        max = _max;
    }

    // Prepare the LogUpdate for this generation. The new stamp must be larger than every LLU in the group, including
    // our own.
    if (myLlu > maxllu)
    {
        maxllu = myLlu;
    }
    maxllu.generation++;
    maxllu.iteration = 0;

    try
    {
        // Tell the replica that it is now the master with the given
        // set of slaves and llu generation.
        _replica->initMaster(tmpSet, maxllu);
    }
    catch (const Ice::Exception& ex)
    {
        if (_traceLevels->election > 0)
        {
            Ice::Trace out(_traceLevels->logger, _traceLevels->electionCat);
            out << "node " << _id << ": initMaster failed: " << ex;
        }
        recovery();
        return;
    }

    // Tell each node to go.
    for (const auto& n : tmpSet)
    {
        try
        {
            auto node = _nodes.find(n.id);
            assert(node != _nodes.end());
            node->second->ready(_id, gp, _replicaProxy, static_cast<int32_t>(max), maxllu.generation);
        }
        catch (const Ice::Exception& ex)
        {
            if (_traceLevels->election > 0)
            {
                Ice::Trace out(_traceLevels->logger, _traceLevels->electionCat);
                out << "node " << _id << ": error calling ready on " << n.id << " ex: " << ex;
            }
            recovery();
            return;
        }
    }

    {
        lock_guard lock(_mutex);
        if (_destroy)
        {
            return;
        }
        if (_traceLevels->election > 0)
        {
            Ice::Trace out(_traceLevels->logger, _traceLevels->electionCat);
            out << "node " << _id << ": reporting for duty in group " << _group << " as coordinator. ";
            out << "replication commencing with " << _up.size() + 1 << "/" << _nodes.size()
                << " nodes with llu generation: " << maxllu.generation;
        }
        setState(NodeState::NodeStateNormal);
        _coordinatorProxy = nullopt;

        _generation = maxllu.generation;

        assert(!_checkTask);
        _checkTask = make_shared<CheckTask>(shared_from_this());
        _timer->schedule(_checkTask, _electionTimeout);
    }
}

void
NodeI::invitation(int j, string gn, const Ice::Current&)
{
    if (_traceLevels->election > 0)
    {
        Ice::Trace out(_traceLevels->logger, _traceLevels->electionCat);
        out << "node " << _id << ": invitation from " << j << " to group " << gn;
    }

    // Verify that j exists in our node set.
    if (_nodes.find(j) == _nodes.end())
    {
        Ice::Warning warn(_traceLevels->logger);
        warn << _traceLevels->electionCat << ": ignoring invitation from unknown node " << j;
        return;
    }

    int tmpCoord = -1;
    int max = -1;
    set<GroupNodeInfo> tmpSet;
    {
        unique_lock<mutex> lock(_mutex);
        if (_destroy)
        {
            return;
        }
        // If we're in the election or reorg state a merge has already
        // started, so ignore the invitation.
        if (_state == NodeState::NodeStateElection || _state == NodeState::NodeStateReorganization)
        {
            if (_traceLevels->election > 0)
            {
                Ice::Trace out(_traceLevels->logger, _traceLevels->electionCat);
                out << "node " << _id << ": invitation ignored";
            }
            return;
        }

        //
        // Upon receipt of an invitation we cancel any pending merge
        // task.
        //
        if (_mergeTask)
        {
            // If the timer doesn't cancel it means that the timer has
            // fired and the merge is currently in-progress in which
            // case we should reject the invitation.
            if (!_timer->cancel(_mergeTask))
            {
                // The merge task is cleared in the merge. This
                // ensures two invitations cannot cause a race with
                // the merge.
                return;
            }
            _mergeTask = nullptr;
        }

        // We're now joining with another group. If we are active we
        // must stop serving as a master or slave.
        setState(NodeState::NodeStateElection);
        while (!_destroy && _updateCounter > 0)
        {
            _condVar.wait(lock);
        }
        if (_destroy)
        {
            return;
        }

        tmpCoord = _coord;
        tmpSet = set<GroupNodeInfo>(_up);

        _coord = j;
        _group = gn;
        max = static_cast<int32_t>(_max);
    }

    Ice::IntSeq forwardedInvites;
    if (tmpCoord == _id) // Forward invitation to my old members.
    {
        for (const auto& n : tmpSet)
        {
            try
            {
                auto node = _nodesOneway.find(n.id);
                assert(node != _nodesOneway.end());
                node->second->invitation(j, gn);
                forwardedInvites.push_back(n.id);
            }
            catch (const Ice::Exception&)
            {
            }
        }
    }

    // Set the state and timer before calling accept. This ensures
    // that if ready is called directly after accept is called then
    // everything is fine. Setting the state *after* calling accept
    // can cause a race.
    {
        lock_guard lock(_mutex);
        if (_destroy)
        {
            return;
        }

        assert(_state == NodeState::NodeStateElection);
        setState(NodeState::NodeStateReorganization);
        if (!_timeoutTask)
        {
            _timeoutTask = make_shared<TimeoutTask>(shared_from_this());
            _timer->scheduleRepeated(_timeoutTask, _masterTimeout);
        }
    }

    try
    {
        auto node = _nodesOneway.find(j);
        assert(node != _nodesOneway.end());
        node->second->accept(_id, gn, forwardedInvites, _replica->getObserver(), _replica->getLastLogUpdate(), max);
    }
    catch (const Ice::Exception&)
    {
        unique_lock<mutex> lock(_mutex);
        // Apply the recovery only if the coordinator and group of this invitation are still the node's: the node may
        // have moved to another group while the mutex was released.
        if (_coord == j && _group == gn)
        {
            recovery(lock);
        }
    }
}

void
NodeI::ready(
    int j,
    string gn,
    std::optional<Ice::ObjectPrx> coordinator,
    int max,
    int64_t generation,
    const Ice::Current& current)
{
    checkNotNull(coordinator, __FILE__, __LINE__, current);
    lock_guard lock(_mutex);
    if (!_destroy && _state == NodeState::NodeStateReorganization && _group == gn)
    {
        // The coordinator must be j (this was set in the invitation).
        if (_coord != j)
        {
            Ice::Warning warn(_traceLevels->logger);
            warn << _traceLevels->electionCat << ": ignoring ready call from replica node " << j
                 << " (real coordinator is " << _coord << ")";
            return;
        }

        // Here we've already validated j in the invite call
        // (otherwise _group != gn).
        if (_traceLevels->election > 0)
        {
            Ice::Trace out(_traceLevels->logger, _traceLevels->electionCat);
            out << "node " << _id << ": reporting for duty in group " << gn << " with coordinator " << j;
        }

        if (static_cast<unsigned int>(max) > _max)
        {
            _max = static_cast<unsigned int>(max);
        }
        _generation = generation;

        // Activate the replica here since the replica is now ready
        // for duty.
        setState(NodeState::NodeStateNormal);
        _coordinatorProxy = coordinator->ice_context({{forwardedContextKey, "1"}});

        if (!_checkTask)
        {
            _checkTask = make_shared<CheckTask>(shared_from_this());
            _timer->schedule(_checkTask, _electionTimeout);
        }
    }
}

void
NodeI::accept(
    int j,
    string gn,
    Ice::IntSeq forwardedInvites,
    optional<Ice::ObjectPrx> observer,
    LogUpdate llu,
    int max,
    const Ice::Current& current)
{
    checkNotNull(observer, __FILE__, __LINE__, current);

    // Verify that j exists in our node set.
    if (_nodes.find(j) == _nodes.end())
    {
        Ice::Warning warn(_traceLevels->logger);
        warn << _traceLevels->electionCat << ": ignoring accept from unknown node " << j;
        return;
    }

    lock_guard lock(_mutex);
    if (!_destroy && _state == NodeState::NodeStateElection && _group == gn && _coord == _id)
    {
        _up.insert(GroupNodeInfo(j, llu, observer));

        if (static_cast<unsigned int>(max) > _max)
        {
            _max = static_cast<unsigned int>(max);
        }

        if (_traceLevels->election > 0)
        {
            Ice::Trace out(_traceLevels->logger, _traceLevels->electionCat);
            out << "node " << _id << ": accept " << j << " forward invites (";
            for (auto p = forwardedInvites.begin(); p != forwardedInvites.end(); ++p)
            {
                if (p != forwardedInvites.begin())
                {
                    out << ",";
                }
                out << *p;
            }
            out << ") with llu " << llu.generation << "/" << llu.iteration << " into group " << gn << " group size "
                << (_up.size() + 1);
        }

        // Add each of the forwarded invites to the list of issued
        // invitations. This doesn't use set_union since
        // forwardedInvites may not be sorted.
        _invitesIssued.insert(forwardedInvites.begin(), forwardedInvites.end());
        // We've accepted the invitation from node j.
        _invitesAccepted.insert(j);

        if (_traceLevels->election > 0)
        {
            Ice::Trace out(_traceLevels->logger, _traceLevels->electionCat);
            out << "node " << _id << ": invites pending: " << toString(_invitesIssued)
                << " invites accepted: " << toString(_invitesAccepted);
        }

        // If invitations have been accepted from all nodes and the
        // merge task has already been scheduled then reschedule the
        // merge continue immediately. Otherwise, we let the existing
        // merge() schedule continue.
        if ((_up.size() == _nodes.size() - 1 || _invitesIssued == _invitesAccepted) && _mergeContinueTask &&
            _timer->cancel(_mergeContinueTask))
        {
            _timer->schedule(_mergeContinueTask, chrono::seconds::zero());
        }
    }
}

bool
NodeI::areYouCoordinator(const Ice::Current&) const
{
    lock_guard lock(_mutex);
    return _state != NodeState::NodeStateElection && _state != NodeState::NodeStateReorganization && _coord == _id;
}

bool
NodeI::areYouThere(string gn, int j, const Ice::Current&) const
{
    lock_guard lock(_mutex);
    return _group == gn && _coord == _id && _up.find(GroupNodeInfo(j)) != _up.end();
}

optional<Ice::ObjectPrx>
NodeI::sync(const Ice::Current&) const
{
    return _replica->getSync();
}

NodeInfoSeq
NodeI::nodes(const Ice::Current&) const
{
    NodeInfoSeq seq;
    for (const auto& n : _nodes)
    {
        seq.push_back({n.first, n.second});
    }

    return seq;
}

QueryInfo
NodeI::query(const Ice::Current&) const
{
    lock_guard lock(_mutex);
    QueryInfo info;
    info.id = _id;
    info.coord = _coord;
    info.group = _group;
    info.replica = _replicaProxy;
    info.state = _state;
    info.max = static_cast<int>(_max);

    for (const auto& gni : _up)
    {
        info.up.push_back({gni.id, gni.llu});
    }

    return info;
}

void
NodeI::recovery(int64_t generation)
{
    unique_lock<mutex> lock(_mutex);
    recovery(lock, generation);
}

void
NodeI::recovery(unique_lock<mutex>& lock, int64_t generation)
{
    assert(lock.owns_lock());

    // Ignore the recovery if the node has already advanced a
    // generation.
    if (generation != -1 && generation != _generation)
    {
        return;
    }

    // Never interrupt an election in progress: merge() and invitation() drive it with the mutex released between
    // their phases and call recovery() themselves if it fails. A generation-stamped recovery — another thread
    // reacting to a replication failure — is also ignored during a reorganization: the group it asks to abandon is
    // already being replaced.
    if (_state == NodeState::NodeStateElection || (generation != -1 && _state == NodeState::NodeStateReorganization))
    {
        return;
    }

    setState(NodeState::NodeStateInactive);
    while (!_destroy && _updateCounter > 0)
    {
        _condVar.wait(lock);
    }
    if (_destroy)
    {
        return;
    }

    // An election that merge() or invitation() started while the mutex was released replaces this recovery.
    if (_state != NodeState::NodeStateInactive)
    {
        return;
    }

    ostringstream os;
    os << _id << ":" << Ice::generateUUID();
    _group = os.str();

    _generation = -1;
    _coord = _id;
    _up.clear();

    if (_traceLevels->election > 0)
    {
        Ice::Trace out(_traceLevels->logger, _traceLevels->electionCat);
        out << "node " << _id << ": creating new self-coordinated group " << _group;
    }

    // Reset the timer states.
    if (_mergeTask)
    {
        _timer->cancel(_mergeTask);
        _mergeTask = nullptr;
    }
    if (_timeoutTask)
    {
        _timer->cancel(_timeoutTask);
        _timeoutTask = nullptr;
    }
    if (!_checkTask)
    {
        _checkTask = make_shared<CheckTask>(shared_from_this());
        _timer->schedule(_checkTask, _electionTimeout);
    }
}

void
NodeI::destroy()
{
    unique_lock<mutex> lock(_mutex);
    assert(!_destroy);

    while (_updateCounter > 0)
    {
        _condVar.wait(lock);
    }
    _destroy = true;
    _condVar.notify_all();

    // Cancel the timers.
    if (_checkTask)
    {
        _timer->cancel(_checkTask);
        _checkTask = nullptr;
    }

    if (_timeoutTask)
    {
        _timer->cancel(_timeoutTask);
        _timeoutTask = nullptr;
    }

    if (_mergeTask)
    {
        _timer->cancel(_mergeTask);
        _mergeTask = nullptr;
    }
}

// A node should only receive an observer init call if the node is
// reorganizing and it's not the coordinator.
void
NodeI::checkObserverInit(int64_t)
{
    lock_guard lock(_mutex);
    if (_state != NodeState::NodeStateReorganization)
    {
        throw ObserverInconsistencyException("init cannot block when state != NodeStateReorganization");
    }
    if (_coord == _id)
    {
        throw ObserverInconsistencyException("init called on coordinator");
    }
}

// Notify the node that we're about to start an update.
optional<Ice::ObjectPrx>
NodeI::startUpdate(const Ice::Current& current, int64_t& generation, const char* file, int line)
{
    bool majority = _observers->check();

    unique_lock<mutex> lock(_mutex);

    // If we're actively replicating & lost the majority of our replicas then recover.
    if (!_coordinatorProxy && !_destroy && _state == NodeState::NodeStateNormal && !majority)
    {
        recovery(lock);
    }

    _condVar.wait(lock, [this] { return _destroy || _state == NodeState::NodeStateNormal; });

    if (_destroy)
    {
        throw Ice::UnknownException(file, line, "node destroyed");
    }
    if (!_coordinatorProxy)
    {
        ++_updateCounter;
    }
    else if (current.ctx.find(forwardedContextKey) != current.ctx.end())
    {
        // Forwarding this update again could send it around forever when the coordinator proxies of the replicas
        // form a cycle.
        throw Ice::UnknownException{file, line, forwardedUpdateRefusal};
    }
    generation = _generation;
    return _coordinatorProxy;
}

bool
NodeI::isForwardedUpdateRefusal(const Ice::UnknownException& ex)
{
    return string_view{ex.what()} == forwardedUpdateRefusal;
}

bool
NodeI::updateMaster(const char*, int)
{
    bool majority = _observers->check();

    unique_lock<mutex> lock(_mutex);

    // If the node is destroyed, or is not a coordinator then we're
    // done.
    if (_destroy || _coordinatorProxy)
    {
        return false;
    }

    // If we've lost the majority of our replicas then recover.
    if (_state == NodeState::NodeStateNormal && !majority)
    {
        recovery(lock);
        return false;
    }

    // If we're not replicating then we're done.
    if (_state != NodeState::NodeStateNormal)
    {
        return false;
    }

    // Otherwise adjust the update counter, and return success.
    ++_updateCounter;
    return true;
}

optional<Ice::ObjectPrx>
NodeI::startCachedRead(int64_t& generation, const char* file, int line)
{
    unique_lock<mutex> lock(_mutex);

    _condVar.wait(lock, [this] { return _destroy || _state == NodeState::NodeStateNormal; });

    if (_destroy)
    {
        throw Ice::UnknownException(file, line, "node destroyed");
    }
    generation = _generation;
    ++_updateCounter;
    return _coordinatorProxy;
}

void
NodeI::startObserverUpdate(int64_t generation, const char* file, int line)
{
    lock_guard lock(_mutex);

    if (_destroy)
    {
        throw Ice::UnknownException(file, line, "node destroyed");
    }
    if (_state != NodeState::NodeStateNormal)
    {
        throw ObserverInconsistencyException("update called on inactive node");
    }
    if (!_coordinatorProxy)
    {
        throw ObserverInconsistencyException("update called on the master");
    }
    if (generation != _generation)
    {
        throw ObserverInconsistencyException("invalid generation");
    }
    ++_updateCounter;
}

void
NodeI::finishUpdate()
{
    lock_guard lock(_mutex);
    assert(!_destroy);
    --_updateCounter;
    assert(_updateCounter >= 0);
    if (_updateCounter == 0)
    {
        _condVar.notify_all();
    }
}

namespace
{
    static string stateToString(NodeState s)
    {
        switch (s)
        {
            case NodeState::NodeStateInactive:
                return "inactive";
            case NodeState::NodeStateElection:
                return "election";
            case NodeState::NodeStateReorganization:
                return "reorganization";
            case NodeState::NodeStateNormal:
                return "normal";
        }
        return "unknown";
    }
}

void
NodeI::setState(NodeState s)
{
    if (s != _state)
    {
        if (_traceLevels->election > 0)
        {
            Ice::Trace out(_traceLevels->logger, _traceLevels->electionCat);
            out << "node " << _id << ": transition from " << stateToString(_state) << " to " << stateToString(s);
        }
        _state = s;
        if (_state == NodeState::NodeStateNormal)
        {
            _condVar.notify_all();
        }
    }
}
