- Fixed a crash of the OpenSSL-based IceSSL transport during the TLS handshake when the application supplies an
  `SSL_CTX` that enables `X509_V_FLAG_EXTENDED_CRL_SUPPORT` and the peer sends a CRL issuer certificate that is not
  on the certification path of its certificate.
