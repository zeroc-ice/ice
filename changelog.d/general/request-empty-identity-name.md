- A request whose identity has an empty name is now rejected as malformed, in C++, C#, Java and JavaScript: an
  identity with an empty name is not valid. The connection that received the request is closed.
