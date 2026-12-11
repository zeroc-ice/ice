- The Secure Transport-based IceSSL transport (macOS and iOS) now checks the extended key usage of a client's
  certificate, like the IceSSL transports on the other platforms: a client certificate must allow client
  authentication. A client certificate without the extended key usage extension is accepted, as before.
