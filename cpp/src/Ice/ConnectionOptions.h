// Copyright (c) ZeroC, Inc.

#ifndef ICE_CONNECTION_OPTIONS_H
#define ICE_CONNECTION_OPTIONS_H

#include <chrono>

namespace Ice
{
    /// Represents a property bag used to configure client and server connections.
    struct ConnectionOptions
    {
        std::chrono::seconds connectTimeout{0};
        std::chrono::seconds closeTimeout{0};
        std::chrono::seconds idleTimeout{0};
        bool enableIdleCheck{false};
        std::chrono::seconds inactivityTimeout{0};
        int maxDispatches{0};
    };
}

#endif
