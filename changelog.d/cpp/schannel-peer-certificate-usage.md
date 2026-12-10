- The Schannel-based IceSSL transport (Windows) now checks the extended key usage of the peer's certificate, like
  the IceSSL transports on the other platforms: a server certificate must allow server authentication, and a client
  certificate must allow client authentication. This also applies to the CA certificates in the peer's certificate
  chain. A certificate without the extended key usage extension is accepted for both purposes, as before.
