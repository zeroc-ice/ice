// Copyright (c) ZeroC, Inc.

#include "Future.h"
#include "Util.h"
#include "ice.h"

#include <algorithm>
#include <cmath>

using namespace std;
using namespace IceMatlab;

void
IceMatlab::Future::token(function<void()> t)
{
    lock_guard<mutex> lock(_mutex);
    if (stateImpl() != State::Finished)
    {
        _token = std::move(t);
    }
}

bool
IceMatlab::Future::waitForState(State state, double timeout)
{
    if (std::isnan(timeout))
    {
        throw std::invalid_argument("timeout must be a number");
    }

    unique_lock<mutex> lock(_mutex);
    if (timeout < 0 || std::isinf(timeout))
    {
        _cond.wait(lock, [this, state] { return this->stateImpl() >= state; });
        return !_exception;
    }
    else
    {
        // Cap the delay well below the point where the conversion to milliseconds, or the addition to the current
        // time, would overflow. The cap is over 30 years, so it's indistinguishable from an unlimited wait.
        constexpr double maxTimeout = 1'000'000'000.0;
        auto delay = chrono::milliseconds(static_cast<long long>(std::min(timeout, maxTimeout) * 1000));
        auto stop = chrono::steady_clock::now() + delay;
        bool b = _cond.wait_until(lock, stop, [this, state] { return this->stateImpl() >= state; });
        return b && !_exception;
    }
}

bool
IceMatlab::Future::waitForState(const string& s, double timeout)
{
    State state;
    if (s == "running")
    {
        state = State::Running;
    }
    else if (s == "sent")
    {
        state = State::Sent;
    }
    else if (s == "finished")
    {
        state = State::Finished;
    }
    else
    {
        throw std::invalid_argument("state must be one of 'running', 'sent' or 'finished'");
    }
    return waitForState(state, timeout);
}

void
IceMatlab::Future::exception(exception_ptr e)
{
    lock_guard<mutex> lock(_mutex);
    _token = nullptr;
    _exception = e;
    _cond.notify_all();
}

exception_ptr
IceMatlab::Future::getException() const
{
    lock_guard<mutex> lock(const_cast<mutex&>(_mutex));
    return _exception;
}

void
IceMatlab::Future::sent()
{
}

string
IceMatlab::Future::state() const
{
    lock_guard<mutex> lock(const_cast<mutex&>(_mutex));
    string st;
    switch (stateImpl())
    {
        case State::Running:
            st = "running";
            break;
        case State::Sent:
            st = "sent";
            break;
        case State::Finished:
            st = "finished";
            break;
    }
    return st;
}

void
IceMatlab::Future::cancel()
{
    lock_guard<mutex> lock(_mutex);
    if (_token)
    {
        _token();
        _token = nullptr;
    }
}

//
// SimpleFuture
//
IceMatlab::SimpleFuture::SimpleFuture() : _state(State::Running) {}

void
IceMatlab::SimpleFuture::done()
{
    lock_guard<mutex> lock(_mutex);
    _state = State::Finished;
    _token = nullptr; // The cancellation function holds the operation, which holds this future through its callbacks.
    _cond.notify_all();
}

IceMatlab::Future::State
IceMatlab::SimpleFuture::stateImpl() const
{
    if (_exception)
    {
        return State::Finished;
    }
    else
    {
        return _state;
    }
}

extern "C"
{
    mxArray* Ice_SimpleFuture_unref(void* self)
    {
        delete reinterpret_cast<shared_ptr<SimpleFuture>*>(self);
        return createEmptyArray();
    }

    mxArray* Ice_SimpleFuture_wait(void* self)
    {
        bool b = deref<SimpleFuture>(self)->waitForState("finished", -1);
        return createResultValue(createBool(b));
    }

    mxArray* Ice_SimpleFuture_waitState(void* self, mxArray* st, double timeout)
    {
        try
        {
            string s = getStringFromUTF16(st);
            bool b = deref<SimpleFuture>(self)->waitForState(s, timeout);
            return createResultValue(createBool(b));
        }
        catch (...)
        {
            return createResultException(convertException(std::current_exception()));
        }
    }

    mxArray* Ice_SimpleFuture_state(void* self)
    {
        return createResultValue(createStringFromUTF8(deref<SimpleFuture>(self)->state()));
    }

    mxArray* Ice_SimpleFuture_cancel(void* self)
    {
        deref<SimpleFuture>(self)->cancel();
        return createEmptyArray();
    }

    mxArray* Ice_SimpleFuture_check(void* self)
    {
        auto f = deref<SimpleFuture>(self);
        if (!f->waitForState(Future::State::Finished, -1))
        {
            assert(f->getException());
            //
            // The C++ object won't be used after this.
            //
            delete reinterpret_cast<shared_ptr<SimpleFuture>*>(self);
            return convertException(f->getException());
        }

        //
        // The C++ object won't be used after this.
        //
        delete reinterpret_cast<shared_ptr<SimpleFuture>*>(self);

        return createEmptyArray();
    }
}
