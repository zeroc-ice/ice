// Copyright (c) ZeroC, Inc.

#include "TestControllerI.h"
#include "Ice/Ice.h"
#include <algorithm>
#include <string>
#include <vector>

using namespace Ice;
using namespace Test;
using namespace std;

//
// TODO: More test cases.
//

TestControllerI::TestControllerI(const string& endpoint)
{
    TestConfiguration current;
    current.description = "No filters at all";
    current.cases.emplace_back("foo/bar:" + endpoint, true);

    _configurations.push_back(current);

    current = TestConfiguration();
    current.description = "Category filter";
    current.cases.emplace_back("foo/barA:" + endpoint, true);
    current.cases.emplace_back("bar/fooA:" + endpoint, false);
    current.cases.emplace_back("\"a cat with spaces/fooX\":" + endpoint, true);
    current.categoryFiltersAccept.emplace_back("foo");
    current.categoryFiltersAccept.emplace_back("a cat with spaces");
    _configurations.push_back(current);

    current = TestConfiguration();
    current.description = "Adapter id filter";
    current.cases.emplace_back("fooB @ bar", true);
    current.cases.emplace_back("bazB @ baz", false);
    current.adapterIdFiltersAccept.emplace_back("bar");
    _configurations.push_back(current);

    current = TestConfiguration();
    current.description = "Object id filter";
    current.cases.emplace_back("foo/barC:" + endpoint, true);
    current.cases.emplace_back("bar/fooC:" + endpoint, false);
    Identity id;
    id.category = "foo";
    id.name = "barC";
    current.objectIdFiltersAccept.push_back(id);
    _configurations.push_back(current);
};

void
TestControllerI::step(
    std::optional<Glacier2::SessionPrx> currentSession,
    TestToken currentState,
    TestToken& newState,
    const Ice::Current&)
{
    switch (currentState.code)
    {
        case Test::StateCode::Finished:
        {
            assert(false);
            break;
        }

        case Test::StateCode::Running:
        {
            const TestConfiguration* config = &_configurations[static_cast<size_t>(currentState.config)];
            assert(!config->description.empty());

            lock_guard lock(_mutex);
            auto it = std::find_if(
                _sessions.begin(),
                _sessions.end(),
                [&](const auto& p) { return p.session == currentSession; });
            assert(it != _sessions.end());
            SessionTuple& session = *it;

            //
            // New sessions force configuration step.
            //
            bool reconfigure = !session.configured;

            //
            // We start with the previous known state.
            //
            newState = std::move(currentState);

            ++newState.caseIndex;
            if (!(newState.caseIndex < (long)config->cases.size()))
            {
                //
                // We are out of test cases for this configuration. Move to
                // the next configuration.
                //
                ++newState.config;
                if (!(newState.config < (long)_configurations.size()))
                {
                    newState.code = Test::StateCode::Finished;
                    newState.expectedResult = false;
                    newState.description = "No more tests";
                    newState.testReference = "";
                    newState.config = -1;
                    newState.caseIndex = -1;
                    return;
                }

                //
                // New test configuration!
                //
                config = &_configurations[static_cast<size_t>(newState.config)];

                newState.description = config->description;
                newState.caseIndex = 0;
                reconfigure = true;
            }
            newState.expectedResult = config->cases[static_cast<size_t>(newState.caseIndex)].expectedResult;
            newState.testReference = config->cases[static_cast<size_t>(newState.caseIndex)].proxy;

            if (reconfigure)
            {
                auto categories = session.sessionControl->categories();
                categories->add(config->categoryFiltersAccept);

                auto adapterIds = session.sessionControl->adapterIds();
                adapterIds->add(config->adapterIdFiltersAccept);

                auto ids = session.sessionControl->identities();
                ids->add(config->objectIdFiltersAccept);
                session.configured = true;
            }
            break;
        }

        default:
        {
            newState.code = Test::StateCode::Running;
            newState.config = 0;
            // The first Running step advances to case 0.
            newState.caseIndex = -1;
            newState.testReference = "";
            newState.description = _configurations[0].description;
            newState.expectedResult = false;
            break;
        }
    }
}

void
TestControllerI::shutdown(const Ice::Current& current)
{
    current.adapter->getCommunicator()->shutdown();
}

void
TestControllerI::addSession(SessionTuple&& s)
{
    lock_guard lock(_mutex);
    _sessions.emplace_back(std::move(s));
}

void
TestControllerI::notifyDestroy(const optional<Glacier2::SessionControlPrx>& control)
{
    lock_guard lock(_mutex);
    for (auto i = _sessions.begin(); i != _sessions.end(); ++i)
    {
        if (i->sessionControl == control)
        {
            _sessions.erase(i);
            break;
        }
    }
}
