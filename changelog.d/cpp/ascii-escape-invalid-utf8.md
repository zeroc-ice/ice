- Fixed a bug in the stringification of identities, facets and proxies with `Ice.ToStringMode=ASCII`: a string that
  is not valid UTF-8 could make the conversion throw `std::invalid_argument`. The bytes that cannot be decoded are
  now written as octal escapes.
