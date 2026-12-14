- Fixed a bug in the IceGrid registry: when its request to the node failed during `Admin::startServer` or
  `Admin::stopServer`, the registry could crash, or return a `ServerNotExistException` with an invalid server ID or
  a `NodeUnreachableException` with an invalid node name.
