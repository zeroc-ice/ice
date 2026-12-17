//
// Copyright (c) ZeroC, Inc. All rights reserved.
//

package com.zeroc.IceDiscovery;

class LookupReplyI implements LookupReply
{
    public LookupReplyI(LookupI lookup)
    {
        _lookup = lookup;
    }

    @Override
    public void foundObjectById(com.zeroc.Ice.Identity id, com.zeroc.Ice.ObjectPrx proxy, com.zeroc.Ice.Current current)
    {
        if(proxy == null)
        {
            // A lookup reply carries the proxy that was found: ignore a reply without one.
            return;
        }
        _lookup.foundObject(id, current.id.name, proxy);
    }

    @Override
    public void foundAdapterById(String adapterId, com.zeroc.Ice.ObjectPrx proxy, boolean isReplicaGroup,
                                 com.zeroc.Ice.Current current)
    {
        if(proxy == null)
        {
            // A lookup reply carries the proxy that was found: ignore a reply without one.
            return;
        }
        _lookup.foundAdapter(adapterId, current.id.name, proxy, isReplicaGroup);
    }

    private final LookupI _lookup;
}
